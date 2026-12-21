#pragma once

#include <cstdint>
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

private:
    Handle m_socket = kNone;
    std::string m_in, m_out;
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

} // namespace mkcontract::coedit::net
