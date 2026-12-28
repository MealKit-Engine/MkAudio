#include "mkcontract/CoeditNet.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <random>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace mkcontract::coedit::net {
namespace {

#if defined(_WIN32)
using Sock = SOCKET;
constexpr Sock kInvalid = INVALID_SOCKET;
void closeSock(Sock s) { closesocket(s); }
bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
bool setNonBlocking(Sock s) {
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
}
#else
using Sock = int;
constexpr Sock kInvalid = -1;
void closeSock(Sock s) { close(s); }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
bool setNonBlocking(Sock s) {
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
#endif

bool startup() {
#if defined(_WIN32)
    static const bool ok = [] {
        WSADATA data;
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

void noDelay(Sock s) {
    const int on = 1;
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
#if defined(SO_NOSIGPIPE)
    setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif
}

#if defined(MSG_NOSIGNAL)
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

constexpr size_t kReadPerPoll = 32u * 1024u * 1024u; // a sender that never pauses can't hold up the frame

constexpr auto kHelloTime = std::chrono::seconds(10);
constexpr auto kLeaveTime = std::chrono::seconds(2); // for the reject line to arrive

} // namespace

Connection::Connection(Connection&& other) noexcept { *this = std::move(other); }

Connection& Connection::operator=(Connection&& other) noexcept {
    if (this != &other) {
        close();
        m_socket = other.m_socket;
        m_address = other.m_address;
        m_in = std::move(other.m_in);
        m_out = std::move(other.m_out);
        m_ready = std::move(other.m_ready);
        m_sent = other.m_sent;
        m_scanned = other.m_scanned;
        m_lineLimit = other.m_lineLimit;
        other.m_socket = kNone;
    }
    return *this;
}

void Connection::adopt(Handle socket, uint32_t address) {
    close();
    m_socket = socket;
    m_address = address;
    m_in.clear();
    m_out.clear();
    m_ready.clear();
    m_sent = m_scanned = 0;
    if (socket != kNone) {
        setNonBlocking(static_cast<Sock>(socket));
        noDelay(static_cast<Sock>(socket));
    }
}

void Connection::close() {
    if (m_socket != kNone) closeSock(static_cast<Sock>(m_socket));
    m_socket = kNone;
}

bool Connection::connect(const std::string& host, uint16_t port, int timeoutMs, std::string& error) {
    close();
    if (!startup()) {
        error = "sockets are not available";
        return false;
    }
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, host == "localhost" ? "127.0.0.1" : host.c_str(), &addr.sin_addr) != 1) {
        error = "not an IPv4 address: " + host;
        return false;
    }
    const Sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalid) {
        error = "cannot make a socket";
        return false;
    }
    if (!setNonBlocking(s)) {
        closeSock(s);
        error = "cannot make a socket";
        return false;
    }
    int r = ::connect(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
    if (r != 0) {
#if defined(_WIN32)
        const bool pending = WSAGetLastError() == WSAEWOULDBLOCK;
#else
        const bool pending = errno == EINPROGRESS;
#endif
        if (!pending) {
            closeSock(s);
            error = "cannot connect to " + host + ":" + std::to_string(port);
            return false;
        }
        fd_set writable, failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval t{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
        r = select(static_cast<int>(s) + 1, nullptr, &writable, &failed, &t);
        int soError = 0;
        socklen_t len = sizeof(soError);
        if (r <= 0 || FD_ISSET(s, &failed) || getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &len) != 0 || soError != 0) {
            closeSock(s);
            error = "cannot connect to " + host + ":" + std::to_string(port);
            return false;
        }
    }
    noDelay(s);
    m_socket = static_cast<Handle>(s);
    m_in.clear();
    m_out.clear();
    m_ready.clear();
    m_sent = m_scanned = 0;
    return true;
}

void Connection::send(const std::string& line) {
    if (!open()) return;
    m_out += line;
    m_out += '\n';
    for (std::string& l : poll()) m_ready.push_back(std::move(l)); // flushes; what was read meanwhile is kept for the next poll
}

std::vector<std::string> Connection::poll() {
    std::vector<std::string> lines = std::move(m_ready);
    m_ready.clear();
    if (!open()) return lines;
    const Sock s = static_cast<Sock>(m_socket);
    while (m_sent < m_out.size()) {
        const int n = static_cast<int>(::send(s, m_out.data() + m_sent, static_cast<int>(std::min<size_t>(m_out.size() - m_sent, 1u << 20)), kSendFlags));
        if (n > 0) {
            m_sent += static_cast<size_t>(n);
        } else if (n < 0 && wouldBlock()) {
            break;
        } else {
            close();
            return lines;
        }
    }
    if (m_sent == m_out.size()) {
        m_out.clear();
        m_sent = 0;
    } else if (m_sent > (8u << 20) && m_sent > m_out.size() / 2) { // a slow reader: drop what is gone now and then, not on every send
        m_out.erase(0, m_sent);
        m_sent = 0;
    }
    char buffer[65536];
    size_t lineStart = 0; // of the line that is still coming in
    for (size_t got = 0; got < kReadPerPoll;) {
        const int n = static_cast<int>(recv(s, buffer, sizeof(buffer), 0));
        if (n > 0) {
            got += static_cast<size_t>(n);
            m_in.append(buffer, static_cast<size_t>(n));
            if (const size_t end = m_in.rfind('\n'); end != std::string::npos && end >= m_scanned) lineStart = end + 1;
            m_scanned = m_in.size();
            if (m_in.size() - lineStart > m_lineLimit) {
                close();
                break;
            }
        } else if (n < 0 && wouldBlock()) {
            break;
        } else {
            close(); // 0: the other side left
            break;
        }
    }
    size_t from = 0;
    for (;;) {
        const size_t at = m_in.find('\n', from);
        if (at == std::string::npos) break;
        lines.push_back(m_in.substr(from, at - from));
        from = at + 1;
    }
    m_in.erase(0, from);
    m_scanned = m_in.size();
    if (!open()) m_in.clear(), m_scanned = 0;
    return lines;
}

bool Listener::listen(uint16_t port, std::string& error, bool lan) {
    close();
    if (!startup()) {
        error = "sockets are not available";
        return false;
    }
    const Sock s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalid) {
        error = "cannot make a socket";
        return false;
    }
#if !defined(_WIN32)
    const int on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
#endif
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(lan ? INADDR_ANY : 0x7F000001u); // 127.0.0.1 unless asked
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 || ::listen(s, 8) != 0 || !setNonBlocking(s)) {
        closeSock(s);
        error = "cannot listen on port " + std::to_string(port) + " (is it used by another program, or blocked by the firewall?)";
        return false;
    }
    socklen_t len = sizeof(addr);
    getsockname(s, reinterpret_cast<sockaddr*>(&addr), &len);
    m_port = ntohs(addr.sin_port);
    m_socket = static_cast<Connection::Handle>(s);
    return true;
}

void Listener::close() {
    if (m_socket != Connection::kNone) closeSock(static_cast<Sock>(m_socket));
    m_socket = Connection::kNone;
    m_port = 0;
}

std::vector<Connection> Listener::accept() {
    std::vector<Connection> out;
    if (!listening()) return out;
    for (;;) {
        sockaddr_in from{};
        socklen_t size = sizeof(from);
        const Sock c = ::accept(static_cast<Sock>(m_socket), reinterpret_cast<sockaddr*>(&from), &size);
        if (c == kInvalid) break;
        Connection connection;
        connection.adopt(static_cast<Connection::Handle>(c), ntohl(from.sin_addr.s_addr));
        out.push_back(std::move(connection));
    }
    return out;
}

std::string roomToken() {
    std::random_device device;
    std::string text;
    for (int i = 0; i < 12; ++i) text += "0123456789abcdef"[device() % 16];
    return text;
}

void Host::close() {
    m_remote.clear();
    m_tries.clear();
    m_listener.close();
}

bool Host::shutOut(uint32_t address, Clock::time_point now) const {
    const auto at = m_tries.find(address);
    return at != m_tries.end() && at->second.wrong >= kWrongTokens && now - at->second.last <= kWrongTokenTime;
}

void Host::route(const std::vector<Server::Out>& out, const Local& local) {
    for (const Server::Out& o : out) {
        if (o.peer == 0) {
            if (local) local(o.line);
        } else if (const auto it = m_remote.find(o.peer); it != m_remote.end()) {
            it->second.link.send(o.line);
        }
    }
}

void Host::poll(Server& server, const Local& local) {
    const auto now = Clock::now();
    std::erase_if(m_tries, [&](const auto& t) { return now - t.second.last > kWrongTokenTime; });
    size_t waiting = 0;
    for (const auto& [peer, remote] : m_remote) waiting += remote.in ? 0 : 1;
    for (Connection& c : m_listener.accept()) {
        if (m_remote.size() >= kConnections || waiting >= kWaiting || shutOut(c.address(), now)) continue; // closed by its destructor
        c.setLineLimit(kHelloLine);
        Remote& remote = m_remote[m_next++];
        remote.link = std::move(c);
        remote.since = now;
        ++waiting;
    }
    for (auto it = m_remote.begin(); it != m_remote.end();) {
        const uint32_t peer = it->first;
        Remote& remote = it->second;
        const std::vector<std::string> lines = remote.link.poll();
        bool open = remote.link.open();
        for (const std::string& line : lines) {
            if (remote.leaving) break;
            if (!remote.in && shutOut(remote.link.address(), now)) { // connected before the last wrong token: not looked at
                open = false;
                break;
            }
            const uint64_t wrongBefore = server.wrongTokens();
            std::vector<Server::Out> answer = server.receive(peer, line);
            if (server.wrongTokens() != wrongBefore) {
                Tries& tries = m_tries[remote.link.address()];
                tries.last = now;
                if (++tries.wrong >= kWrongTokens && !answer.empty())
                    answer[0].line = "reject\t" + escapeText("wrong room token, too many times: wait a minute before you try again");
            }
            route(answer, local);
            const bool in = server.joined(peer);
            if (in && !remote.in) remote.link.setLineLimit(Connection::kMaxLine);
            if (!in) { // turned away, or said bye
                remote.leaving = true;
                remote.since = now;
            }
            remote.in = in;
        }
        if (remote.in && !server.joined(peer)) { // the same editor came back on another connection
            remote.in = false;
            remote.leaving = true;
            remote.since = now;
        }
        if (!open || (!remote.in && now - remote.since > (remote.leaving ? kLeaveTime : kHelloTime))) {
            it = m_remote.erase(it);
            route(server.disconnect(peer), local);
        } else {
            ++it;
        }
    }
}

} // namespace mkcontract::coedit::net
