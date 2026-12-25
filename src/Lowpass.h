#pragma once

// A lowpass on one playing clip. The main thread only stores the cutoff; the audio thread works out the filter from it before the next chunk.
// The filter is miniaudio's own (ma_lpf, 2nd order): ma_lpf_node_reinit would change it while the audio thread reads it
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
};

ma_result openLowpass(LowpassNode& n, ma_engine& engine, float cutoff);
void closeLowpass(LowpassNode& n);

} // namespace mkaudio
