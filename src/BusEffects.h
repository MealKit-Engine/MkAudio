#pragma once

// Effects of a bus that work on interleaved samples in place (Mixer.cpp FxNode): equalizer, compressor, echo.
// The audio thread runs them; allocate() is called on the main thread before the effect is turned on.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mkaudio {

// Two-pole filter (RBJ cookbook), transposed direct form II
struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z[2][2] = {};
    void clear() { z[0][0] = z[0][1] = z[1][0] = z[1][1] = 0.0f; }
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
    void peak(double hz, double db, double rate) {
        const double a = std::pow(10.0, db / 40.0), w = 6.283185307179586 * hz / rate, c = std::cos(w), alpha = std::sin(w) * 0.5; // Q 1
        set(1.0 + alpha * a, -2.0 * c, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * c, 1.0 - alpha / a);
    }
    void shelf(double hz, double db, double rate, bool high) {
        const double a = std::pow(10.0, db / 40.0), w = 6.283185307179586 * hz / rate, c = std::cos(w) * (high ? -1.0 : 1.0);
        const double k = 2.0 * std::sqrt(a) * std::sin(w) * 0.7071067811865476, sign = high ? -1.0 : 1.0;
        set(a * ((a + 1.0) - (a - 1.0) * c + k), sign * 2.0 * a * ((a - 1.0) - (a + 1.0) * c), a * ((a + 1.0) - (a - 1.0) * c - k),
            (a + 1.0) + (a - 1.0) * c + k, sign * -2.0 * ((a - 1.0) + (a + 1.0) * c), (a + 1.0) + (a - 1.0) * c - k);
    }
    void process(float* samples, uint32_t frames, uint32_t channels) {
        const uint32_t used = std::min(channels, 2u);
        for (uint32_t f = 0; f < frames; ++f)
            for (uint32_t c = 0; c < used; ++c) {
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

// Feed-forward compressor, both channels turned down together, with a 6 dB soft knee
struct Compressor {
    float level = 0.0f;     // of the detector: the highest peak, falling over 10 ms so a low tone doesn't wobble
    float reduction = 0.0f; // dB now
    void clear() { level = reduction = 0.0f; }
    // key < 0: listens to the samples themselves; else the level of the sidechain bus. Returns the lowest gain used (without makeup)
    float process(float* samples, uint32_t frames, uint32_t channels, float key, float threshold, float ratio, float attack, float release, float makeup,
                  uint32_t rate) {
        const uint32_t used = std::min(channels, 2u);
        const auto coefficient = [rate](float seconds) { return seconds > 0.0f ? 1.0f - std::exp(-1.0f / (seconds * static_cast<float>(rate))) : 1.0f; };
        const float up = coefficient(attack), down = coefficient(release), fall = 1.0f - coefficient(0.01f);
        const float slope = 1.0f - 1.0f / std::max(ratio, 1.0f), start = std::pow(10.0f, (threshold - 3.0f) / 20.0f);
        float most = 0.0f;
        for (uint32_t f = 0; f < frames; ++f) {
            float* s = samples + f * channels;
            float peak = key;
            if (key < 0.0f)
                for (uint32_t c = 0; c < used; ++c) peak = std::max(peak, std::fabs(s[c]));
            level = std::max(peak, level * fall);
            float target = 0.0f;
            if (level > start) {
                const float over = 20.0f * std::log10(level) - threshold;
                target = slope * (over < 3.0f ? (over + 3.0f) * (over + 3.0f) / 12.0f : over);
            }
            reduction += (target - reduction) * (target > reduction ? up : down);
            most = std::max(most, reduction);
            const float gain = std::pow(10.0f, (makeup - reduction) / 20.0f);
            for (uint32_t c = 0; c < used; ++c) s[c] *= gain;
        }
        return std::pow(10.0f, -most / 20.0f);
    }
};

// Repeats that lose their highs a little each time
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

} // namespace mkaudio
