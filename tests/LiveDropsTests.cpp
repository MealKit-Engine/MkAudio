// tool/LiveDrops.h: the drops of a running game, collected from its audio/state answers
#include "LiveDrops.h"

#include <cmath>
#include <cstdio>
#include <string>

using mkaudio::tool::LiveDrops;

namespace {

int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("  FAIL line %d: %s\n", __LINE__, #condition);       \
            ++failures;                                                      \
        }                                                                    \
    } while (false)

// What a game answers that keeps its last `kept` drops, dropped one a second, the newest just now
mkcontract::Json game(uint64_t newest, uint64_t kept, uint64_t since = 0) {
    std::string text = "{\"stats\":{},\"dropSeq\":" + std::to_string(newest) + ",\"drops\":[";
    bool first = true;
    for (uint64_t n = newest > kept ? newest - kept + 1 : 1; n <= newest; ++n) {
        if (n <= since) continue;
        text += std::string(first ? "" : ",") + "{\"seq\":" + std::to_string(n) + ",\"event\":\"e" + std::to_string(n) +
                "\",\"reason\":\"cooldown\",\"age\":" + std::to_string(newest - n) + "}";
        first = false;
    }
    mkcontract::Json out;
    CHECK(mkcontract::Json::parse(text + "]}", out));
    return out;
}

void olderGame() {
    LiveDrops d;
    CHECK(d.known()); // nothing is said about a game that hasn't answered
    mkcontract::Json state;
    CHECK(mkcontract::Json::parse("{\"stats\":{\"realVoices\":1},\"voices\":[]}", state));
    d.take(state, 5.0);
    CHECK(!d.known() && d.drops.empty() && d.missed() == 0);
    CHECK(d.query().empty());
    d.reset();
    CHECK(d.known());
}

void polls() {
    LiveDrops d;
    CHECK(d.query().empty());
    d.take(game(0, 4), 1.0); // nothing dropped yet
    CHECK(d.known() && d.drops.empty() && d.query() == "?since=0");
    d.take(game(3, 4, 0), 10.0);
    CHECK(d.drops.size() == 3 && d.missed() == 0 && d.query() == "?since=3");
    CHECK(d.drops[0].event == "e1" && d.drops[0].reason == "cooldown");
    CHECK(std::fabs(d.drops[0].time - 8.0) < 1e-9 && std::fabs(d.drops[2].time - 10.0) < 1e-9); // age to the tool's time
    d.take(game(3, 4, 3), 10.1); // nothing new
    d.take(game(3, 4), 10.2);    // a game that ignores since
    CHECK(d.drops.size() == 3);
    d.take(game(5, 4, 3), 12.0);
    CHECK(d.drops.size() == 5 && d.drops.back().event == "e5" && d.missed() == 0);
}

void gaps() {
    LiveDrops d;
    d.take(game(100, 4), 1.0); // what went before the first look isn't a gap
    CHECK(d.drops.size() == 4 && d.missed() == 0);
    d.take(game(110, 4, 100), 20.0); // 101..106 are forgotten, 107 is 3 seconds old
    CHECK(d.drops.size() == 8 && d.missed() == 6);
    CHECK(d.missed(17.0) == 6 && d.missed(17.5) == 0);
}

void restart() {
    LiveDrops d;
    d.take(game(50, 4), 1.0);
    d.take(game(2, 4, 50), 2.0); // the numbers started over; since=50 hid the new ones
    CHECK(d.drops.size() == 4 && d.query().empty());
    d.take(game(2, 4), 3.0);
    CHECK(d.drops.size() == 6 && d.drops.back().event == "e2" && d.missed() == 0 && d.query() == "?since=2");
    d.reset();
    CHECK(d.drops.empty() && d.query().empty());
}

void cap() {
    LiveDrops d;
    for (uint64_t n = 0; n < 3000; n += 100) d.take(game(n + 100, 256, n), static_cast<double>(n));
    CHECK(d.drops.size() == 1024 && d.drops.back().event == "e3000" && d.missed() == 0);
}

} // namespace

int main() {
    olderGame();
    polls();
    gaps();
    restart();
    cap();
    std::printf("live drops: %s\n", failures ? "FAIL" : "ok");
    return failures ? 1 : 0;
}
