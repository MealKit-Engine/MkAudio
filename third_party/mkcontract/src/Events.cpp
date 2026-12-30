#include "mkcontract/Events.h"

#include "mkcontract/Client.h"
#include "Sockets.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace mkcontract::live {
using namespace detail;

void EventReader::line(std::string_view text, std::vector<Event>& out) {
    if (text.empty()) { // the end of an event
        if (m_hasData && !m_tooLong) out.push_back({m_topic.empty() ? "message" : m_topic, m_data});
        m_topic.clear();
        m_data.clear();
        m_hasData = m_tooLong = false;
        return;
    }
    const size_t colon = text.find(':');
    if (colon == 0) return; // a comment
    const std::string_view field = text.substr(0, colon);
    std::string_view value = colon == std::string_view::npos ? std::string_view{} : text.substr(colon + 1);
    if (!value.empty() && value.front() == ' ') value.remove_prefix(1);
    if (field == "event") m_topic = value;
    if (field != "data") return;
    if (m_data.size() + value.size() > kMaxEvent) {
        m_tooLong = true;
        m_data.clear();
    }
    if (!m_tooLong) {
        if (m_hasData) m_data += '\n';
        m_data += value;
    }
    m_hasData = true;
}

void EventReader::feed(std::string_view bytes, std::vector<Event>& out) {
    for (const char c : bytes) {
        const bool second = std::exchange(m_afterReturn, c == '\r') && c == '\n'; // of \r\n
        if (second) continue;
        if (c == '\n' || c == '\r') {
            line(m_line, out);
            m_line.clear();
        } else if (m_line.size() > kMaxEvent + 16) m_tooLong = true; // the rest of the line is left out too
        else m_line += c;
    }
}

void EventStream::follow(const std::string& project, const std::string& kind, std::vector<std::string> topics) {
    if (m_thread.joinable() && project == m_project && kind == m_kind && topics == m_topics) return;
    stop();
    m_project = project;
    m_kind = kind;
    m_topics = std::move(topics);
    if (m_project.empty() || m_topics.empty()) return;
    std::string list;
    for (const std::string& t : m_topics) list += (list.empty() ? "" : ",") + urlEncode(t);
    m_thread = std::thread([this, list] { run(m_project, m_kind, list); });
}

void EventStream::stop() {
    m_quit = true;
    if (m_thread.joinable()) m_thread.join();
    m_thread = {};
    m_quit = false;
    m_events.clear();
    m_connected = false;
    m_connections = 0;
}

std::vector<Event> EventStream::take() {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return std::exchange(m_events, {});
}

bool EventStream::connected(Instance* to) const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    if (to && m_connected) *to = m_to;
    return m_connected;
}

unsigned EventStream::connections() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_connections;
}

void EventStream::run(std::string project, std::string kind, std::string topics) {
    using Clock = std::chrono::steady_clock;
    constexpr int kSliceMs = 100;                            // how long one look at the socket takes at most, so that stop() is quick
    constexpr auto kAnswer = std::chrono::milliseconds(2000); // for the response head: a game that loads answers late
    constexpr auto kAgain = std::chrono::milliseconds(500);
    while (!m_quit) {
        for (const Instance& in : findInstances(project)) {
            if (m_quit) return;
            if (in.protocol != kProtocol || (!kind.empty() && in.kind != kind)) continue;
            const SocketHandle s = connectTo(in, kSliceMs);
            if (s == kNoSocket) continue;
            const auto asked = Clock::now();
            bool open = sendAll(s, "GET /" + in.token + "/api/events?topics=" + topics + " HTTP/1.1\r\nHost: 127.0.0.1\r\nAccept: text/event-stream\r\n\r\n");
            std::string head;
            bool streaming = false;
            EventReader reader;
            char buffer[16384];
            while (open && !m_quit) {
                if (!readable(s, kSliceMs)) {
                    if (!streaming && Clock::now() - asked > kAnswer) break;
                    continue;
                }
                const auto n = recv(s, buffer, sizeof(buffer), 0);
                if (n <= 0) break;
                std::string_view bytes(buffer, static_cast<size_t>(n));
                std::string rest;
                if (!streaming) {
                    head += bytes;
                    const size_t end = head.find("\r\n\r\n");
                    if (end == std::string::npos) {
                        open = head.size() < 65536;
                        continue;
                    }
                    if (head.rfind("HTTP/1.1 200", 0) != 0) break;
                    rest = head.substr(end + 4);
                    bytes = rest;
                    streaming = true;
                    const std::lock_guard<std::mutex> lock(m_mutex);
                    m_connected = true;
                    m_to = in;
                    ++m_connections;
                }
                std::vector<Event> events;
                reader.feed(bytes, events);
                if (events.empty()) continue;
                const std::lock_guard<std::mutex> lock(m_mutex);
                m_events.insert(m_events.end(), std::make_move_iterator(events.begin()), std::make_move_iterator(events.end()));
                if (m_events.size() > kMaxWaiting) m_events.erase(m_events.begin(), m_events.end() - static_cast<std::ptrdiff_t>(kMaxWaiting));
            }
            closeSocket(s);
            const std::lock_guard<std::mutex> lock(m_mutex);
            m_connected = false;
        }
        for (const auto until = Clock::now() + kAgain; !m_quit && Clock::now() < until;) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

} // namespace mkcontract::live
