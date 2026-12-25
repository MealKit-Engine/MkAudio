#pragma once

// Shared by the files of mkaudio_tests: checks, WAV files, mixers without a device and what they rendered
#include "mkaudio/Mixer.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

inline int g_failed = 0;
inline int g_checks = 0;

#define CHECK(cond)                                                                                                    \
    do {                                                                                                               \
        ++g_checks;                                                                                                    \
        if (!(cond)) {                                                                                                 \
            ++g_failed;                                                                                                \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                               \
        }                                                                                                              \
    } while (0)

// 16-bit mono sine wave WAV
inline bool writeWav(const std::string& path, double seconds, double hz, unsigned rate = 48000) {
    const unsigned frames = static_cast<unsigned>(seconds * rate);
    std::vector<short> samples(frames);
    for (unsigned i = 0; i < frames; ++i) samples[i] = static_cast<short>(std::sin(i * hz * 6.283185307179586 / rate) * 16000.0);
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    const unsigned data = frames * 2, riff = 36 + data, fmtSize = 16, byteRate = rate * 2;
    const unsigned short pcm = 1, channels = 1, align = 2, bits = 16;
    std::fwrite("RIFF", 1, 4, f);
    std::fwrite(&riff, 4, 1, f);
    std::fwrite("WAVEfmt ", 1, 8, f);
    std::fwrite(&fmtSize, 4, 1, f);
    std::fwrite(&pcm, 2, 1, f);
    std::fwrite(&channels, 2, 1, f);
    std::fwrite(&rate, 4, 1, f);
    std::fwrite(&byteRate, 4, 1, f);
    std::fwrite(&align, 2, 1, f);
    std::fwrite(&bits, 2, 1, f);
    std::fwrite("data", 1, 4, f);
    std::fwrite(&data, 4, 1, f);
    std::fwrite(samples.data(), 2, frames, f);
    std::fclose(f);
    return true;
}

// One frame (60 fps): update, then mix that much time and return the peak
inline float frame(mkaudio::Mixer& mixer) {
    mixer.update(1.0 / 60.0);
    std::vector<float> out(800 * mixer.channels());
    const uint64_t got = mixer.render(out.data(), 800);
    float peak = 0.0f;
    for (uint64_t i = 0; i < got * mixer.channels(); ++i) peak = std::fmax(peak, std::fabs(out[i]));
    return peak;
}

inline size_t culls(const mkaudio::Mixer& mixer, const char* event, const char* reason) {
    size_t n = 0;
    for (const mkaudio::CullInfo& c : mixer.culls())
        if (c.event == event && std::strcmp(c.reason, reason) == 0) ++n;
    return n;
}

inline mkaudio::EventDef event(const char* name, const std::string& file) {
    mkaudio::EventDef e;
    e.name = name;
    e.clips.push_back({name, file});
    e.spatial = false;
    return e;
}

// Mixes seconds of sound with 60 fps updates and keeps every frame (left channel)
struct Recorder {
    mkaudio::Mixer& mixer;
    std::vector<float> left;
    void run(double seconds) {
        const int frames = static_cast<int>(seconds * 60.0 + 0.5);
        std::vector<float> out(800 * 2);
        for (int i = 0; i < frames; ++i) {
            mixer.update(1.0 / 60.0);
            const uint64_t got = mixer.render(out.data(), 800);
            for (uint64_t k = 0; k < got; ++k) left.push_back(out[k * 2]);
        }
    }
    float peak(size_t from, size_t to) const {
        float p = 0.0f;
        for (size_t i = from; i < to && i < left.size(); ++i) p = std::fmax(p, std::fabs(left[i]));
        return p;
    }
    float last(double seconds) const { // peak of the last seconds
        const size_t n = static_cast<size_t>(seconds * 48000.0);
        return peak(left.size() > n ? left.size() - n : 0, left.size());
    }
};

inline mkaudio::BusInfo busInfo(const mkaudio::Mixer& mixer, const char* name) {
    std::vector<mkaudio::BusInfo> buses;
    mixer.buses(buses);
    for (const mkaudio::BusInfo& b : buses)
        if (b.name == name) return b;
    return {};
}

// Renders seconds with 60 updates a second and returns the left channel. each runs before every update. wait: real time between an update, which can open
// or move a stream, and the mixing that reads it
template <class Each>
std::vector<float> renderLeft(mkaudio::Mixer& mixer, double seconds, Each&& each, std::chrono::milliseconds wait = {}) {
    std::vector<float> left, out(800 * 2);
    for (int i = 0; i < static_cast<int>(seconds * 60.0 + 0.5); ++i) {
        each(i);
        mixer.update(1.0 / 60.0);
        if (wait.count() > 0) std::this_thread::sleep_for(wait);
        const uint64_t got = mixer.render(out.data(), 800);
        for (uint64_t f = 0; f < got; ++f) left.push_back(out[f * 2]);
    }
    return left;
}
inline std::vector<float> renderLeft(mkaudio::Mixer& mixer, double seconds) {
    return renderLeft(mixer, seconds, [](int) {});
}
// A continuous sound of streams, from its start on. Another thread reads the streams; on a busy machine it can come too late, and the mixer then plays
// silence. That is a run of zeros, which play(ms) is asked to repeat with more real time per update. The sound has to be there after `within` seconds.
// One that always has a gap or is always late fails
template <class Play>
std::vector<float> steady(double within, Play&& play) {
    std::vector<float> s;
    for (const int ms : {3, 12, 50}) {
        s = play(std::chrono::milliseconds(ms));
        size_t at = 0, zeros = 0, most = 0;
        while (at < s.size() && s[at] == 0.0f) ++at;
        const size_t start = at;
        for (; at < s.size(); ++at) {
            zeros = s[at] == 0.0f ? zeros + 1 : 0;
            most = zeros > most ? zeros : most;
        }
        if (most < 8 && start <= static_cast<size_t>(within * 48000.0)) return s;
    }
    CHECK(!"a stream without gaps");
    return s;
}
inline float peakOf(const std::vector<float>& s, double from, double to) {
    float peak = 0.0f;
    for (size_t i = static_cast<size_t>(from * 48000.0); i < s.size() && i < static_cast<size_t>(to * 48000.0); ++i) peak = std::fmax(peak, std::fabs(s[i]));
    return peak;
}
inline double hzOf(const std::vector<float>& s, double from, double to) { // rising zero crossings
    size_t first = 0, last = 0;
    int count = -1;
    for (size_t i = static_cast<size_t>(from * 48000.0) + 1; i < s.size() && i < static_cast<size_t>(to * 48000.0); ++i)
        if (s[i - 1] < 0.0f && s[i] >= 0.0f) {
            if (++count == 0) first = i;
            last = i;
        }
    return count > 0 ? count * 48000.0 / static_cast<double>(last - first) : 0.0;
}
inline bool closeTo(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }

struct Quiet { // a mixer without a device that keeps its log
    std::vector<std::string> log;
    mkaudio::Mixer mixer;
    explicit Quiet(uint64_t budget = 0) {
        mkaudio::Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.clipBudgetBytes = budget;
        desc.log = [this](mkaudio::LogLevel, const std::string& text) { log.push_back(text); };
        CHECK(mixer.init(desc));
    }
};
