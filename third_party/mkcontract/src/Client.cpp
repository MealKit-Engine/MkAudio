#include "mkcontract/Client.h"

#include "Sockets.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mkcontract::live {
using namespace detail;

HttpResult request(const Instance& to, const char* method, const std::string& path, const std::string& body, int timeoutMs) {
    HttpResult result;
    const SocketHandle s = connectTo(to, timeoutMs);
    if (s == kNoSocket) return result;
    std::string req = std::string(method) + " /" + to.token + "/" + path + " HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n";
    if (!body.empty() || std::strcmp(method, "POST") == 0)
        req += "Content-Type: application/x-www-form-urlencoded\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n" + body;
    if (!sendAll(s, req)) {
        closeSocket(s);
        return result;
    }
    std::string response;
    char buffer[16384];
    for (;;) {
        const int n = static_cast<int>(recv(s, buffer, sizeof(buffer), 0));
        if (n <= 0) break; // end (the server closes) or timeout
        response.append(buffer, static_cast<size_t>(n));
    }
    closeSocket(s);
    const size_t headerEnd = response.find("\r\n\r\n");
    if (response.rfind("HTTP/1.1 ", 0) != 0 || headerEnd == std::string::npos) return result;
    result.status = std::atoi(response.c_str() + 9);
    result.body = response.substr(headerEnd + 4);
    return result;
}

std::string urlEncode(const std::string& text) {
    std::string out;
    for (const unsigned char c : text) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

} // namespace mkcontract::live
