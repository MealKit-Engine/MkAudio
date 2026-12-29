#include "Slice.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace mkaudio {
namespace {

// miniaudio's loading thread writes to a stream once more after it said that it couldn't open it. The stream must be there until then
void settle(const ma_resource_manager_data_stream& stream) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (stream.executionCounter != 0 && stream.executionPointer == 0 && std::chrono::steady_clock::now() < end) std::this_thread::yield();
}

// From frame `at` of a fade over `over` frames, going up (step 1) or down (-1)
void fade(float* samples, uint64_t frames, uint32_t channels, uint64_t at, int step, uint64_t over) {
    float position = static_cast<float>(at);
    for (uint64_t f = 0; f < frames; ++f, position += static_cast<float>(step)) {
        const float gain = std::clamp(position / static_cast<float>(over), 0.0f, 1.0f);
        for (uint32_t c = 0; c < channels; ++c) *samples++ *= gain;
    }
}

void takeLevel(Slice& s, const float* samples, uint64_t frames) {
    constexpr float kRange = 30.0f, kLowestTop = -30.0f, kFall = 0.15f; // dB, dB, and dB in 10 ms: all of the range in 2 s
    while (frames > 0) {
        const auto now = static_cast<uint32_t>(std::min<uint64_t>(frames, s.rampFrames - s.measured));
        for (uint32_t i = 0; i < now * s.channels; ++i) s.energy += static_cast<double>(samples[i]) * static_cast<double>(samples[i]);
        for (uint32_t i = 0; i < now; ++i) {
            float mono = 0.0f;
            for (uint32_t c = 0; c < s.channels; ++c) mono += samples[size_t{i} * s.channels + c];
            s.hears->add(mono / static_cast<float>(s.channels));
        }
        samples += size_t{now} * s.channels;
        frames -= now;
        s.measured += now;
        if (s.measured < s.rampFrames) return;
        const double mean = s.energy / (static_cast<double>(s.rampFrames) * s.channels);
        const float db = mean > 1e-10 ? static_cast<float>(10.0 * std::log10(mean)) : -100.0f;
        s.top = std::clamp(std::max(db, s.top - kFall), kLowestTop, kMouthTop);
        s.level.store(std::clamp((db - s.top) / kRange + 1.0f, 0.0f, 1.0f), std::memory_order_relaxed);
        if (std::array<float, kVowels> shares; s.hears->shares(shares))
            for (size_t v = 0; v < kVowels; ++v) s.vowels[v].store(shares[v], std::memory_order_relaxed);
        s.energy = 0.0;
        s.measured = 0;
    }
}

Slice& of(ma_data_source* source) { return *reinterpret_cast<Slice*>(source); }

ma_result sliceRead(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* got) {
    Slice& s = of(source);
    ma_uint64 read = 0;
    // Looping is the inner source's. A stream's decoder does it ahead of time, between its loop points. miniaudio's range is not for streams (0.11.25):
    // it seeks at the seam, which is a gap, and one that begins late never plays. A stream that isn't ready gives MA_BUSY, which is passed on
    if (s.stream && s.length > 0 && !s.looping.load(std::memory_order_relaxed)) // the file goes on behind it
        frames = std::min<ma_uint64>(frames, s.length - std::min<uint64_t>(s.cursor.load(std::memory_order_relaxed), s.length));
    ma_result result = frames == 0 ? MA_AT_END
                       : s.stream  ? ma_resource_manager_data_stream_read_pcm_frames(&s.inner.backend.stream, out, frames, &read)
                                   : ma_data_source_read_pcm_frames(s.source(), out, frames, &read);
    const bool looping = s.looping.load(std::memory_order_relaxed);
    if (result == MA_AT_END && read == 0 && s.stream && looping) { // it began to loop when its end was already read
        s.again.store(true, std::memory_order_relaxed);
        s.cursor.store(0, std::memory_order_relaxed);
        ma_data_source_seek_to_pcm_frame(&s.inner, s.from);
        result = MA_BUSY;
    }
    if (result == MA_AT_END && read == 0 && s.joins && !s.joined && out) {
        s.joined = true;
        std::fill_n(static_cast<float*>(out), s.channels, 0.0f);
        if (got) *got = 1;
        return MA_SUCCESS;
    }
    if (got) *got = read;
    if (read == 0) return result;
    const uint64_t at = s.cursor.load(std::memory_order_relaxed);
    const bool again = s.again.load(std::memory_order_relaxed);
    const uint64_t next = at + read;
    if (looping && s.length > 0 && next >= s.loop.to) {
        s.again.store(true, std::memory_order_relaxed);
        s.cursor.store(s.loop.turned(next), std::memory_order_relaxed);
    } else {
        s.cursor.store(next, std::memory_order_relaxed);
    }
    if (!out) return result;
    if (!again && at < s.fadeIn) fade(static_cast<float*>(out), std::min<uint64_t>(read, s.fadeIn - at), s.channels, at, 1, s.fadeIn);
    if (const uint64_t out0 = s.length - s.fadeOut; !looping && s.fadeOut > 0 && next > out0) {
        const uint64_t skip = out0 > at ? out0 - at : 0;
        fade(static_cast<float*>(out) + skip * s.channels, read - skip, s.channels, s.length - std::min<uint64_t>(at + skip, s.length), -1, s.fadeOut);
    }
    if (s.measures) takeLevel(s, static_cast<const float*>(out), read);
    const float target = s.gain.load(std::memory_order_relaxed);
    if (!s.started) {
        s.started = true;
        s.now = s.to = target;
    } else if (target != s.to) {
        s.to = target;
        s.left = s.rampFrames;
        s.step = (target - s.now) / static_cast<float>(s.rampFrames);
    }
    float* sample = static_cast<float*>(out);
    const ma_uint64 ramp = std::min<ma_uint64>(read, s.left);
    for (ma_uint64 f = 0; f < ramp; ++f) {
        s.now += s.step;
        for (uint32_t c = 0; c < s.channels; ++c) *sample++ *= s.now;
    }
    s.left -= static_cast<uint32_t>(ramp);
    if (s.left == 0) s.now = s.to;
    if (s.now != 1.0f)
        for (ma_uint64 i = 0; i < (read - ramp) * s.channels; ++i) *sample++ *= s.now;
    return result;
}
ma_result sliceSeek(ma_data_source* source, ma_uint64 frame) {
    Slice& s = of(source);
    if (s.length > 0) frame = std::min<ma_uint64>(frame, s.length);
    if (s.loop.within(s.length) && s.looping.load(std::memory_order_relaxed)) frame = s.loop.turned(frame);
    s.cursor.store(frame, std::memory_order_relaxed);
    s.joined = false;
    return ma_data_source_seek_to_pcm_frame(s.source(), s.stream ? s.from + frame : frame);
}
ma_result sliceFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapCap) {
    return ma_data_source_get_data_format(of(source).source(), format, channels, rate, map, mapCap);
}
ma_result sliceCursor(ma_data_source* source, ma_uint64* cursor) {
    *cursor = of(source).cursor.load(std::memory_order_relaxed);
    return MA_SUCCESS;
}
ma_result sliceLength(ma_data_source* source, ma_uint64* length) {
    *length = of(source).length;
    return *length > 0 ? MA_SUCCESS : MA_NOT_IMPLEMENTED;
}
ma_result sliceLoop(ma_data_source* source, ma_bool32 loop) {
    of(source).looping.store(loop != 0, std::memory_order_relaxed);
    return ma_data_source_set_looping(of(source).source(), loop);
}
const ma_data_source_vtable kSliceVtable = {sliceRead, sliceSeek, sliceFormat, sliceCursor, sliceLength, sliceLoop,
                                            MA_DATA_SOURCE_SELF_MANAGED_RANGE_AND_LOOP_POINT};

void closeInner(Slice& s) {
    if (s.synth) closeSynth(*s.synth);
    else ma_resource_manager_data_source_uninit(&s.inner);
    s.synth.reset();
}

// The last of opening, when the inner source is there
ma_result finish(Slice& s, ma_engine& engine, bool loop, bool again, uint64_t start) {
    s.looping.store(loop, std::memory_order_relaxed);
    s.again.store(again, std::memory_order_relaxed);
    s.cursor.store(start, std::memory_order_relaxed);
    ma_format format = ma_format_unknown;
    ma_uint32 channels = 0;
    ma_data_source_config config = ma_data_source_config_init();
    config.vtable = &kSliceVtable;
    ma_result r = ma_data_source_get_data_format(s.source(), &format, &channels, nullptr, nullptr, 0);
    if (r == MA_SUCCESS) r = format == ma_format_f32 ? ma_data_source_init(&config, &s.base) : MA_FORMAT_NOT_SUPPORTED; // the engine decodes to float
    if (r != MA_SUCCESS) {
        closeInner(s);
        return r;
    }
    s.channels = channels;
    s.rampFrames = std::max(ma_engine_get_sample_rate(&engine) / 100u, 1u);
    s.gain.store(1.0f, std::memory_order_relaxed);
    s.started = s.joined = false;
    s.left = 0;
    s.level.store(0.0f, std::memory_order_relaxed);
    for (std::atomic<float>& v : s.vowels) v.store(0.0f, std::memory_order_relaxed);
    s.hears = s.measures ? std::make_unique<Vowels>(ma_engine_get_sample_rate(&engine)) : nullptr;
    s.energy = 0.0;
    s.measured = 0;
    s.top = kMouthTop;
    s.open = true;
    return MA_SUCCESS;
}

uint64_t framesOf(double seconds, double rate) { return static_cast<uint64_t>(std::llround(std::clamp(seconds, 0.0, 1e6) * rate)); }

} // namespace

LoopRegion loopRegion(const ClipCut& cut, uint64_t length, double rate) {
    if (cut.loopFrom <= 0.0 && cut.loopTo <= 0.0) return {0, length};
    const uint64_t begin = framesOf(cut.from, rate), end = begin + length;
    const uint64_t from = cut.loopFrom > 0.0 ? framesOf(cut.loopFrom, rate) : begin;
    uint64_t to = cut.loopTo > 0.0 ? framesOf(cut.loopTo, rate) : end;
    if (to > end && to - end <= framesOf(0.005, rate)) to = end; // rounding, and files whose rate was changed
    if (from < begin || to > end || to < from + kMinLoop) return {0, length};
    return {from - begin, to - begin};
}

ma_result openSlice(Slice& s, ma_engine& engine, const ma_sound* decoded, const std::string& file, uint64_t whole, const ClipCut& cut, bool loop, double at,
                    bool again) {
    ma_resource_manager* manager = ma_engine_get_resource_manager(&engine);
    const double rate = ma_engine_get_sample_rate(&engine);
    s.from = framesOf(cut.from, rate);
    const uint64_t to = cut.to > 0.0 ? framesOf(cut.to, rate) : UINT64_MAX;
    if (to <= s.from) return MA_INVALID_ARGS;
    s.stream = !decoded;
    auto start = static_cast<uint64_t>(std::max(at, 0.0) * rate); // as Impl::place does
    ma_result r;
    ma_uint64 frames = 0;
    const auto measure = [&] { // what of the file plays, and where in it that starts
        s.whole = whole;
        s.length = whole > 0 ? std::min(to, whole) - std::min(s.from, whole) : 0;
        s.loop = {0, s.length};
        if (s.length == 0) return whole == 0;
        if (loop && decoded) s.loop = loopRegion(cut, s.length, rate); // a seek in a stream isn't exact to the sample
        if (loop && start >= s.loop.to) {
            again = true;
            start = s.loop.turned(start);
        }
        start = std::min(start, s.length);
        return true;
    };
    if (decoded) {
        r = ma_resource_manager_data_source_init_copy(manager, decoded->pResourceManagerDataSource, &s.inner);
        if (r == MA_SUCCESS && ma_data_source_get_length_in_pcm_frames(&s.inner, &frames) == MA_SUCCESS) whole = frames;
    } else { // as ma_sound_init_from_file does it. It gets the loop and the start now: its first pages are read before this returns
        if (!measure()) return MA_INVALID_ARGS;
        ma_resource_manager_data_source_config config = ma_resource_manager_data_source_config_init();
        config.pFilePath = file.c_str();
        config.flags = MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM | MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_WAIT_INIT;
        config.loopPointBegInPCMFrames = s.from;
        config.loopPointEndInPCMFrames = whole > 0 ? std::min(to, whole) : to;
        config.isLooping = loop;
        config.initialSeekPointInPCMFrames = s.from + start;
        r = ma_resource_manager_data_source_init_ex(manager, &config, &s.inner);
        if (r != MA_SUCCESS) settle(s.inner.backend.stream);
        else if (ma_resource_manager_data_stream_get_length_in_pcm_frames(&s.inner.backend.stream, &frames) == MA_SUCCESS) whole = frames;
    }
    if (r != MA_SUCCESS) return r;
    if (!measure()) {
        ma_resource_manager_data_source_uninit(&s.inner);
        return MA_INVALID_ARGS;
    }
    if (decoded) {
        if (s.from > 0 || s.length < s.whole) ma_data_source_set_range_in_pcm_frames(&s.inner, s.from, s.from + s.length);
        if (s.loop.within(s.length)) ma_data_source_set_loop_point_in_pcm_frames(&s.inner, s.loop.from, s.loop.to);
        ma_data_source_set_looping(&s.inner, loop);
        ma_data_source_seek_to_pcm_frame(&s.inner, start);
    }
    s.fadeIn = std::min(framesOf(cut.fadeIn, rate), loop ? s.loop.to : s.length);
    s.fadeOut = std::min(framesOf(cut.fadeOut, rate), s.length);
    return finish(s, engine, loop, again, start);
}

ma_result openSynthSlice(Slice& s, ma_engine& engine, const SynthDef& def, uint32_t seed, bool loop, double at) {
    const uint32_t rate = ma_engine_get_sample_rate(&engine);
    s.synth = std::make_unique<SynthSource>();
    if (const ma_result r = openSynth(*s.synth, def, seed, rate, loop, at); r != MA_SUCCESS) {
        s.synth.reset();
        return r;
    }
    s.stream = false;
    s.from = 0;
    s.whole = s.length = s.synth->synth.length();
    s.loop = {0, s.length};
    s.fadeIn = s.fadeOut = 0;
    auto start = static_cast<uint64_t>(std::max(at, 0.0) * rate);
    if (s.length > 0) start = loop ? start % s.length : std::min(start, s.length);
    return finish(s, engine, loop, start > 0, start);
}

void closeSlice(Slice& s) {
    if (!s.open) return;
    ma_data_source_uninit(&s.base);
    closeInner(s);
    s.open = false;
}

} // namespace mkaudio
