#pragma once

// Effects that work on interleaved samples in place: equalizer, compressor, echo, reverb, limiter. A bus has them at a fixed place (MixerImpl.h FxNode),
// a chain wherever it wants (Effects.h).
// The audio thread runs them; allocate() is called on the main thread before the effect is turned on.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mkaudio {

// The channels of a mix, in miniaudio's order: front left and right, middle, low effects (LFE), then the surrounds. Effects made for two ears work on the
// front pair and let the rest pass
constexpr uint32_t kMaxChannels = 8, kLfe = 3, kSurrounds = 4;

// Two-pole filter (RBJ cookbook), transposed direct form II
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z[kMaxChannels][2] = {};
    void clear() {
        for (auto& c : z) c[0] = c[1] = 0.0f;
    }
    void set(double nb0, double nb1, double nb2, double na0, double na1, double na2) {
        b0 = static_cast<float>(nb0 / na0);
        b1 = static_cast<float>(nb1 / na0);
        b2 = static_cast<float>(nb2 / na0);
        a1 = static_cast<float>(na1 / na0);
        a2 = static_cast<float>(na2 / na0);
    }
    void highpass(double hz, double rate) {
        const double w = 6.283185307179586 * hz / rate, c = std::cos(w), alpha = std::sin(w) * 0.7071067811865476;
        set((1.0 + c) * 0.5, -(1.0 + c), (1.0 + c) * 0.5, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
    }
    void lowpass(double hz, double rate) {
        const double w = 6.283185307179586 * hz / rate, c = std::cos(w), alpha = std::sin(w) * 0.7071067811865476;
        set((1.0 - c) * 0.5, 1.0 - c, (1.0 - c) * 0.5, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
    }
    void peak(double hz, double db, double rate, double q = 1.0) {
        const double a = std::pow(10.0, db / 40.0), w = 6.283185307179586 * hz / rate, c = std::cos(w), alpha = std::sin(w) / (2.0 * q);
        set(1.0 + alpha * a, -2.0 * c, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * c, 1.0 - alpha / a);
    }
    void shelf(double hz, double db, double rate, bool high) {
        const double a = std::pow(10.0, db / 40.0), w = 6.283185307179586 * hz / rate, c = std::cos(w) * (high ? -1.0 : 1.0);
        const double k = 2.0 * std::sqrt(a) * std::sin(w) * 0.7071067811865476, sign = high ? -1.0 : 1.0;
        set(a * ((a + 1.0) - (a - 1.0) * c + k), sign * 2.0 * a * ((a - 1.0) - (a + 1.0) * c), a * ((a + 1.0) - (a - 1.0) * c - k),
            (a + 1.0) + (a - 1.0) * c + k, sign * -2.0 * ((a - 1.0) + (a + 1.0) * c), (a + 1.0) + (a - 1.0) * c - k);
    }
    // How loud a tone of this pitch comes out, times what it went in
    double gainAt(double hz, double rate) const {
        const double w = 6.283185307179586 * hz / rate, c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2.0 * w), s2 = std::sin(2.0 * w);
        const double nr = b0 + b1 * c1 + b2 * c2, ni = b1 * s1 + b2 * s2, dr = 1.0 + a1 * c1 + a2 * c2, di = a1 * s1 + a2 * s2;
        return std::sqrt((nr * nr + ni * ni) / std::max(dr * dr + di * di, 1e-30));
    }
    void process(float* samples, uint32_t frames, uint32_t channels) {
        for (uint32_t f = 0; f < frames; ++f)
            for (uint32_t c = 0; c < channels; ++c) {
                float& x = samples[f * channels + c];
                const float y = b0 * x + z[c][0];
                z[c][0] = b1 * x - a1 * y + z[c][1];
                z[c][1] = b2 * x - a2 * y;
                x = y;
            }
    }
};

// High-pass, low shelf, middle band, high shelf. A band at 0 costs nothing
struct Equalizer {
    static constexpr int kValues = 7; // high-pass Hz, then dB and Hz of low, mid, high
    float applied[kValues] = {};
    bool on[4] = {};
    Biquad bands[4];
    void process(float* samples, uint32_t frames, uint32_t channels, const float (&v)[kValues], uint32_t rate) {
        if (!std::equal(v, v + kValues, applied)) {
            std::copy(v, v + kValues, applied);
            const bool next[4] = {v[0] > 0.0f, v[1] != 0.0f, v[3] != 0.0f, v[5] != 0.0f};
            const auto hz = [&](float f) { return static_cast<double>(std::clamp(f, 10.0f, static_cast<float>(rate) * 0.45f)); };
            for (int i = 0; i < 4; ++i) {
                if (next[i] && !on[i]) bands[i].clear();
                on[i] = next[i];
            }
            if (on[0]) bands[0].highpass(hz(v[0]), rate);
            if (on[1]) bands[1].shelf(hz(v[2]), v[1], rate, false);
            if (on[2]) bands[2].peak(hz(v[4]), v[3], rate);
            if (on[3]) bands[3].shelf(hz(v[6]), v[5], rate, true);
        }
        for (int i = 0; i < 4; ++i)
            if (on[i]) bands[i].process(samples, frames, channels);
    }
};

// Feed-forward compressor, all channels turned down together, with a 6 dB soft knee
struct Compressor {
    float level = 0.0f;     // of the detector: the highest peak, falling over 10 ms so a low tone doesn't wobble
    float reduction = 0.0f; // dB now
    void clear() { level = reduction = 0.0f; }
    // key < 0: listens to the samples themselves; else the level of the sidechain bus. Returns the lowest gain used (without makeup)
    float process(float* samples, uint32_t frames, uint32_t channels, float key, float threshold, float ratio, float attack, float release, float makeup,
                  uint32_t rate) {
        const auto coefficient = [rate](float seconds) { return seconds > 0.0f ? 1.0f - std::exp(-1.0f / (seconds * static_cast<float>(rate))) : 1.0f; };
        const float up = coefficient(attack), down = coefficient(release), fall = 1.0f - coefficient(0.01f);
        const float slope = 1.0f - 1.0f / std::max(ratio, 1.0f), start = std::pow(10.0f, (threshold - 3.0f) / 20.0f);
        float most = 0.0f;
        for (uint32_t f = 0; f < frames; ++f) {
            float* s = samples + f * channels;
            float peak = key;
            if (key < 0.0f)
                for (uint32_t c = 0; c < channels; ++c) peak = std::max(peak, std::fabs(s[c]));
            level = std::max(peak, level * fall);
            float target = 0.0f;
            if (level > start) {
                const float over = 20.0f * std::log10(level) - threshold;
                target = slope * (over < 3.0f ? (over + 3.0f) * (over + 3.0f) / 12.0f : over);
            }
            reduction += (target - reduction) * (target > reduction ? up : down);
            most = std::max(most, reduction);
            const float gain = std::pow(10.0f, (makeup - reduction) / 20.0f);
            for (uint32_t c = 0; c < channels; ++c) s[c] *= gain;
        }
        return std::pow(10.0f, -most / 20.0f);
    }
};

// Repeats that lose their highs a little each time, on the front pair
struct Echo {
    static constexpr float kMaxSeconds = 2.0f;
    std::vector<float> buffer; // stereo
    size_t at = 0;
    float damp[2] = {};
    void allocate(uint32_t rate) { buffer.assign((static_cast<size_t>(static_cast<float>(rate) * kMaxSeconds) + 1) * 2, 0.0f); }
    void clear() {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        damp[0] = damp[1] = 0.0f;
    }
    void process(float* samples, uint32_t frames, uint32_t channels, float seconds, float feedback, float mix, uint32_t rate) {
        const uint32_t used = std::min(channels, 2u);
        const size_t size = buffer.size() / 2;
        const size_t delay = std::clamp<size_t>(static_cast<size_t>(seconds * static_cast<float>(rate)), 1, size - 1);
        for (uint32_t f = 0; f < frames; ++f) {
            const size_t from = (at + size - delay) % size;
            for (uint32_t c = 0; c < used; ++c) {
                float& s = samples[f * channels + c];
                damp[c] += (buffer[from * 2 + c] - damp[c]) * 0.6f;
                buffer[at * 2 + c] = s + damp[c] * feedback;
                s += damp[c] * mix;
            }
            at = (at + 1) % size;
        }
    }
};

// Freeverb (Jezar at Dreampoint, public domain): 8 parallel lowpass-feedback combs + 4 series allpasses per ear
struct Comb {
    std::vector<float> buf;
    size_t pos = 0;
    float store = 0.0f;
    float process(float in, float feedback, float damp) {
        const float out = buf[pos];
        store = out * (1.0f - damp) + store * damp;
        buf[pos] = in + store * feedback;
        if (++pos >= buf.size()) pos = 0;
        return out;
    }
};
struct Allpass {
    std::vector<float> buf;
    size_t pos = 0;
    float process(float in) {
        const float b = buf[pos];
        buf[pos] = in + b * 0.5f;
        if (++pos >= buf.size()) pos = 0;
        return b - in;
    }
};
struct Freeverb {
    Comb comb[2][8];
    Allpass allpass[2][4];
    bool allocated = false;
    void allocate(uint32_t rate) { // tunings are for 44.1 kHz, the right channel is 23 samples longer
        static const int combs[8] = {1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617};
        static const int allpasses[4] = {556, 441, 341, 225};
        const double scale = rate / 44100.0;
        for (int c = 0; c < 2; ++c) {
            for (int i = 0; i < 8; ++i) comb[c][i].buf.assign(static_cast<size_t>((combs[i] + 23 * c) * scale) + 1, 0.0f);
            for (int i = 0; i < 4; ++i) allpass[c][i].buf.assign(static_cast<size_t>((allpasses[i] + 23 * c) * scale) + 1, 0.0f);
        }
        allocated = true;
    }
    void process(float in, float feedback, float damping, float (&out)[2]) { // one frame of the tail
        for (int c = 0; c < 2; ++c) {
            out[c] = 0.0f;
            for (Comb& k : comb[c]) out[c] += k.process(in, feedback, damping);
            for (Allpass& a : allpass[c]) out[c] = a.process(out[c]);
        }
    }
    void clear() {
        for (int c = 0; c < 2; ++c) {
            for (Comb& k : comb[c]) {
                std::fill(k.buf.begin(), k.buf.end(), 0.0f);
                k.store = 0.0f;
            }
            for (Allpass& a : allpass[c]) std::fill(a.buf.begin(), a.buf.end(), 0.0f);
        }
    }
};

// What a reverb hears of a frame with more than two channels, and its tail on the surrounds: 3 dB under the front. Nothing goes to the middle and the LFE
inline float allButLfe(const float* s, uint32_t channels) {
    float sum = 0.0f;
    for (uint32_t c = 0; c < channels; ++c)
        if (c != kLfe) sum += s[c];
    return sum;
}
inline void addAround(float* s, uint32_t channels, float left, float right) {
    for (uint32_t c = kSurrounds; c < channels; ++c) s[c] += 0.70710678f * (c % 2 == 0 ? left : right);
}

// Peak limiter that looks ahead: each sample gets the lowest gain any sample of the next kLimiterSeconds needs, averaged over the same
// time. An average of gains that all fit a sample fits it too, so nothing passes the ceiling and the gain has no corners.
constexpr double kLimiterSeconds = 0.005, kLimiterRelease = 0.1;
struct Limiter {
    struct Need {
        uint64_t frame;
        float gain;
    };
    std::vector<float> delay;  // frames waiting
    std::vector<float> gains;  // the last gains, averaged
    std::vector<Need> needs;   // lowest gains of the window, rising (a ring)
    size_t size = 0, at = 0, head = 0, count = 0;
    uint64_t frame = 0;
    double sum = 0.0;
    float env = 1.0f, release = 0.0f;
    void allocate(uint32_t rate, uint32_t channels) { // process() takes as many
        size = std::max<size_t>(static_cast<size_t>(rate * kLimiterSeconds), 2);
        delay.resize(size * channels);
        gains.resize(size);
        needs.resize(size + 1);
        release = 1.0f - static_cast<float>(std::exp(-1.0 / (kLimiterRelease * rate)));
        clear();
    }
    void clear() {
        std::fill(delay.begin(), delay.end(), 0.0f);
        std::fill(gains.begin(), gains.end(), 1.0f);
        at = head = count = 0;
        frame = 0;
        sum = static_cast<double>(size);
        env = 1.0f;
    }
    // Limits in place and returns the lowest gain used
    float process(float* samples, uint32_t frames, uint32_t channels, float ceiling) {
        float lowest = 1.0f;
        for (uint32_t f = 0; f < frames; ++f) {
            float* s = samples + f * channels;
            float peak = 0.0f;
            for (uint32_t c = 0; c < channels; ++c) peak = std::max(peak, std::fabs(s[c]));
            const float need = peak > ceiling ? ceiling / peak : 1.0f;
            while (count && needs[(head + count - 1) % needs.size()].gain >= need) --count;
            needs[(head + count++) % needs.size()] = {frame, need};
            if (needs[head].frame + size <= frame) {
                head = (head + 1) % needs.size();
                --count;
            }
            ++frame;
            const float hold = needs[head].gain;
            env = hold < env ? hold : env + (hold - env) * release;
            sum += static_cast<double>(env) - gains[at];
            gains[at] = env;
            for (uint32_t c = 0; c < channels; ++c) delay[at * channels + c] = s[c];
            if (++at == size) {
                at = 0;
                sum = 0.0; // no rounding error piles up
                for (const float g : gains) sum += g;
            }
            const float gain = static_cast<float>(sum / static_cast<double>(size));
            lowest = std::min(lowest, gain);
            for (uint32_t c = 0; c < channels; ++c) s[c] = std::clamp(delay[at * channels + c] * gain, -ceiling, ceiling); // the clamp only catches rounding
        }
        return lowest;
    }
};

} // namespace mkaudio
