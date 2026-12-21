#include "mkcontract/CoeditNet.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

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

constexpr size_t kMaxLine = 256u * 1024u * 1024u; // a whole scene fits; a line longer than this is not ours

} // namespace

Connection::Connection(Connection&& other) noexcept : m_socket(other.m_socket), m_in(std::move(other.m_in)), m_out(std::move(other.m_out)) { other.m_socket = kNone; }

Connection& Connection::operator=(Connection&& other) noexcept {
    if (this != &other) {
        close();
        m_socket = other.m_socket;
        m_in = std::move(other.m_in);
        m_out = std::move(other.m_out);
        other.m_socket = kNone;
    }
    return *this;
}

void Connection::adopt(Handle socket) {
    close();
    m_socket = socket;
    m_in.clear();
    m_out.clear();
    m_ready.clear();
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
    while (!m_out.empty()) {
        const int n = static_cast<int>(::send(s, m_out.data(), static_cast<int>(std::min<size_t>(m_out.size(), 1u << 20)), kSendFlags));
        if (n > 0) {
            m_out.erase(0, static_cast<size_t>(n));
        } else if (n < 0 && wouldBlock()) {
            break;
        } else {
            close();
            return lines;
        }
    }
    char buffer[65536];
    for (;;) {
        const int n = static_cast<int>(recv(s, buffer, sizeof(buffer), 0));
        if (n > 0) {
            m_in.append(buffer, static_cast<size_t>(n));
            if (m_in.size() > kMaxLine) {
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
    if (!open()) m_in.clear();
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
        const Sock c = ::accept(static_cast<Sock>(m_socket), nullptr, nullptr);
        if (c == kInvalid) break;
        Connection connection;
        connection.adopt(static_cast<Connection::Handle>(c));
        out.push_back(std::move(connection));
    }
    return out;
}

} // namespace mkcontract::coedit::net
