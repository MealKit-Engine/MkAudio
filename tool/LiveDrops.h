#pragma once

// The sounds a running game dropped, collected from GET audio/state (MealKit-Contract docs/CONTRACT.md "Audio service"). The game keeps
// only its last ones and numbers them, so asking for "newer than the last number I saw" neither repeats nor loses one unnoticed.
// No window or connection here, so tests/LiveDropsTests.cpp can run it.
#include <mkcontract/Json.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <string>

namespace mkaudio::tool {

struct LiveDrop {
    double time = 0.0; // the tool's clock
    std::string event, reason;
};

class LiveDrops {
public:
    // Another game is watched
    void reset() { *this = {}; }

    // What to append to "audio/state": "" the first time (the game's whole history), then "?since=<number>"
    std::string query() const { return m_synced ? "?since=" + std::to_string(m_last) : std::string(); }

    // For a look that doesn't want them: the game writes no history it would only throw away
    static std::string noDrops() { return "?since=18446744073709551615"; }

    // One answer to that question, which came at `now`
    void take(const mkcontract::Json& state, double now) {
        const mkcontract::Json& newest = state["dropSeq"];
        m_known = newest.type == mkcontract::Json::Type::Number;
        if (!m_known) return;
        if (static_cast<uint64_t>(newest.num()) < m_last) { // the game's audio started over: the next answer has all of the new history
            m_last = 0;
            m_synced = false;
            return;
        }
        bool first = true;
        for (const mkcontract::Json& d : state["drops"].array) {
            const uint64_t number = static_cast<uint64_t>(std::max(d["seq"].num(), 0.0));
            if (number <= m_last) continue;
            const double time = now - d["age"].num();
            if (first && m_synced && number > m_last + 1) m_gaps.push_back({time, number - m_last - 1}); // more than the game keeps
            first = false;
            m_last = number;
            drops.push_back({time, d["event"].str(), d["reason"].str()});
        }
        m_synced = true;
        while (drops.size() > kMax) drops.pop_front();
        while (m_gaps.size() > kMax) m_gaps.pop_front();
    }

    // False: an older game, which doesn't say what it dropped
    bool known() const { return m_known; }

    // Drops nobody will hear about: the game had forgotten them when it was asked. Only those from `since` on
    uint64_t missed(double since = 0.0) const {
        uint64_t count = 0;
        for (const Gap& g : m_gaps)
            if (g.time >= since) count += g.count;
        return count;
    }

    std::deque<LiveDrop> drops; // oldest first

private:
    static constexpr size_t kMax = 1024;
    struct Gap {
        double time = 0.0; // of the first drop after it
        uint64_t count = 0;
    };
    std::deque<Gap> m_gaps;
    uint64_t m_last = 0;
    bool m_synced = false; // an answer came since the start: m_last counts
    bool m_known = true;
};

} // namespace mkaudio::tool
