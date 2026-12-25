#pragma once

// A node that gives what comes in to several others: the dry way first, then the sends, each with a gain of its own. A bus with sends has one behind its
// effects; a playing sound with effects or sends has one before its bus, with the effects in it.
//
// miniaudio marks for each output of such a node whether it was read in this round. An output that is attached while the node runs has the wrong mark, and
// so has one that a round left out (which happens to all that follow in a bus when a sound before them is closed at that moment): it would play a round
// late from then on. So a Tap never changes where it leads. It is made and attached while it stands still, the audio thread starts it between two rounds
// (TapGate) and puts its marks right between all rounds. Another routing is another Tap.
#include "MiniaudioConfig.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace mkaudio {

struct Chain; // Effects.h

constexpr uint32_t kMaxTapSends = 8;

struct Tap {
    ma_node_base base; // first member: miniaudio casts the ma_node* to it
    std::atomic<Chain*> chain{nullptr};
    std::atomic<float> want[1 + kMaxTapSends] = {}; // gains of the dry way and the sends. They move there within one chunk
    std::atomic<uint32_t> quiet{0};                 // frames since something louder than kTapQuiet came out
    std::atomic<bool> waits{false};                 // for the audio thread to start it
    uint32_t outputs = 0, channels = 2;
    bool made = false; // main thread
    // audio thread only
    float now[1 + kMaxTapSends] = {};
    std::vector<float> work;
    ~Tap();
    Tap() = default;
    Tap(const Tap&) = delete;
    Tap& operator=(const Tap&) = delete;
};
constexpr float kTapQuiet = 0.000316f; // -70 dB

uint32_t tapsMade(); // since the start (a test: sounds without effects and sends make none)
// Attached to all of `to` (the first is the dry way), standing still. false: miniaudio couldn't
bool openTap(Tap& tap, ma_engine& engine, const std::vector<ma_node*>& to);

// Between two rounds of the audio thread: starts Taps there, keeps their outputs together, and tells the main thread when everything the last round read
// may go
class TapGate {
public:
    void start(Tap& tap); // at the next round. One that was stopped before must have rested (passed)
    void stop(Tap& tap);  // at once. What it had to say is cut
    // The number of rounds so far: what was taken away before the call isn't read any more once passed(number)
    uint64_t rounds() const { return m_rounds.load(); }
    bool passed(uint64_t number) const { return m_rounds.load() > number; }
    void between(); // audio thread, before and after each round

private:
    static constexpr uint32_t kSlots = 512; // Taps that run: at most one for each voice, tail and bus
    std::atomic<Tap*> m_slots[kSlots] = {};
    std::atomic<uint32_t> m_used{0}; // slots from here on are empty
    std::atomic<bool> m_inside{false};
    std::atomic<uint64_t> m_rounds{0};
};

} // namespace mkaudio

// MiniaudioImpl.cpp: marks every output as read, as they are in a new node. Only between two rounds
extern "C" void mkaudioNodeMarkRead(ma_node_base* node);
