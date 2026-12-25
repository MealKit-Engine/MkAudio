#pragma once

// What a clip of an event with a Program is read through: the clip, times a gain that moves evenly over 10 ms. The main thread changes volumes once
// per update, and a modulated volume would be heard as steps
#include "MiniaudioConfig.h"

#include <atomic>
#include <cstdint>
#include <string>

namespace mkaudio {

struct Slice {
    ma_data_source_base base; // first member: miniaudio casts the ma_data_source* to it
    ma_resource_manager_data_source inner;
    bool open = false;
    uint32_t channels = 1;
    uint32_t rampFrames = 480;
    std::atomic<float> gain{1.0f}; // written by the main thread
    // audio thread only
    bool started = false; // the first gain isn't a change
    float now = 1.0f, to = 1.0f, step = 0.0f;
    uint32_t left = 0; // frames of the ramp
};

// A copy of a decoded clip, or (decoded null) the file streamed. The caller checked the file's size
ma_result openSlice(Slice& s, ma_engine& engine, const ma_sound* decoded, const std::string& file);
void closeSlice(Slice& s); // after the ma_sound that reads it is gone

} // namespace mkaudio
