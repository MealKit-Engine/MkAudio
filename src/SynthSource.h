#pragma once

// A sound without a file as miniaudio reads it, the inner source of a Slice. Repeating a Ui sound is done by miniaudio, which seeks to 0 at its end;
// wind and engines that loop have no end
#include "MiniaudioConfig.h"
#include "SynthVoice.h"

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace mkaudio {

struct SynthSource {
    ma_data_source_base base; // first member: miniaudio casts the ma_data_source* to it
    Synth synth;              // the audio thread's once a sound reads it
    uint32_t rate = 48000;
    std::atomic<float> targets[kSynthValues] = {}; // values of the keys, written by the main thread
    std::atomic<uint64_t> cursor{0};
};

namespace synth_source {

inline SynthSource& of(ma_data_source* source) { return *reinterpret_cast<SynthSource*>(source); }
inline void take(SynthSource& s) {
    for (uint32_t i = 0; i < kSynthValues; ++i) s.synth.set(i, s.targets[i].load(std::memory_order_relaxed));
}
inline ma_result read(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* got) {
    SynthSource& s = of(source);
    take(s);
    const uint32_t n = s.synth.render(static_cast<float*>(out), static_cast<uint32_t>(std::min<ma_uint64>(frames, 1u << 20)));
    s.cursor.store(s.cursor.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
    if (got) *got = n;
    return n > 0 ? MA_SUCCESS : MA_AT_END;
}
inline ma_result seek(ma_data_source* source, ma_uint64 frame) {
    SynthSource& s = of(source);
    if (s.synth.length() > 0) { // one that has no end just goes on
        frame = std::min<ma_uint64>(frame, s.synth.length());
        take(s);
        s.synth.seek(frame);
    }
    s.cursor.store(frame, std::memory_order_relaxed);
    return MA_SUCCESS;
}
inline ma_result format(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapCap) {
    if (format) *format = ma_format_f32;
    if (channels) *channels = 1;
    if (rate) *rate = of(source).rate;
    if (map) ma_channel_map_init_standard(ma_standard_channel_map_default, map, mapCap, 1);
    return MA_SUCCESS;
}
inline ma_result position(ma_data_source* source, ma_uint64* cursor) {
    *cursor = of(source).cursor.load(std::memory_order_relaxed);
    return MA_SUCCESS;
}
inline ma_result length(ma_data_source* source, ma_uint64* length) {
    *length = of(source).synth.length();
    return *length > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED;
}
inline const ma_data_source_vtable kVtable = {read, seek, format, position, length, nullptr, 0};

} // namespace synth_source

// seed: never 0, the caller draws one if the part has none. at: seconds after its start, for one that was silent for a while. A kind that
// loops without an end begins anew
inline ma_result openSynth(SynthSource& s, const SynthDef& def, uint32_t seed, uint32_t rate, bool loop, double at) {
    ma_data_source_config config = ma_data_source_config_init();
    config.vtable = &synth_source::kVtable;
    const ma_result r = ma_data_source_init(&config, &s.base);
    if (r != MA_SUCCESS) return r;
    s.rate = rate;
    s.synth.start(def, seed, rate, loop);
    for (uint32_t i = 0; i < kSynthValues; ++i) s.targets[i].store(def.values[i], std::memory_order_relaxed);
    s.cursor.store(0, std::memory_order_relaxed);
    if (at > 0.0 && s.synth.length() > 0) {
        auto frame = static_cast<uint64_t>(at * static_cast<double>(rate));
        if (loop) frame %= s.synth.length();
        synth_source::seek(&s.base, frame);
    }
    ma_data_source_set_looping(&s.base, loop);
    return MA_SUCCESS;
}
inline void closeSynth(SynthSource& s) { ma_data_source_uninit(&s.base); }
// What a curve gives, from the main thread while it plays
inline void turnSynth(SynthSource& s, uint32_t key, float value) {
    if (key < kSynthValues) s.targets[key].store(value, std::memory_order_relaxed);
}

} // namespace mkaudio
