#include "Convert.h"

// The two decoders, only here: the mixer's miniaudio is built without them
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"
#define DR_FLAC_IMPLEMENTATION
#define DR_FLAC_NO_STDIO
#include "dr_flac.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>

namespace mkaudio::tool {
namespace {

constexpr size_t kMostBytes = 1u << 30; // of sound: an hour and a half of 48 kHz stereo at 16 bit
constexpr size_t kHeader = 44;
constexpr uint64_t kAtOnce = 4096; // frames

std::string endingOf(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return ext;
}

void put(std::vector<uint8_t>& out, size_t at, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out[at + static_cast<size_t>(i)] = static_cast<uint8_t>(value >> (8 * i));
}

// The header in front of the sound that is there
bool finish(std::vector<uint8_t>& wav, uint32_t channels, uint32_t rate, uint32_t width) {
    const size_t data = wav.size() - kHeader;
    if (data == 0 || channels == 0 || rate == 0) return false;
    if (data & 1) wav.push_back(0); // chunks are even
    std::memcpy(wav.data(), "RIFF....WAVEfmt ", 16);
    std::memcpy(wav.data() + 36, "data", 4);
    put(wav, 4, static_cast<uint32_t>(wav.size() - 8), 4);
    put(wav, 16, 16, 4);
    put(wav, 20, 1, 2); // PCM
    put(wav, 22, channels, 2);
    put(wav, 24, rate, 4);
    put(wav, 28, rate * channels * width, 4);
    put(wav, 32, channels * width, 2);
    put(wav, 34, width * 8, 2);
    put(wav, 40, static_cast<uint32_t>(data), 4);
    return true;
}

bool fromMp3(const std::vector<uint8_t>& in, std::vector<uint8_t>& wav) {
    const auto mp3 = std::make_unique<drmp3>(); // large for the stack
    if (!drmp3_init_memory(mp3.get(), in.data(), in.size(), nullptr)) return false;
    const uint32_t channels = mp3->channels, rate = mp3->sampleRate;
    std::vector<drmp3_int16> frames(kAtOnce * channels);
    bool fits = true;
    while (fits) {
        const uint64_t got = drmp3_read_pcm_frames_s16(mp3.get(), kAtOnce, frames.data());
        if (got == 0) break;
        const size_t at = wav.size(), samples = static_cast<size_t>(got) * channels;
        fits = at + samples * 2 <= kMostBytes;
        if (!fits) break;
        wav.resize(at + samples * 2);
        for (size_t i = 0; i < samples; ++i) put(wav, at + i * 2, static_cast<uint16_t>(frames[i]), 2);
    }
    drmp3_uninit(mp3.get());
    return fits && finish(wav, channels, rate, 2);
}

bool fromFlac(const std::vector<uint8_t>& in, std::vector<uint8_t>& wav) {
    const std::unique_ptr<drflac, void (*)(drflac*)> flac(drflac_open_memory(in.data(), in.size(), nullptr), [](drflac* f) { drflac_close(f); });
    if (!flac) return false;
    const uint32_t channels = flac->channels, width = flac->bitsPerSample > 16 ? 3 : 2;
    std::vector<drflac_int32> frames(kAtOnce * channels); // samples in the upper bits
    uint64_t read = 0;
    for (;;) {
        const uint64_t got = drflac_read_pcm_frames_s32(flac.get(), kAtOnce, frames.data());
        if (got == 0) break;
        read += got;
        const size_t at = wav.size(), samples = static_cast<size_t>(got) * channels;
        if (at + samples * width > kMostBytes) return false;
        wav.resize(at + samples * width);
        for (size_t i = 0; i < samples; ++i)
            put(wav, at + i * width, static_cast<uint32_t>(frames[i]) >> (32 - width * 8), static_cast<int>(width));
    }
    if (flac->totalPCMFrameCount != 0 && read < flac->totalPCMFrameCount) return false;
    return finish(wav, channels, flac->sampleRate, width);
}

} // namespace

bool needsWav(const std::filesystem::path& file) {
    const std::string ext = endingOf(file);
    return ext == ".mp3" || ext == ".flac";
}

bool convertToWav(const std::filesystem::path& file, std::vector<uint8_t>& wav) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size == 0 || size > kMostBytes) return false;
    std::ifstream stream(file, std::ios::binary);
    const std::vector<uint8_t> in((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    wav.assign(kHeader, 0);
    const std::string ext = endingOf(file);
    const bool done = ext == ".mp3" ? fromMp3(in, wav) : ext == ".flac" && fromFlac(in, wav);
    if (!done) wav.clear();
    return done;
}

} // namespace mkaudio::tool
