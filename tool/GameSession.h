#pragma once

// What the tool asks of running games over time: a recording that is copied while it is made, and things that are on only while someone looks.
// No window or connection here, so tests/ToolStateTests.cpp can run it.
#include <algorithm>
#include <cstdint>
#include <exception>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// Like std::async, but whoever lets go of the answer doesn't wait for it: the tool closes while a game still works on a request.
// `work` must own all it uses
template <class F>
auto inBackground(F work) -> std::future<std::invoke_result_t<F&>> {
    using Result = std::invoke_result_t<F&>;
    auto promise = std::make_shared<std::promise<Result>>();
    std::future<Result> answer = promise->get_future();
    std::thread([promise, work = std::move(work)]() mutable {
        try {
            promise->set_value(work());
        } catch (...) {
            promise->set_exception(std::current_exception());
        }
    }).detach();
    return answer;
}

// Whether a process with this number runs on this computer (GameSession.cpp)
bool processRuns(uint32_t pid);

// ---------------------------------------------------------------- A recording in a game

inline constexpr double kGoneSeconds = 2.0;   // without an answer, until a game that isn't there any more counts as gone
inline constexpr double kSilentSeconds = 4.0; // until the user is told that the game doesn't answer
inline constexpr int kDataTimeoutMs = 3000;

struct GameSigns {
    bool listed = true;   // among the running games. One that crashed can stay there
    bool runs = true;     // its process
    bool refused = false; // the last request failed at once, not by waiting: nobody listens
    double silent = 0.0;  // seconds since its last answer
};
// A game that loads or stands at a breakpoint doesn't answer either. That isn't the end of the recording
inline bool gameGone(const GameSigns& s) { return s.silent > kGoneSeconds && (!s.listed || (!s.runs && s.refused)); }

// ---------------------------------------------------------------- On and off

// Asks of games that have to arrive, such as "audio/profile" off: again until the game answers. The caller has the connection
class GameSwitches {
public:
    struct Ask {
        uint32_t pid = 0;
        std::string route, body;
        double next = 0.0; // not before this time
        int tries = 0;
    };
    // The newest one for a route counts. Not for a game that doesn't know the route
    void want(uint32_t pid, const std::string& route, const std::string& body) {
        forget(pid, route);
        if (!old(pid, route)) m_asks.push_back({pid, route, body, 0.0, 0});
    }
    void forget(uint32_t pid, const std::string& route) {
        std::erase_if(m_asks, [&](const Ask& a) { return a.pid == pid && a.route == route; });
    }
    bool waits(uint32_t pid, const std::string& route) const {
        return std::any_of(m_asks.begin(), m_asks.end(), [&](const Ask& a) { return a.pid == pid && a.route == route; });
    }
    bool old(uint32_t pid, const std::string& route) const { return m_old.contains({pid, route}); } // answered 404

    // The next one to send, if it is time. Those of games that have ended go
    std::optional<Ask> due(const std::vector<uint32_t>& running, double now) {
        std::erase_if(m_asks, [&](const Ask& a) { return std::find(running.begin(), running.end(), a.pid) == running.end(); });
        for (const Ask& a : m_asks)
            if (a.next <= now) return a;
        return std::nullopt;
    }
    // status: of the answer, 0 for none
    void answered(const Ask& asked, int status, double now) {
        if (status == 404) m_old.insert({asked.pid, asked.route});
        const auto at = std::find_if(m_asks.begin(), m_asks.end(), [&](const Ask& a) { return a.pid == asked.pid && a.route == asked.route && a.body == asked.body; });
        if (at == m_asks.end()) return; // something else is wanted by now
        if (status != 0 || ++at->tries >= kTries) m_asks.erase(at);
        else at->next = now + 1.0;
    }
    std::vector<Ask> takeAll() { return std::exchange(m_asks, {}); }

private:
    static constexpr int kTries = 600;
    std::vector<Ask> m_asks;
    std::set<std::pair<uint32_t, std::string>> m_old;
};

} // namespace mkaudio::tool
