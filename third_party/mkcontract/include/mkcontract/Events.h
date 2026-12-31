#pragma once

#include "mkcontract/Live.h"

#include <atomic>
#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// The event stream of a running game or editor (GET api/events, docs/CONTRACT.md "Live connection"; target mkcontract_client).
namespace mkcontract::live {

struct Event {
    std::string topic, data; // data is JSON
};

// Server-Sent Events out of the bytes as they arrive, in pieces of any size
class EventReader {
public:
    static constexpr size_t kMaxEvent = 4u << 20; // a longer one is left out
    void feed(std::string_view bytes, std::vector<Event>& out);
    void reset() { *this = EventReader{}; }

private:
    void line(std::string_view text, std::vector<Event>& out);
    std::string m_line, m_topic, m_data;
    bool m_hasData = false, m_tooLong = false, m_afterReturn = false;
};

// Follows the topics of one game or editor of a project on a thread of its own. It waits for one to start, and connects again (to the same one, or
// to the next) when the connection ends: a tool only asks for what has come.
class EventStream {
public:
    static constexpr size_t kMaxWaiting = 4096; // events nobody took: the oldest go first

    EventStream() = default;
    ~EventStream() { stop(); }
    EventStream(const EventStream&) = delete;
    EventStream& operator=(const EventStream&) = delete;

    // kind: "game", "editor", or empty for whichever answers. The same call again changes nothing
    void follow(const std::string& project, const std::string& kind, std::vector<std::string> topics);
    void stop(); // waits for the thread
    std::vector<Event> take(); // what has come since the last call, oldest first
    bool connected(Instance* to = nullptr) const;
    unsigned connections() const; // how often it has connected: more than before means that events may be missing in between

private:
    void run(std::string project, std::string kind, std::string topics);

    std::string m_project, m_kind;
    std::vector<std::string> m_topics;
    mutable std::mutex m_mutex;
    std::vector<Event> m_events;
    Instance m_to;
    bool m_connected = false;
    unsigned m_connections = 0;
    std::atomic<bool> m_quit{false};
    std::thread m_thread;
};

} // namespace mkcontract::live
