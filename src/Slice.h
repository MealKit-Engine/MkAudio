#pragma once

// What a clip of an event with a Program is read through: the part of it between two points, its fades, and a gain that moves evenly over 10 ms. The main thread changes volumes once
// per update, and a modulated volume would be heard as steps
#include "MiniaudioConfig.h"
#include "SynthSource.h"
#include "Vowels.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace mkaudio {

// Of a clip part (NodeDef::from, to, fadeIn, fadeOut), seconds of the file. The loop points only if it loops
struct ClipCut {
    double from = 0.0, to = 0.0; // to 0: the end
    double fadeIn = 0.0, fadeOut = 0.0;
    double loopFrom = 0.0, loopTo = 0.0; // 0: `from`, and the end
    bool operator==(const ClipCut&) const = default;
};

// What a loop goes round in: frames, counted from where the clip begins
struct LoopRegion {
    uint64_t from = 0, to = 0;
    bool within(uint64_t length) const { return from > 0 || to < length; } // not all of it
    uint64_t turned(uint64_t frame) const { return frame < to || to <= from ? frame : from + (frame - from) % (to - from); }
};
constexpr float kMouthTop = -15.0f; // dB, RMS
constexpr uint64_t kMinLoop = 32; // frames. A shorter region is none: it would seek all the time
LoopRegion loopRegion(const ClipCut& cut, uint64_t length, double rate); // length: what plays of the clip. All of it if the points are no good

struct Slice {
    ma_data_source_base base; // first member: miniaudio casts the ma_data_source* to it
    ma_resource_manager_data_source inner;
    std::unique_ptr<SynthSource> synth; // read in its place: a sound without a file
    ma_data_source* source() { return synth ? static_cast<ma_data_source*>(synth.get()) : &inner; }
    bool open = false;
    uint32_t channels = 1;
    uint32_t rampFrames = 480;
    // Frames, set when it opens. Positions count from `from`
    uint64_t whole = 0;       // the file
    uint64_t from = 0;        // where it begins in the file
    uint64_t length = 0;      // what plays of it (0: not known)
    uint64_t fadeIn = 0, fadeOut = 0;
    LoopRegion loop; // while it loops
    bool stream = false;
    // Give a frame of silence after the end. miniaudio's pitch stage puts out what it got a frame later and drops its last one: without this there is a
    // hole of one frame where the next clip of a timeline follows on. It is a member and not a rule, plain events don't have it either
    bool joins = false;
    std::atomic<float> gain{1.0f}; // written by the main thread
    std::atomic<uint64_t> cursor{0};
    std::atomic<bool> looping{false};
    std::atomic<bool> again{false}; // its loop came round
    bool measures = false;          // set before it opens: `level` is kept
    std::atomic<float> level{0.0f}; // how loud the last 10 ms were, 0..1, for a mouth
    std::array<std::atomic<float>, kVowels> vowels{}; // what it says: a, i, u, e, o, adding up to 1 (all 0: nothing yet)
    // audio thread only
    bool joined = false;  // it gave that frame
    bool started = false; // the first gain isn't a change
    float now = 1.0f, to = 1.0f, step = 0.0f;
    uint32_t left = 0; // frames of the ramp
    double energy = 0.0; // of `level`: what came of its 10 ms
    uint32_t measured = 0;
    std::unique_ptr<Vowels> hears; // while it measures
    float top = kMouthTop; // dB: what counts as wide open. It falls slowly, so that quiet recordings move the mouth too
};

// A copy of a decoded clip, or (decoded null) the file streamed. The caller checked the file's size. at: seconds after `from` it starts at (a loop
// wraps around). whole: the file's length in frames (0: not known, then a stream can't start in its middle or loop a part right). again: it is a loop that was there before, and doesn't fade in. MA_INVALID_ARGS: the cut leaves nothing
ma_result openSlice(Slice& s, ma_engine& engine, const ma_sound* decoded, const std::string& file, uint64_t whole, const ClipCut& cut, bool loop, double at,
                    bool again);
// A sound without a file. seed: never 0. One that loops without an end has no length, and begins anew wherever `at` is
ma_result openSynthSlice(Slice& s, ma_engine& engine, const SynthDef& def, uint32_t seed, bool loop, double at);
void closeSlice(Slice& s); // after the ma_sound that reads it is gone

} // namespace mkaudio
