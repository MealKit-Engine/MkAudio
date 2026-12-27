// Ogg Opus as a decoder of miniaudio (mkaudio/Opus.h). The packets of a file are kept as they are, a few kB per second, and decoded while it is read:
// so there is no seeking in the file, and any place is found with a table.
#include "mkaudio/Opus.h"

#include "../MiniaudioConfig.h"

#include <opus.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <vector>

namespace mkaudio {
namespace {

constexpr uint32_t kRate = 48000;
constexpr uint32_t kMaxPacketFrames = 5760; // 120 ms
constexpr uint32_t kPreRoll = 7680;         // 160 ms before the place of a seek. With the 80 ms of RFC 7845 a tone comes back 1 dB off, and that is a step at the seam of a loop
constexpr uint64_t kMaxFrames = uint64_t{kRate} * 3600; // a small broken file could claim days

uint32_t u16(const uint8_t* p) { return p[0] | static_cast<uint32_t>(p[1]) << 8; }
uint64_t u64(const uint8_t* p) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = v << 8 | p[i];
    return v;
}

struct Packet {
    size_t at = 0, size = 0; // in OpusClip::bytes
    uint64_t start = 0;      // frames before it, with those that are skipped
    uint32_t frames = 0;
};

struct OpusClip { // miniaudio takes it for its first member
    ma_data_source_base base;
    OpusDecoder* decoder = nullptr;
    uint32_t channels = 0;
    uint64_t skip = 0, length = 0; // frames at the start that aren't heard, and those that are
    std::vector<uint8_t> bytes;
    std::vector<Packet> packets;

    uint64_t cursor = 0;
    size_t next = 0; // packet
    float block[kMaxPacketFrames * 2]; // the decoded packet before `next`
    uint64_t blockStart = 0;
    uint32_t blockFrames = 0;

    ~OpusClip() {
        if (decoder) opus_decoder_destroy(decoder);
    }
    void decodeNext();
    void seek(uint64_t frame);
    uint64_t read(float* out, uint64_t frames);
};

void OpusClip::decodeNext() {
    const Packet& p = packets[next++];
    const int got = opus_decode_float(decoder, bytes.data() + p.at, static_cast<opus_int32>(p.size), block, static_cast<int>(kMaxPacketFrames), 0);
    const uint32_t good = got > 0 ? std::min(static_cast<uint32_t>(got), p.frames) : 0; // a broken packet is silent
    std::fill(block + static_cast<size_t>(good) * channels, block + static_cast<size_t>(p.frames) * channels, 0.0f);
    blockStart = p.start;
    blockFrames = p.frames;
}

void OpusClip::seek(uint64_t frame) {
    cursor = std::min(frame, length);
    const uint64_t want = cursor + skip;
    if (blockFrames > 0 && want >= blockStart && want <= blockStart + blockFrames) return; // goes on as it is
    const uint64_t from = want > kPreRoll ? want - kPreRoll : 0;
    const auto after = std::upper_bound(packets.begin(), packets.end(), from, [](uint64_t f, const Packet& p) { return f < p.start; });
    next = static_cast<size_t>(after - packets.begin()) - 1; // the first one starts at 0
    opus_decoder_ctl(decoder, OPUS_RESET_STATE);
    blockFrames = 0;
    while (next < packets.size() && (blockFrames == 0 || blockStart + blockFrames <= want)) decodeNext();
}

uint64_t OpusClip::read(float* out, uint64_t frames) {
    frames = std::min(frames, length - cursor);
    for (uint64_t done = 0; done < frames;) {
        const uint64_t at = cursor + skip;
        if (at >= blockStart + blockFrames) {
            if (next >= packets.size()) return done; // never: length ends before the packets do
            decodeNext();
            continue;
        }
        const uint64_t n = std::min(frames - done, blockStart + blockFrames - at);
        std::memcpy(out + done * channels, block + (at - blockStart) * channels, static_cast<size_t>(n) * channels * sizeof(float));
        done += n;
        cursor += n;
    }
    return frames;
}

// ---------------------------------------------------------------- The file
struct Input {
    ma_read_proc read;
    void* user;
    bool take(uint8_t* out, size_t size) {
        while (size > 0) {
            size_t got = 0;
            const ma_result result = read(user, out, size, &got);
            if (got == 0 || got > size) return false;
            out += got;
            size -= got;
            if (result != MA_SUCCESS && size > 0) return false;
        }
        return true;
    }
};

struct PageHead {
    uint8_t flags = 0;
    uint64_t granule = 0;
    uint32_t serial = 0, body = 0, count = 0; // of segments
    uint8_t segments[255];
};
constexpr uint8_t kContinued = 1, kFirst = 2, kLast = 4;

bool readHead(Input& in, PageHead& page) {
    uint8_t h[27];
    if (!in.take(h, sizeof(h)) || std::memcmp(h, "OggS", 4) != 0 || h[4] != 0) return false;
    page.flags = h[5];
    page.granule = u64(h + 6);
    page.serial = u16(h + 14) | u16(h + 16) << 16;
    page.count = h[26];
    if (!in.take(page.segments, page.count)) return false;
    page.body = 0;
    for (uint32_t i = 0; i < page.count; ++i) page.body += page.segments[i];
    return true;
}

// The packets of one stream of an Ogg file, each once
struct Reader {
    Input in;
    OpusClip& clip;
    uint32_t serial = 0;
    uint32_t packets = 0; // finished, with the two heads
    size_t open = 0;      // where the one that isn't finished starts in clip.bytes
    bool cut = false;     // it goes on in the next page
    uint64_t frames = 0;  // of the finished ones
    uint64_t begin = 0;   // granule of the first frame: not 0 in a piece of a stream
    uint64_t end = 0;     // granule of the last page
    bool counted = false, ended = false;

    bool head(const uint8_t* data, size_t size) { // OpusHead
        if (size < 19 || std::memcmp(data, "OpusHead", 8) != 0 || (data[8] & 0xF0) != 0) return false;
        clip.channels = data[9];
        clip.skip = u16(data + 10);
        if (clip.channels < 1 || clip.channels > 2 || data[18] != 0) return false; // more channels are several streams in one
        int error = OPUS_OK;
        clip.decoder = opus_decoder_create(static_cast<opus_int32>(kRate), static_cast<int>(clip.channels), &error);
        if (!clip.decoder || error != OPUS_OK) return false;
        return opus_decoder_ctl(clip.decoder, OPUS_SET_GAIN(static_cast<opus_int32>(static_cast<int16_t>(u16(data + 16))))) == OPUS_OK;
    }
    bool packet(size_t size) {
        const uint8_t* const data = clip.bytes.data() + open;
        const uint32_t number = packets++;
        if (number < 2) {
            if (number == 0 ? !head(data, size) : size < 8 || std::memcmp(data, "OpusTags", 8) != 0) return false;
            clip.bytes.resize(open); // not needed again
            return true;
        }
        const int n = size > 0 ? opus_packet_get_nb_samples(data, static_cast<opus_int32>(size), static_cast<opus_int32>(kRate)) : -1;
        if (n <= 0 || n > static_cast<int>(kMaxPacketFrames)) { // left out, but the others can still be played
            clip.bytes.resize(open);
            return true;
        }
        clip.packets.push_back({open, size, frames, static_cast<uint32_t>(n)});
        frames += static_cast<uint32_t>(n);
        open += size;
        return frames <= kMaxFrames;
    }
    bool body(const PageHead& page) {
        const uint32_t before = packets;
        size_t size = clip.bytes.size() - open, i = 0; // bytes of the packet that isn't finished
        const auto fill = [&](uint32_t n) {
            const size_t at = clip.bytes.size();
            clip.bytes.resize(at + n);
            return n == 0 || in.take(clip.bytes.data() + at, n);
        };
        if (cut != ((page.flags & kContinued) != 0)) { // a page is missing: neither half can be played
            clip.bytes.resize(open);
            size = 0;
            if (page.flags & kContinued) {
                bool more = true;
                for (; i < page.count && more; ++i) {
                    if (!fill(page.segments[i])) return false;
                    more = page.segments[i] == 255;
                }
                clip.bytes.resize(open);
            }
        }
        cut = false;
        for (; i < page.count; ++i) {
            if (!fill(page.segments[i])) return false;
            size += page.segments[i];
            cut = page.segments[i] == 255;
            if (cut) continue;
            if (!packet(size)) return false;
            size = 0;
        }
        if (packets > before && packets > 2 && page.granule != ~uint64_t{0}) {
            ended = (page.flags & kLast) != 0;
            if (!counted && page.granule > frames) begin = page.granule - frames;
            counted = true;
            end = page.granule;
        }
        ended = ended || (page.flags & kLast) != 0;
        return true;
    }
    bool pass(uint32_t size) { // a page of another stream
        uint8_t nowhere[256];
        for (; size > 0;) {
            const uint32_t n = std::min<uint32_t>(size, sizeof(nowhere));
            if (!in.take(nowhere, n)) return false;
            size -= n;
        }
        return true;
    }
    bool file() {
        PageHead page;
        if (!readHead(in, page) || (page.flags & kFirst) == 0) return false;
        serial = page.serial;
        if (!body(page) || packets != 1) return false; // a page of its own, so other files are refused after a few bytes
        while (!ended && readHead(in, page)) // what is cut off ends there
            if (page.serial != serial ? !pass(page.body) : !body(page)) {
                if (packets < 2 || frames > kMaxFrames) return false;
                break;
            }
        const uint64_t have = frames > clip.skip ? frames - clip.skip : 0, said = end > begin + clip.skip ? end - begin - clip.skip : 0;
        clip.length = counted ? std::min(have, said) : have;
        return clip.length > 0;
    }
};

// ---------------------------------------------------------------- As miniaudio wants it
OpusClip& clipOf(ma_data_source* source) { return *static_cast<OpusClip*>(source); }

ma_result onSeek(ma_data_source* source, ma_uint64 frame) {
    clipOf(source).seek(frame);
    return MA_SUCCESS;
}
ma_result onRead(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* got) {
    OpusClip& clip = clipOf(source);
    uint64_t n = 0;
    if (out) {
        n = clip.read(static_cast<float*>(out), frames);
    } else {
        const uint64_t from = clip.cursor;
        clip.seek(from + std::min<uint64_t>(frames, clip.length - from));
        n = clip.cursor - from;
    }
    if (got) *got = n;
    return n == 0 && frames > 0 ? MA_AT_END : MA_SUCCESS;
}
ma_result onFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapSize) {
    if (format) *format = ma_format_f32;
    if (channels) *channels = clipOf(source).channels;
    if (rate) *rate = kRate;
    if (map) ma_channel_map_init_standard(ma_standard_channel_map_default, map, mapSize, clipOf(source).channels);
    return MA_SUCCESS;
}
ma_result onCursor(ma_data_source* source, ma_uint64* cursor) {
    *cursor = clipOf(source).cursor;
    return MA_SUCCESS;
}
ma_result onLength(ma_data_source* source, ma_uint64* length) {
    *length = clipOf(source).length;
    return MA_SUCCESS;
}
ma_data_source_vtable g_source = {onRead, onSeek, onFormat, onCursor, onLength, nullptr, 0};

ma_result onInit(void*, ma_read_proc read, ma_seek_proc, ma_tell_proc, void* user, const ma_decoding_backend_config*, const ma_allocation_callbacks*, ma_data_source** out) {
    try { // the vectors grow with the file; nothing may be thrown into miniaudio
        auto clip = std::make_unique<OpusClip>();
        Reader reader{{read, user}, *clip};
        if (!reader.file()) return MA_INVALID_FILE; // miniaudio goes back to the start for the next decoder
        clip->bytes.shrink_to_fit();
        clip->packets.shrink_to_fit();
        ma_data_source_config config = ma_data_source_config_init();
        config.vtable = &g_source;
        if (const ma_result result = ma_data_source_init(&config, &clip->base); result != MA_SUCCESS) return result;
        *out = clip.release();
        return MA_SUCCESS;
    } catch (const std::bad_alloc&) {
        return MA_OUT_OF_MEMORY;
    }
}
void onUninit(void*, ma_data_source* source, const ma_allocation_callbacks*) {
    OpusClip* const clip = &clipOf(source);
    ma_data_source_uninit(&clip->base);
    delete clip;
}
ma_decoding_backend_vtable g_backend = {onInit, nullptr, nullptr, nullptr, onUninit};

} // namespace

const Decoders* opusDecoders() {
    static ma_decoding_backend_vtable* backends[] = {&g_backend};
    static const Decoders all{backends, 1};
    return &all;
}

} // namespace mkaudio
