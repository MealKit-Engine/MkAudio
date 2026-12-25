#include "Slice.h"

#include <algorithm>
#include <chrono>
#include <thread>

namespace mkaudio {
namespace {

// miniaudio's loading thread writes to a stream once more after it said that it couldn't open it. The stream must be there until then
void settle(const ma_resource_manager_data_stream& stream) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (stream.executionCounter != 0 && stream.executionPointer == 0 && std::chrono::steady_clock::now() < end) std::this_thread::yield();
}

Slice& of(ma_data_source* source) { return *reinterpret_cast<Slice*>(source); }

ma_result sliceRead(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* got) {
    Slice& s = of(source);
    ma_uint64 read = 0;
    // Looping and the end are the inner source's. A stream that isn't ready gives MA_BUSY, which is passed on
    const ma_result result = ma_data_source_read_pcm_frames(&s.inner, out, frames, &read);
    if (got) *got = read;
    if (!out || read == 0) return result;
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
ma_result sliceSeek(ma_data_source* source, ma_uint64 frame) { return ma_data_source_seek_to_pcm_frame(&of(source).inner, frame); }
ma_result sliceFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapCap) {
    return ma_data_source_get_data_format(&of(source).inner, format, channels, rate, map, mapCap);
}
ma_result sliceCursor(ma_data_source* source, ma_uint64* cursor) { return ma_data_source_get_cursor_in_pcm_frames(&of(source).inner, cursor); }
ma_result sliceLength(ma_data_source* source, ma_uint64* length) { return ma_data_source_get_length_in_pcm_frames(&of(source).inner, length); }
ma_result sliceLoop(ma_data_source* source, ma_bool32 loop) { return ma_data_source_set_looping(&of(source).inner, loop); }
const ma_data_source_vtable kSliceVtable = {sliceRead, sliceSeek, sliceFormat, sliceCursor, sliceLength, sliceLoop,
                                            MA_DATA_SOURCE_SELF_MANAGED_RANGE_AND_LOOP_POINT};

} // namespace

ma_result openSlice(Slice& s, ma_engine& engine, const ma_sound* decoded, const std::string& file) {
    ma_resource_manager* manager = ma_engine_get_resource_manager(&engine);
    ma_result r;
    if (decoded) {
        r = ma_resource_manager_data_source_init_copy(manager, decoded->pResourceManagerDataSource, &s.inner);
    } else { // as ma_sound_init_from_file does it
        r = ma_resource_manager_data_source_init(manager, file.c_str(),
                                                 MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_STREAM | MA_RESOURCE_MANAGER_DATA_SOURCE_FLAG_WAIT_INIT, nullptr, &s.inner);
        if (r != MA_SUCCESS) settle(s.inner.backend.stream);
    }
    if (r != MA_SUCCESS) return r;
    ma_format format = ma_format_unknown;
    ma_uint32 channels = 0;
    ma_data_source_config config = ma_data_source_config_init();
    config.vtable = &kSliceVtable;
    r = ma_data_source_get_data_format(&s.inner, &format, &channels, nullptr, nullptr, 0);
    if (r == MA_SUCCESS) r = format == ma_format_f32 ? ma_data_source_init(&config, &s.base) : MA_FORMAT_NOT_SUPPORTED; // the engine decodes to float
    if (r != MA_SUCCESS) {
        ma_resource_manager_data_source_uninit(&s.inner);
        return r;
    }
    s.channels = channels;
    s.rampFrames = std::max(ma_engine_get_sample_rate(&engine) / 100u, 1u);
    s.gain.store(1.0f, std::memory_order_relaxed);
    s.started = false;
    s.left = 0;
    s.open = true;
    return MA_SUCCESS;
}

void closeSlice(Slice& s) {
    if (!s.open) return;
    ma_data_source_uninit(&s.base);
    ma_resource_manager_data_source_uninit(&s.inner);
    s.open = false;
}

} // namespace mkaudio
