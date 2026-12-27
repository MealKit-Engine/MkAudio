// Ogg Opus clips (mkaudio/Opus.h). Only in a build with an Opus library, which needs its encoder here too
#include "TestKit.h"

#include "mkaudio/Opus.h"

#include "../src/MiniaudioConfig.h"

#include <opus.h>

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

constexpr uint32_t kRate = 48000;
constexpr double kTau = 6.283185307179586;

void little(std::string& out, uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out += static_cast<char>(static_cast<unsigned char>(value >> (8 * i)));
}
// A page with whole packets. The checksum stays 0: the reader doesn't ask for it
void page(std::string& out, const std::vector<std::string>& packets, uint64_t granule, uint32_t number, int flags) {
    std::string sizes, body;
    for (const std::string& p : packets) {
        sizes.append(p.size() / 255, '\xFF');
        sizes += static_cast<char>(static_cast<unsigned char>(p.size() % 255));
        body += p;
    }
    out += "OggS";
    out += '\0';
    out += static_cast<char>(flags);
    little(out, granule, 8);
    little(out, 1, 4);
    little(out, number, 4);
    little(out, 0, 4);
    out += static_cast<char>(static_cast<unsigned char>(sizes.size()));
    out += sizes + body;
}
std::string opusFile(const std::vector<float>& samples, uint32_t channels) {
    int status = OPUS_OK;
    OpusEncoder* const encoder = opus_encoder_create(static_cast<opus_int32>(kRate), static_cast<int>(channels), OPUS_APPLICATION_AUDIO, &status);
    CHECK(encoder && status == OPUS_OK);
    if (!encoder) return {};
    opus_int32 skip = 0;
    opus_encoder_ctl(encoder, OPUS_SET_BITRATE(96000));
    opus_encoder_ctl(encoder, OPUS_GET_LOOKAHEAD(&skip));
    std::string head = "OpusHead", tags = "OpusTags", out;
    head += '\1';
    head += static_cast<char>(channels);
    little(head, static_cast<uint64_t>(skip), 2);
    little(head, kRate, 4);
    little(head, 0, 2);
    head += '\0';
    little(tags, 0, 4);
    little(tags, 0, 4);
    page(out, {head}, 0, 0, 2);
    page(out, {tags}, 0, 1, 0);
    const size_t frames = samples.size() / channels, total = static_cast<size_t>(skip) + frames;
    std::vector<std::string> packets;
    uint32_t number = 2;
    for (size_t at = 0; at < total; at += 960) {
        std::vector<float> block(960 * channels);
        for (size_t i = 0; i < block.size() && at * channels + i < samples.size(); ++i) block[i] = samples[at * channels + i];
        unsigned char coded[1500];
        const opus_int32 bytes = opus_encode_float(encoder, block.data(), 960, coded, static_cast<opus_int32>(sizeof(coded)));
        CHECK(bytes > 0);
        packets.emplace_back(reinterpret_cast<const char*>(coded), static_cast<size_t>(std::max(bytes, 0)));
        const bool last = at + 960 >= total;
        if (packets.size() < 10 && !last) continue;
        page(out, packets, std::min(at + 960, total), number++, last ? 4 : 0);
        packets.clear();
    }
    opus_encoder_destroy(encoder);
    return out;
}
std::vector<float> sine(size_t frames, uint32_t channels, double hz) {
    std::vector<float> s(frames * channels);
    for (size_t i = 0; i < frames; ++i)
        for (uint32_t c = 0; c < channels; ++c) s[i * channels + c] = static_cast<float>(0.4 * std::sin(kTau * hz * static_cast<double>(i) / kRate));
    return s;
}

struct Decoder {
    ma_decoder d;
    bool good = false;
    explicit Decoder(const std::string& file, bool opus = true) {
        ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
        if (opus) {
            config.ppCustomBackendVTables = static_cast<ma_decoding_backend_vtable**>(opusDecoders()->backends);
            config.customBackendCount = opusDecoders()->count;
        }
        good = ma_decoder_init_memory(file.data(), file.size(), &config, &d) == MA_SUCCESS;
    }
    ~Decoder() {
        if (good) ma_decoder_uninit(&d);
    }
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;
    uint64_t length() {
        ma_uint64 n = 0;
        ma_decoder_get_length_in_pcm_frames(&d, &n);
        return n;
    }
    std::vector<float> read(uint64_t frames, uint64_t step = 1000) {
        std::vector<float> out;
        for (ma_uint64 got = 1; frames > 0 && got > 0; frames -= got) {
            std::vector<float> some(step * d.outputChannels);
            got = 0;
            ma_decoder_read_pcm_frames(&d, some.data(), std::min(frames, step), &got);
            out.insert(out.end(), some.begin(), some.begin() + static_cast<std::ptrdiff_t>(got * d.outputChannels));
        }
        return out;
    }
};

void testClip(uint32_t channels) {
    const size_t frames = 48000 + 4800 + 123; // ends inside a packet
    const std::string file = opusFile(sine(frames, channels, 440.0), channels);
    Decoder d(file);
    CHECK(d.good);
    if (!d.good) return;
    CHECK(d.d.outputChannels == channels && d.d.outputSampleRate == kRate && d.length() == frames);
    const std::vector<float> all = d.read(~uint64_t{0});
    CHECK(all.size() == frames * channels);
    double sum = 0.0;
    for (size_t i = 9600; i < 38400; ++i) sum += static_cast<double>(all[i * channels]) * static_cast<double>(all[i * channels]);
    CHECK(closeTo(20.0 * std::log10(std::sqrt(sum / 28800.0) * std::sqrt(2.0) / 0.4), 0.0, 0.5));
    for (const uint64_t at : {uint64_t{0}, uint64_t{1}, uint64_t{959}, uint64_t{20000}, uint64_t{30001}, static_cast<uint64_t>(frames - 500), uint64_t{5}}) {
        CHECK(ma_decoder_seek_to_pcm_frame(&d.d, at) == MA_SUCCESS);
        const std::vector<float> piece = d.read(400, 77);
        float off = 0.0f, late = 0.0f;
        for (size_t i = 0; i < piece.size(); ++i) {
            off = std::fmax(off, std::fabs(piece[i] - all[at * channels + i]));
            late = std::fmax(late, std::fabs(piece[i] - all[std::min<uint64_t>(at * channels + i + channels * 4, all.size() - 1)]));
        }
        CHECK(piece.size() == 400 * channels && off < 0.02f && off < late); // at that place, not a few samples beside it
    }
}

void testMixed() { // in a mixer: a loop without a gap, also at another rate
    const std::string file = opusFile(sine(48000, 1, 300.0), 1);
    FILE* f = std::fopen("loop.opus", "wb");
    CHECK(f);
    if (!f) return;
    std::fwrite(file.data(), 1, file.size(), f);
    std::fclose(f);
    for (const uint32_t rate : {48000u, 44100u}) {
        Mixer mixer;
        Desc desc;
        desc.noDevice = true;
        desc.sampleRate = rate;
        desc.seed = 1;
        desc.decoders = opusDecoders();
        CHECK(mixer.init(desc));
        EventDef e = event("loop", "loop.opus");
        e.loop = true;
        mixer.setEvents({e});
        mixer.play2D("loop");
        const std::vector<float> s = renderLeft(mixer, 2.5);
        float step = 0.0f;
        for (size_t i = 4801; i < s.size(); ++i) step = std::fmax(step, std::fabs(s[i] - s[i - 1]));
        CHECK(peakOf(s, 0.2, 2.4) > 0.3f && peakOf(s, 0.99, 1.01) > 0.3f);
        if (rate == 48000) CHECK(step < 0.4f * static_cast<float>(kTau * 300.0 / rate) + 0.02f); // the resampler of 44100 has a small one of its own where it goes back
    }
    Quiet none; // without the decoder it is a file that can't be read, and nothing worse
    none.mixer.setEvents({event("loop", "loop.opus")});
    none.mixer.play2D("loop");
    CHECK(frame(none.mixer) == 0.0f);
}

void testBroken() {
    const std::string file = opusFile(sine(24000, 2, 440.0), 2);
    for (size_t size = 0; size < file.size(); size += 7) {
        Decoder d(file.substr(0, size));
        if (d.good) CHECK(d.read(~uint64_t{0}).size() == d.length() * 2);
    }
    uint32_t place = 3;
    for (int i = 0; i < 3000; ++i) {
        place = (place * 1103515245u + 12345u) & 0x7FFFFFFFu;
        std::string bad = file;
        const size_t at = i % 3 == 0 ? place % 200 : place % bad.size(); // the heads more often
        bad[at] = static_cast<char>(place >> 16);
        Decoder d(bad);
        if (!d.good) continue;
        (void)d.read(100000);
        ma_decoder_seek_to_pcm_frame(&d.d, place % 30000);
        (void)d.read(1000);
    }
    std::string more = file; // five channels are several streams in one: refused
    more[file.find("OpusHead") + 9] = 5;
    CHECK(!Decoder(more).good);
}

void testOthers() { // files that aren't Opus are read as without it
    CHECK(writeWav("plain.wav", 0.2, 440.0));
    for (const std::string& path : {std::string("plain.wav"), std::string(MKAUDIO_TESTS_DIR "/tone.ogg")}) {
        std::string file;
        FILE* f = std::fopen(path.c_str(), "rb");
        CHECK(f);
        if (!f) continue;
        char some[4096];
        for (size_t n; (n = std::fread(some, 1, sizeof(some), f)) > 0;) file.append(some, n);
        std::fclose(f);
        Decoder with(file), without(file, false);
        CHECK(with.good && without.good && with.length() == without.length());
        if (with.good && without.good) CHECK(with.read(~uint64_t{0}) == without.read(~uint64_t{0}));
    }
}

} // namespace

// Called by main() of MixerTests.cpp in a build with Opus
void opusTests() {
    testClip(1);
    testClip(2);
    testMixed();
    testBroken();
    testOthers();
}
