#include "Vorbis.h"

#include <algorithm>
#include <climits>
#include <cstring>

namespace mkaudio {
namespace {

using Bytes = std::shared_ptr<const std::vector<uint8_t>>;

struct VorbisSource {
    ma_data_source_base base; // first member: miniaudio casts the ma_data_source* to it
    Bytes bytes;
    stb_vorbis* stb = nullptr;
    ma_uint32 channels = 0, rate = 0;
    ma_uint64 cursor = 0, length = 0;
    ~VorbisSource() {
        if (stb) stb_vorbis_close(stb);
    }
};
VorbisSource& of(ma_data_source* source) { return *static_cast<VorbisSource*>(source); }

ma_result vorbisRead(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* got) {
    VorbisSource& v = of(source);
    float* to = static_cast<float*>(out);
    const ma_uint64 most = std::min(frames, v.length - v.cursor);
    ma_uint64 n = 0;
    while (n < most) {
        const int part = static_cast<int>(std::min<ma_uint64>(most - n, 65536)) * static_cast<int>(v.channels);
        const int read = stb_vorbis_get_samples_float_interleaved(v.stb, static_cast<int>(v.channels), to + n * v.channels, part);
        if (read <= 0) break;
        n += static_cast<ma_uint64>(read);
    }
    v.cursor += n;
    if (got) *got = n;
    return n == 0 && frames > 0 ? MA_AT_END : MA_SUCCESS;
}
ma_result vorbisSeek(ma_data_source* source, ma_uint64 frame) {
    VorbisSource& v = of(source);
    frame = std::min(frame, v.length);
    if (frame == 0) stb_vorbis_seek_start(v.stb);
    else if (frame < v.length && !stb_vorbis_seek(v.stb, static_cast<unsigned int>(frame))) return MA_ERROR;
    v.cursor = frame; // at the end nothing is read any more
    return MA_SUCCESS;
}
ma_result vorbisFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapCap) {
    const VorbisSource& v = of(source);
    if (format) *format = ma_format_f32;
    if (channels) *channels = v.channels;
    if (rate) *rate = v.rate;
    if (map) ma_channel_map_init_standard(ma_standard_channel_map_vorbis, map, mapCap, v.channels);
    return MA_SUCCESS;
}
ma_result vorbisCursor(ma_data_source* source, ma_uint64* cursor) {
    *cursor = of(source).cursor;
    return MA_SUCCESS;
}
ma_result vorbisLength(ma_data_source* source, ma_uint64* length) {
    *length = of(source).length;
    return MA_SUCCESS;
}
ma_data_source_vtable g_vorbisSource = {vorbisRead, vorbisSeek, vorbisFormat, vorbisCursor, vorbisLength, nullptr, 0};

ma_result open(Bytes bytes, ma_data_source** out) {
    if (bytes->size() < 4 || bytes->size() > static_cast<size_t>(INT_MAX) || std::memcmp(bytes->data(), "OggS", 4) != 0) return MA_NO_BACKEND;
    auto v = std::make_unique<VorbisSource>();
    v->bytes = std::move(bytes);
    int error = 0;
    v->stb = stb_vorbis_open_memory(v->bytes->data(), static_cast<int>(v->bytes->size()), &error, nullptr);
    if (!v->stb) return MA_NO_BACKEND;
    const stb_vorbis_info info = stb_vorbis_get_info(v->stb);
    v->channels = static_cast<ma_uint32>(std::max(info.channels, 0));
    v->rate = info.sample_rate;
    v->length = stb_vorbis_stream_length_in_samples(v->stb);
    if (v->length == 0 || v->channels == 0 || v->rate == 0) return MA_NO_BACKEND; // its last page is missing: miniaudio decides
    ma_data_source_config config = ma_data_source_config_init();
    config.vtable = &g_vorbisSource;
    if (const ma_result r = ma_data_source_init(&config, &v->base); r != MA_SUCCESS) return r;
    *out = v.release();
    return MA_SUCCESS;
}

ma_result vorbisInit(void* user, ma_read_proc onRead, ma_seek_proc onSeek, ma_tell_proc, void* file, const ma_decoding_backend_config*, const ma_allocation_callbacks*,
                     ma_data_source** out) {
    if (const auto* files = static_cast<const DecoderFiles*>(user); files && files->bytes)
        if (Bytes there = files->bytes(*static_cast<const ma_decoder*>(file))) return open(std::move(there), out); // miniaudio hands its decoder on as `file`
    std::vector<uint8_t> bytes(4);
    size_t got = 0;
    if (onRead(file, bytes.data(), 4, &got) != MA_SUCCESS || got < 4 || std::memcmp(bytes.data(), "OggS", 4) != 0) return MA_NO_BACKEND; // no more of a WAV is read
    if (onSeek(file, 0, ma_seek_origin_start) != MA_SUCCESS) return MA_NO_BACKEND;
    size_t size = 0;
    for (;;) {
        got = 0;
        bytes.resize(size + std::max<size_t>(size, 65536));
        const ma_result r = onRead(file, bytes.data() + size, bytes.size() - size, &got);
        size += got;
        if (r != MA_SUCCESS || got == 0) break;
    }
    bytes.resize(size);
    return open(std::make_shared<const std::vector<uint8_t>>(std::move(bytes)), out);
}
void vorbisUninit(void*, ma_data_source* source, const ma_allocation_callbacks*) {
    ma_data_source_uninit(source);
    delete static_cast<VorbisSource*>(source);
}

} // namespace

ma_decoding_backend_vtable g_vorbisDecoder = {vorbisInit, nullptr, nullptr, nullptr, vorbisUninit};

} // namespace mkaudio
