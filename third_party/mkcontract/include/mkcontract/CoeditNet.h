#pragma once

#include "mkcontract/CoeditSession.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

// Co-edit transport (target mkcontract_client, own sockets: Winsock / BSD sockets): lines of text over TCP, polled from the editor's main
// thread once a frame (no threads, nothing blocks). The server side listens on this computer only (127.0.0.1) in the first stage.
namespace mkcontract::coedit::net {

class Connection {
public:
    Connection() = default;
    ~Connection() { close(); }
    Connection(Connection&& other) noexcept;
    Connection& operator=(Connection&& other) noexcept;
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // host: dotted IPv4 or "localhost". Waits up to timeoutMs for the connect
    bool connect(const std::string& host, uint16_t port, int timeoutMs, std::string& error);
    bool open() const { return m_socket != kNone; }
    void close();
    // Queues one line (no newline in it) and sends what the socket takes now
    void send(const std::string& line);
    // Sends what is queued, reads what came: the complete lines. The connection is closed (open() false) when the other side left
    std::vector<std::string> poll();

    using Handle = std::intptr_t;
    static constexpr Handle kNone = -1;
    void adopt(Handle socket); // used by Listener
    // The longest line taken: a longer one closes the connection
    void setLineLimit(size_t bytes) { m_lineLimit = bytes; }
    static constexpr size_t kMaxLine = 256u * 1024u * 1024u; // a whole scene fits

private:
    Handle m_socket = kNone;
    std::string m_in, m_out;
    size_t m_sent = 0;    // bytes of m_out that are gone
    size_t m_scanned = 0; // bytes of m_in known to hold no line end
    size_t m_lineLimit = kMaxLine;
    std::vector<std::string> m_ready; // lines read while sending: handed out by the next poll()
};

class Listener {
public:
    ~Listener() { close(); }
    // Port 0 picks a free one (port() says which). Only 127.0.0.1 is listened on, unless lan: then every network card of this computer
    // (the first listening may ask the user's firewall; the session then needs a room token)
    bool listen(uint16_t port, std::string& error, bool lan = false);
    bool listening() const { return m_socket != Connection::kNone; }
    uint16_t port() const { return m_port; }
    void close();
    // New connections since the last call
    std::vector<Connection> accept();

private:
    Connection::Handle m_socket = Connection::kNone;
    uint16_t m_port = 0;
};

// A new room token, from the system's random source
std::string roomToken();

// The sockets of a session's host: takes connections, hands their lines to the Server and its answers back. A connection that isn't in
// the session yet may send one short hello within a few seconds; one that was turned away is closed, so a token can't be guessed on it
class Host {
public:
    static constexpr size_t kConnections = 64;
    static constexpr size_t kWaiting = 16; // connected, not in the session yet
    static constexpr size_t kHelloLine = 64 * 1024;
    using Local = std::function<void(const std::string& line)>; // lines for the host's own editor (peer 0); may be empty

    bool listen(uint16_t port, std::string& error, bool lan = false) { return m_listener.listen(port, error, lan); }
    uint16_t port() const { return m_listener.port(); }
    void close();
    // Call once a frame
    void poll(Server& server, const Local& local = {});
    void route(const std::vector<Server::Out>& out, const Local& local = {});
    size_t connections() const { return m_remote.size(); }

private:
    using Clock = std::chrono::steady_clock;
    struct Remote {
        Connection link;
        Clock::time_point since;
        bool in = false;      // in the session
        bool leaving = false; // turned away or left: closes once the answer is out
    };
    Listener m_listener;
    std::map<uint32_t, Remote> m_remote;
    uint32_t m_next = 1; // 0 is the host's own editor
};

} // namespace mkcontract::coedit::net
