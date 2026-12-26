#pragma once

// A lowpass on one playing clip. The main thread only stores the cutoff; the audio thread works out the filter from it before the next chunk.
// The filter is miniaudio's own (ma_lpf, 2nd order): ma_lpf_node_reinit would change it while the audio thread reads it
#include "BusEffects.h" // kMaxChannels
#include "MiniaudioConfig.h"

#include <atomic>

namespace mkaudio {

struct LowpassNode {
    ma_node_base base; // first member: miniaudio casts the ma_node* to it
    std::atomic<float> cutoff{0.0f};
    // audio thread only
    ma_lpf filter;
    float applied = 0.0f;
    uint32_t channels = 0, rate = 0;
    // One that a wall, a cone or a room asks for may come into a sound that plays, and moves far: a state variable filter with the same response. It begins
    // with what is heard and its cutoff glides through each chunk. Those an event asks for by itself stay as they always sounded
    bool smooth = false, begun = false;
    float g = 0.0f, low[kMaxChannels] = {}, band[kMaxChannels] = {};
};

ma_result openLowpass(LowpassNode& n, ma_engine& engine, float cutoff, bool smooth = false);
void closeLowpass(LowpassNode& n);

} // namespace mkaudio
