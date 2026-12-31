#include "Effects.h"

#include "BusEffects.h"
#include "EffectDefs.h"

#include <algorithm>
#include <cmath>

namespace mkaudio {
namespace {

constexpr float kValueSeconds = 0.02f, kOnSeconds = 0.01f;
constexpr uint32_t kMovingFrames = 32; // values that move are worked out this often
std::atomic<uint32_t> g_built{0};
constexpr double kTurn = 6.283185307179586;

float gainOf(float db) { return std::pow(10.0f, db / 20.0f); }

// The last frames that came in
struct DelayLine {
    std::vector<float> buffer; // stereo, a power of two of frames
    size_t mask = 0, at = 0;   // the next one to write
    explicit DelayLine(double seconds, uint32_t rate) {
        size_t size = 1;
        while (static_cast<double>(size) < seconds * rate + 4.0) size *= 2;
        buffer.assign(size * 2, 0.0f);
        mask = size - 1;
    }
    void clear() {
        std::fill(buffer.begin(), buffer.end(), 0.0f);
        at = 0;
    }
    void write(float left, float right) {
        buffer[at * 2] = left;
        buffer[at * 2 + 1] = right;
        at = (at + 1) & mask;
    }
    float read(double frames, uint32_t channel) const { // ago: 0 is the last one written
        const auto whole = static_cast<size_t>(frames);
        const float t = static_cast<float>(frames - static_cast<double>(whole));
        const float a = buffer[((at + mask - whole) & mask) * 2 + channel], b = buffer[((at + mask - whole - 1) & mask) * 2 + channel];
        return a + (b - a) * t;
    }
};

// tanh, scaled so that full scale stays full scale
struct Drive {
    float db = -1.0f, k = 0.0f, scale = 1.0f;
    void set(float to) {
        if (to == db) return;
        db = to;
        k = gainOf(db) - 1.0f;
        scale = k < 0.001f ? 1.0f : 1.0f / std::tanh(k);
    }
    float operator()(float x) const { return k < 0.001f ? x : std::tanh(k * x) * scale; }
};

// Two-pole low-pass of all channels. 20000 Hz and more: off
struct Tone {
    float hz = -1.0f;
    Biquad filter;
    void set(float to, uint32_t rate) {
        if (to == hz) return;
        hz = to;
        if (on()) filter.lowpass(std::min(static_cast<double>(hz), rate * 0.45), rate);
    }
    bool on() const { return hz < 20000.0f; }
};

struct EqEffect : Effect {
    uint32_t rate;
    Equalizer eq;
    explicit EqEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        float values[Equalizer::kValues];
        std::copy(v, v + Equalizer::kValues, values);
        eq.process(s, frames, channels, values, rate);
    }
    void clear() override { eq = {}; }
};

struct CompressorEffect : Effect {
    uint32_t rate;
    const std::atomic<float>* key; // null: its own sound
    Compressor compressor;
    float lowest = 1.0f;
    CompressorEffect(uint32_t r, const std::atomic<float>* k) : rate(r), key(k) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        lowest = compressor.process(s, frames, channels, key ? key->load(std::memory_order_relaxed) : -1.0f, v[0], v[1], v[2], v[3], v[4], rate);
    }
    void clear() override {
        compressor.clear();
        lowest = 1.0f;
    }
    float gain() const override { return lowest; }
};

struct EchoEffect : Effect {
    uint32_t rate;
    Echo echo;
    explicit EchoEffect(uint32_t r) : rate(r) { echo.allocate(r); }
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override { echo.process(s, frames, channels, v[0], v[1], v[2], rate); }
    void clear() override { echo.clear(); }
};

struct ReverbEffect : Effect {
    Freeverb verb;
    explicit ReverbEffect(uint32_t rate) { verb.allocate(rate); }
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const float feedback = v[0] * 0.28f + 0.7f, damp = v[1] * 0.4f, width = v[2]; // as on a bus
        const float wet1 = v[3] * 3.0f * (width * 0.5f + 0.5f), wet2 = v[3] * 3.0f * ((1.0f - width) * 0.5f), dry = v[4];
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            float tail[2];
            verb.process((channels == 2 ? s[0] + s[1] : allButLfe(s, channels)) * 0.015f, feedback, damp, tail);
            s[0] = s[0] * dry + tail[0] * wet1 + tail[1] * wet2;
            s[1] = s[1] * dry + tail[1] * wet1 + tail[0] * wet2;
            for (uint32_t c = 2; c < channels; ++c) s[c] *= dry;
            addAround(s, channels, tail[0] * wet1 + tail[1] * wet2, tail[1] * wet1 + tail[0] * wet2);
        }
    }
    void clear() override { verb.clear(); }
};

struct LimiterEffect : Effect {
    Limiter limiter;
    float lowest = 1.0f;
    LimiterEffect(uint32_t rate, uint32_t channels) { limiter.allocate(rate, channels); }
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const float now = limiter.process(s, frames, channels, gainOf(v[0]));
        lowest = std::min(now, lowest + (1.0f - lowest) * 0.05f); // comes back slowly, to be readable
    }
    void clear() override {
        limiter.clear();
        lowest = 1.0f;
    }
    float gain() const override { return lowest; }
};

struct DistortionEffect : Effect {
    uint32_t rate;
    Drive drive;
    Tone tone;
    explicit DistortionEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        drive.set(v[0]);
        tone.set(v[1], rate);
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            float y[kMaxChannels];
            for (uint32_t c = 0; c < channels; ++c) y[c] = drive(s[c]);
            if (tone.on()) tone.filter.process(y, 1, channels);
            for (uint32_t c = 0; c < channels; ++c) s[c] += v[2] * (y[c] - s[c]);
        }
    }
    void clear() override { tone.filter.clear(); }
};

// Chorus and flanger: a copy whose delay swings, the right side a quarter of a turn on
struct SwingEffect : Effect {
    uint32_t rate;
    bool flanger;
    DelayLine line;
    double phase = 0.0;
    SwingEffect(uint32_t r, bool f) : rate(r), flanger(f), line(0.05, r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const double base = (flanger ? 0.0005 : 0.015) * rate, depth = static_cast<double>(v[1]) * 0.001 * rate, step = kTurn * static_cast<double>(v[0]) / rate;
        const float feedback = flanger ? v[2] : 0.0f, mix = flanger ? v[3] : v[2];
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            // Of the frames before this one, which isn't in the line yet
            const float left = line.read(base + depth * (0.5 + 0.5 * std::sin(phase)) - 1.0, 0);
            const float right = line.read(base + depth * (0.5 + 0.5 * std::cos(phase)) - 1.0, 1);
            line.write(s[0] + feedback * left, s[1] + feedback * right);
            s[0] += mix * (left - s[0]);
            s[1] += mix * (right - s[1]);
            phase += step;
            if (phase >= kTurn) phase -= kTurn;
        }
    }
    void clear() override {
        line.clear();
        phase = 0.0;
    }
};

// Two taps run through a window of 50 ms, faster or slower than the sound came in, and take turns
struct PitchEffect : Effect {
    double window;
    DelayLine line;
    double at = 0.0; // 0..1
    explicit PitchEffect(uint32_t rate) : window(0.05 * rate), line(0.05, rate) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const double step = (1.0 - std::pow(2.0, static_cast<double>(v[0]) / 12.0)) / window, back = 0.25 / window;
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            line.write(s[0], s[1]);
            const double other = at < 0.5 ? at + 0.5 : at - 0.5, wave = std::sin(kTurn * 0.5 * at);
            const float a = static_cast<float>(wave * wave), b = 1.0f - a;
            for (uint32_t c = 0; c < 2; ++c) s[c] += v[1] * (a * line.read(at * window, c) + b * line.read(other * window, c) - s[c]);
            if (step == 0.0) { // back at no change: within 50 ms to where one tap plays alone, or the two would comb for good
                const double rest = at < 0.25 ? 0.0 : at < 0.75 ? 0.5 : 1.0;
                at = std::fabs(rest - at) <= back ? rest : at + std::copysign(back, rest - at);
            } else {
                at += step;
            }
            at -= std::floor(at);
        }
    }
    void clear() override {
        line.clear();
        at = 0.0;
    }
};

struct TremoloEffect : Effect {
    uint32_t rate;
    double phase = 0.0;
    explicit TremoloEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const double step = kTurn * static_cast<double>(v[0]) / rate;
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            const float gain = 1.0f - v[1] * (0.5f - 0.5f * static_cast<float>(std::cos(phase)));
            for (uint32_t c = 0; c < channels; ++c) s[c] *= gain;
            phase += step;
            if (phase >= kTurn) phase -= kTurn;
        }
    }
    void clear() override { phase = 0.0; }
};

// A speaker is mono. With more than two channels each is one of its own, or a sound would leave its place
struct RadioEffect : Effect {
    uint32_t rate;
    float low = -1.0f, high = -1.0f;
    Biquad bands[4]; // two high-passes, two low-passes
    Drive drive;
    float level[kMaxChannels] = {}, up, down; // of the voice in it: the noise comes and goes with it
    uint32_t noise = 0x9E3779B9u;
    explicit RadioEffect(uint32_t r) : rate(r), up(1.0f - std::exp(-1.0f / (0.01f * static_cast<float>(r)))), down(1.0f - std::exp(-1.0f / (0.2f * static_cast<float>(r)))) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        if (v[0] != low || v[1] != high) {
            low = v[0];
            high = v[1];
            for (int i = 0; i < 2; ++i) bands[i].highpass(std::min(static_cast<double>(low), rate * 0.45), rate);
            for (int i = 2; i < 4; ++i) bands[i].lowpass(std::min(static_cast<double>(high), rate * 0.45), rate);
        }
        drive.set(v[2]);
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            const uint32_t used = channels == 2 ? 1 : channels;
            float y[kMaxChannels] = {(s[0] + s[1]) * 0.5f};
            if (used > 1) std::copy(s, s + used, y);
            for (Biquad& b : bands) b.process(y, 1, used);
            noise ^= noise << 13;
            noise ^= noise >> 17;
            noise ^= noise << 5;
            for (uint32_t c = 0; c < used; ++c) {
                const float loud = std::fabs(y[c]);
                level[c] += (loud - level[c]) * (loud > level[c] ? up : down);
                y[c] = drive(y[c]) + v[3] * level[c] * (static_cast<float>(noise >> 8) / 8388608.0f - 1.0f);
            }
            for (uint32_t c = 0; c < channels; ++c) s[c] += v[4] * (y[used == 1 ? 0 : c] - s[c]);
        }
    }
    void clear() override {
        for (Biquad& b : bands) b.clear();
        std::fill(std::begin(level), std::end(level), 0.0f);
        noise = 0x9E3779B9u;
    }
};

struct ConvolutionEffect : Effect {
    Convolver convolver;
    explicit ConvolutionEffect(std::shared_ptr<const Impulse> impulse) : convolver(std::move(impulse)) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const float wet = v[0] * gainOf(v[2]), dry = v[1];
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            float left = 0.0f, right = 0.0f;
            convolver.step(s[0], s[1], left, right);
            s[0] = s[0] * dry + left * wet;
            s[1] = s[1] * dry + right * wet;
        }
    }
    void clear() override { convolver.clear(); }
};

struct StereoEffect : Effect {
    double delay;
    float pole;
    DelayLine line;
    float low[2] = {};
    const std::atomic<bool>* headphones; // ChainNeeds
    float crossing = 1.0f, step;         // 0 while they are on, in 20 ms
    StereoEffect(uint32_t rate, const std::atomic<bool>* ears)
        : delay(0.0003 * rate), pole(1.0f - std::exp(-6.2831853f * 700.0f / static_cast<float>(rate))), line(0.0004, rate), headphones(ears), step(50.0f / static_cast<float>(rate)) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const float to = headphones && headphones->load(std::memory_order_relaxed) ? 0.0f : 1.0f;
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            crossing += std::clamp(to - crossing, -step, step);
            const float cross = v[1] * crossing;
            if (v[0] != 1.0f) {
                const float middle = (s[0] + s[1]) * 0.5f, side = (s[0] - s[1]) * 0.5f * v[0];
                s[0] = middle + side;
                s[1] = middle - side;
            }
            line.write(s[0], s[1]);
            for (uint32_t c = 0; c < 2; ++c) low[c] += (line.read(delay, 1 - c) - low[c]) * pole; // what comes around the head
            for (uint32_t c = 0; c < 2; ++c) s[c] = (s[c] + cross * low[c]) / (1.0f + cross);
        }
    }
    void clear() override {
        line.clear();
        low[0] = low[1] = 0.0f;
    }
};

// The band of a filter effect (its values: type, cutoff, q, gain)
void setFilter(Biquad& filter, const float* v, uint32_t rate) {
    const long type = std::lround(v[0]);
    const double w = kTurn * std::min(static_cast<double>(v[1]), rate * 0.45) / rate, c = std::cos(w);
    const double alpha = std::sin(w) / (2.0 * std::max(static_cast<double>(v[2]), 0.1)), a = std::pow(10.0, static_cast<double>(v[3]) / 40.0);
    switch (type) {
    case 1: filter.set((1.0 + c) * 0.5, -(1.0 + c), (1.0 + c) * 0.5, 1.0 + alpha, -2.0 * c, 1.0 - alpha); break;
    case 2: filter.set(alpha, 0.0, -alpha, 1.0 + alpha, -2.0 * c, 1.0 - alpha); break;
    case 3: filter.set(1.0, -2.0 * c, 1.0, 1.0 + alpha, -2.0 * c, 1.0 - alpha); break;
    case 4: filter.set(1.0 + alpha * a, -2.0 * c, 1.0 - alpha * a, 1.0 + alpha / a, -2.0 * c, 1.0 - alpha / a); break;
    default: filter.set((1.0 - c) * 0.5, 1.0 - c, (1.0 - c) * 0.5, 1.0 + alpha, -2.0 * c, 1.0 - alpha); break;
    }
}

double pitchIn(float hz, uint32_t rate) { return std::clamp(static_cast<double>(hz), 10.0, rate * 0.45); }

struct ParametricEffect : Effect {
    static constexpr int kBands = 4;
    uint32_t rate;
    float set[kBands * 3] = {};
    bool on[kBands] = {};
    Biquad bands[kBands];
    explicit ParametricEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        if (!std::equal(v, v + kBands * 3, set)) {
            std::copy(v, v + kBands * 3, set);
            for (int i = 0; i < kBands; ++i) {
                const bool next = v[i * 3 + 1] != 0.0f; // a band at 0 costs nothing
                if (next && !on[i]) bands[i].clear();
                on[i] = next;
                if (next) bands[i].peak(pitchIn(v[i * 3], rate), v[i * 3 + 1], rate, std::max(v[i * 3 + 2], 0.1f));
            }
        }
        for (int i = 0; i < kBands; ++i)
            if (on[i]) bands[i].process(s, frames, channels);
    }
    void clear() override {
        for (Biquad& b : bands) b.clear();
    }
};

// Lows, mids and highs apart by fourth-order crossovers (two filters in a row), each with a compressor of its own. The lows also go through the
// high crossover as an all-pass, so that the three add up again to the sound as it was
struct MultibandEffect : Effect {
    uint32_t rate;
    float split[2] = {-1.0f, -1.0f};
    Biquad lowPass[2], highPass[2], midPass[2], topPass[2], lowAll[2];
    Compressor comps[3];
    float lowest = 1.0f;
    std::vector<float> low, mid, high;
    MultibandEffect(uint32_t r, uint32_t channels) : rate(r), low(256 * channels), mid(256 * channels), high(256 * channels) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        if (v[0] != split[0] || v[1] != split[1]) {
            split[0] = v[0];
            split[1] = v[1];
            const double a = pitchIn(v[0], rate), b = pitchIn(std::max(v[1], v[0]), rate);
            for (int i = 0; i < 2; ++i) {
                lowPass[i].lowpass(a, rate);
                highPass[i].highpass(a, rate);
                midPass[i].lowpass(b, rate);
                topPass[i].highpass(b, rate);
            }
            // The all-pass the two sides of a crossover add up to
            const double w = kTurn * b / rate, c = std::cos(w), alpha = std::sin(w) * 0.7071067811865476;
            lowAll[0].set(1.0 - alpha, -2.0 * c, 1.0 + alpha, 1.0 + alpha, -2.0 * c, 1.0 - alpha);
        }
        float least = 1.0f;
        for (uint32_t done = 0; done < frames; done += 256) {
            const uint32_t n = std::min(frames - done, 256u);
            float* at = s + static_cast<size_t>(done) * channels;
            const size_t samples = static_cast<size_t>(n) * channels;
            std::copy(at, at + samples, low.begin());
            std::copy(at, at + samples, high.begin());
            for (Biquad& f : lowPass) f.process(low.data(), n, channels);
            lowAll[0].process(low.data(), n, channels);
            for (Biquad& f : highPass) f.process(high.data(), n, channels);
            std::copy(high.begin(), high.begin() + static_cast<std::ptrdiff_t>(samples), mid.begin());
            for (Biquad& f : midPass) f.process(mid.data(), n, channels);
            for (Biquad& f : topPass) f.process(high.data(), n, channels);
            float* const bands[] = {low.data(), mid.data(), high.data()};
            for (int i = 0; i < 3; ++i) least = std::min(least, comps[i].process(bands[i], n, channels, -1.0f, v[2 + i], v[5], v[6], v[7], v[8 + i], rate));
            for (size_t i = 0; i < samples; ++i) at[i] = low[i] + mid[i] + high[i];
        }
        lowest = least;
    }
    void clear() override {
        for (int i = 0; i < 2; ++i) {
            lowPass[i].clear();
            highPass[i].clear();
            midPass[i].clear();
            topPass[i].clear();
            lowAll[i].clear();
        }
        for (Compressor& c : comps) c.clear();
        lowest = 1.0f;
    }
    float gain() const override { return lowest; }
};

struct FilterEffect : Effect {
    uint32_t rate;
    float set[4] = {-1.0f, -1.0f, -1.0f, -1.0f};
    Biquad filter;
    explicit FilterEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        if (!std::equal(v, v + 4, set)) {
            std::copy(v, v + 4, set);
            setFilter(filter, v, rate);
        }
        filter.process(s, frames, channels);
    }
    void clear() override { filter.clear(); }
};

struct GateEffect : Effect {
    uint32_t rate;
    float level = 0.0f, open = 0.0f, held = 0.0f; // detector, 0..1 of the way open, seconds left
    float lowest = 1.0f;
    explicit GateEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const float threshold = gainOf(v[0]), closed = gainOf(v[1]), step = 1.0f / static_cast<float>(rate);
        const float up = v[2] > 0.0f ? step / v[2] : 1.0f, down = v[4] > 0.0f ? step / v[4] : 1.0f;
        const float fall = std::exp(-step / 0.01f); // of the detector, so that a low tone doesn't close it between its peaks
        float least = 1.0f;
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            float peak = 0.0f;
            for (uint32_t c = 0; c < channels; ++c) peak = std::max(peak, std::fabs(s[c]));
            level = std::max(peak, level * fall);
            const bool over = level >= threshold;
            held = over ? v[3] : std::max(held - step, 0.0f);
            open = over || held > 0.0f ? std::min(open + up, 1.0f) : std::max(open - down, 0.0f);
            const float gain = closed + (1.0f - closed) * open;
            least = std::min(least, gain);
            for (uint32_t c = 0; c < channels; ++c) s[c] *= gain;
        }
        lowest = least;
    }
    void clear() override {
        level = open = held = 0.0f;
        lowest = 1.0f;
    }
    float gain() const override { return lowest; }
};

// Six all-pass filters in a row whose frequency swings, mixed with the sound: notches that move. The right side a quarter of a turn on
struct PhaserEffect : Effect {
    static constexpr int kStages = 6;
    uint32_t rate;
    double phase = 0.0;
    float coefficient[2] = {}, x[2][kStages] = {}, y[2][kStages] = {}, last[2] = {};
    uint32_t until = 0; // frames until the sweep is worked out again
    explicit PhaserEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const double step = kTurn * static_cast<double>(v[0]) / rate;
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            if (until == 0) {
                until = 16;
                for (int c = 0; c < 2; ++c) {
                    const double wave = 0.5 + 0.5 * (c ? std::cos(phase) : std::sin(phase));
                    const double hz = 200.0 * std::pow(20.0, wave * static_cast<double>(v[1])); // 200 Hz to 4 kHz
                    const double t = std::tan(kTurn * 0.5 * hz / rate);
                    coefficient[c] = static_cast<float>((t - 1.0) / (t + 1.0));
                }
            }
            --until;
            for (uint32_t c = 0; c < 2; ++c) {
                float at = s[c] + v[2] * last[c];
                for (int i = 0; i < kStages; ++i) {
                    const float out = coefficient[c] * at + x[c][i] - coefficient[c] * y[c][i];
                    x[c][i] = at;
                    y[c][i] = out;
                    at = out;
                }
                last[c] = at;
                s[c] += v[3] * (at - s[c]);
            }
            phase += step;
            if (phase >= kTurn) phase -= kTurn;
        }
    }
    void clear() override {
        phase = 0.0;
        until = 0;
        for (int c = 0; c < 2; ++c) {
            last[c] = 0.0f;
            for (int i = 0; i < kStages; ++i) x[c][i] = y[c][i] = 0.0f;
        }
    }
};

struct CrusherEffect : Effect {
    uint32_t rate;
    double due = 1.0; // of the next sample that is taken
    float held[kMaxChannels] = {};
    explicit CrusherEffect(uint32_t r) : rate(r) {}
    void process(float* s, uint32_t frames, uint32_t channels, const float* v) override {
        const float steps = std::pow(2.0f, std::round(v[0]) - 1.0f);
        const double step = std::min(static_cast<double>(v[1]) / rate, 1.0);
        for (uint32_t f = 0; f < frames; ++f, s += channels) {
            due += step;
            const bool take = due >= 1.0;
            if (take) due -= std::floor(due);
            for (uint32_t c = 0; c < channels; ++c) {
                if (take) held[c] = std::round(s[c] * steps) / steps;
                s[c] += v[2] * (held[c] - s[c]);
            }
        }
    }
    void clear() override {
        due = 1.0;
        std::fill(held, held + kMaxChannels, 0.0f);
    }
};

std::unique_ptr<Effect> make(const EffectDef& d, const ChainNeeds& needs) {
    switch (d.kind) {
    case EffectKind::Eq: return std::make_unique<EqEffect>(needs.rate);
    case EffectKind::Compressor: return std::make_unique<CompressorEffect>(needs.rate, d.sidechain.empty() || !needs.level ? nullptr : needs.level(d.sidechain));
    case EffectKind::Echo: return std::make_unique<EchoEffect>(needs.rate);
    case EffectKind::Reverb: return std::make_unique<ReverbEffect>(needs.rate);
    case EffectKind::Limiter: return std::make_unique<LimiterEffect>(needs.rate, needs.channels);
    case EffectKind::Distortion: return std::make_unique<DistortionEffect>(needs.rate);
    case EffectKind::Chorus: return std::make_unique<SwingEffect>(needs.rate, false);
    case EffectKind::Flanger: return std::make_unique<SwingEffect>(needs.rate, true);
    case EffectKind::Pitch: return std::make_unique<PitchEffect>(needs.rate);
    case EffectKind::Tremolo: return std::make_unique<TremoloEffect>(needs.rate);
    case EffectKind::Radio: return std::make_unique<RadioEffect>(needs.rate);
    case EffectKind::Convolution: {
        std::shared_ptr<const Impulse> impulse = needs.impulse ? needs.impulse(d.ir) : nullptr;
        return impulse ? std::make_unique<ConvolutionEffect>(std::move(impulse)) : nullptr;
    }
    case EffectKind::Stereo: return std::make_unique<StereoEffect>(needs.rate, needs.headphones);
    case EffectKind::Filter: return std::make_unique<FilterEffect>(needs.rate);
    case EffectKind::Gate: return std::make_unique<GateEffect>(needs.rate);
    case EffectKind::Phaser: return std::make_unique<PhaserEffect>(needs.rate);
    case EffectKind::Crusher: return std::make_unique<CrusherEffect>(needs.rate);
    case EffectKind::Parametric: return std::make_unique<ParametricEffect>(needs.rate);
    case EffectKind::Multiband: return std::make_unique<MultibandEffect>(needs.rate, needs.channels);
    }
    return nullptr;
}

// Moves the values of an effect on by some frames. false: they are where they should be
bool moveValues(Chain::Slot& slot, uint32_t count, uint32_t frames, uint32_t rate, bool atOnce) {
    bool moving = false;
    const float k = 1.0f - std::exp(-static_cast<float>(frames) / (kValueSeconds * static_cast<float>(rate)));
    for (uint32_t i = 0; i < count; ++i) {
        const float want = slot.want[i].load(std::memory_order_relaxed);
        float& now = slot.now[i];
        if (now == want) continue;
        now = atOnce ? want : now + (want - now) * k;
        if (std::fabs(want - now) <= 1e-4f * std::max(std::fabs(want), 0.01f)) now = want;
        moving = true;
    }
    return moving;
}

bool settled(const Chain::Slot& slot, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i)
        if (slot.now[i] != slot.want[i].load(std::memory_order_relaxed)) return false;
    return true;
}

} // namespace

uint32_t chainsBuilt() { return g_built.load(std::memory_order_relaxed); }

void Chain::process(float* samples, uint32_t frames) {
    const auto most = static_cast<uint32_t>(dry.size() / channels);
    for (uint32_t f = 0; f < frames; f += most) part(samples + static_cast<size_t>(f) * channels, std::min(most, frames - f));
}

void Chain::part(float* samples, uint32_t frames) {
    for (const std::unique_ptr<Slot>& each : slots) {
        Slot& slot = *each;
        const bool on = slot.on.load(std::memory_order_relaxed);
        const auto count = static_cast<uint32_t>(effectKeys(slot.kind).size());
        if (fresh) {
            slot.wet = on ? 1.0f : 0.0f;
            moveValues(slot, count, frames, rate, true);
        }
        if (!on && slot.wet == 0.0f) { // bypassed
            slot.gain.store(1.0f, std::memory_order_relaxed);
            continue;
        }
        if (slot.wet == 0.0f) {
            if (slot.used) slot.effect->clear();
            moveValues(slot, count, frames, rate, true);
        }
        slot.used = true;
        const bool blend = !on || slot.wet < 1.0f;
        if (blend) std::copy(samples, samples + frames * channels, dry.begin());
        if (settled(slot, count)) {
            slot.effect->process(samples, frames, channels, slot.now);
        } else {
            for (uint32_t f = 0; f < frames; f += kMovingFrames) {
                const uint32_t n = std::min(kMovingFrames, frames - f);
                moveValues(slot, count, n, rate, false);
                slot.effect->process(samples + f * channels, n, channels, slot.now);
            }
        }
        slot.gain.store(slot.effect->gain(), std::memory_order_relaxed);
        if (!blend) continue;
        const float step = (on ? 1.0f : -1.0f) / (kOnSeconds * static_cast<float>(rate));
        for (uint32_t f = 0; f < frames; ++f) {
            slot.wet = std::clamp(slot.wet + step, 0.0f, 1.0f);
            for (uint32_t s = f * channels; s < (f + 1) * channels; ++s) samples[s] = dry[s] + slot.wet * (samples[s] - dry[s]);
        }
    }
    fresh = false;
}

void Chain::clear() {
    for (const std::unique_ptr<Slot>& slot : slots) {
        if (slot->used) slot->effect->clear();
        slot->used = false;
        slot->gain.store(1.0f, std::memory_order_relaxed);
    }
    fresh = true;
}

double Chain::ringing() const {
    double longest = 0.0;
    for (const std::unique_ptr<Slot>& slot : slots) {
        double seconds = 0.05; // the longest of the short ones
        if (slot->kind == EffectKind::Echo) seconds = static_cast<double>(slot->want[0].load(std::memory_order_relaxed));
        if (slot->kind == EffectKind::Convolution) seconds = slot->seconds;
        if (slot->kind == EffectKind::Gate) seconds = static_cast<double>(slot->want[3].load(std::memory_order_relaxed)) + 0.05;
        longest += seconds;
    }
    return longest;
}

Chain::Slot* Chain::find(std::string_view id) const {
    for (const std::unique_ptr<Slot>& slot : slots)
        if (slot->id == id) return slot.get();
    return nullptr;
}

std::unique_ptr<Chain> buildChain(const std::vector<EffectDef>& effects, uint32_t most, const ChainNeeds& needs) {
    if (effects.empty()) return nullptr;
    g_built.fetch_add(1, std::memory_order_relaxed);
    auto chain = std::make_unique<Chain>();
    chain->rate = needs.rate;
    chain->channels = needs.channels;
    chain->dry.resize(static_cast<size_t>(std::max(needs.frames, 1u)) * needs.channels);
    for (size_t i = 0; i < effects.size() && i < most; ++i) {
        std::unique_ptr<Effect> effect = make(effects[i], needs);
        if (!effect) continue; // no recording: the sound goes on without
        auto slot = std::make_unique<Chain::Slot>();
        slot->id = effects[i].id;
        slot->kind = effects[i].kind;
        if (slot->kind == EffectKind::Convolution) slot->seconds = static_cast<ConvolutionEffect&>(*effect).convolver.impulse().seconds + static_cast<double>(kConvolverBlock) / needs.rate;
        slot->effect = std::move(effect);
        chain->slots.push_back(std::move(slot));
    }
    if (chain->slots.empty()) return nullptr;
    setValues(*chain, effects);
    return chain;
}

bool sameChain(const std::vector<EffectDef>& a, const std::vector<EffectDef>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const EffectDef& x, const EffectDef& y) {
        return x.id == y.id && x.kind == y.kind && x.sidechain == y.sidechain && (x.kind != EffectKind::Convolution || x.ir.file == y.ir.file);
    });
}

void setValue(Chain::Slot& slot, uint32_t key, float value) {
    slot.want[key].store(clampTo(effectKeys(slot.kind)[key], value), std::memory_order_relaxed);
}

void setValues(Chain& chain, const std::vector<EffectDef>& effects) {
    for (const EffectDef& e : effects) {
        Chain::Slot* const slot = chain.find(e.id);
        if (!slot) continue;
        slot->on.store(e.on, std::memory_order_relaxed);
        for (uint32_t i = 0; i < effectKeys(e.kind).size(); ++i) setValue(*slot, i, e.values[i]);
    }
}

bool effectResponseDb(const EffectDef& d, float hz, float& db, uint32_t rate) {
    const std::span<const EffectKey> keys = effectKeys(d.kind);
    float v[kEffectValues] = {};
    for (size_t i = 0; i < keys.size(); ++i) v[i] = clampTo(keys[i], d.values[i]);
    double gain = 1.0;
    Biquad band;
    const auto add = [&] {
        gain *= band.gainAt(hz, rate);
        band = {};
    };
    switch (d.kind) {
    case EffectKind::Eq:
        if (v[0] > 0.0f) band.highpass(pitchIn(v[0], rate), rate), add();
        if (v[1] != 0.0f) band.shelf(pitchIn(v[2], rate), v[1], rate, false), add();
        if (v[3] != 0.0f) band.peak(pitchIn(v[4], rate), v[3], rate), add();
        if (v[5] != 0.0f) band.shelf(pitchIn(v[6], rate), v[5], rate, true), add();
        break;
    case EffectKind::Filter: setFilter(band, v, rate), add(); break;
    case EffectKind::Parametric:
        for (int i = 0; i < 4; ++i)
            if (v[i * 3 + 1] != 0.0f) band.peak(pitchIn(v[i * 3], rate), v[i * 3 + 1], rate, v[i * 3 + 2]), add();
        break;
    default: return false;
    }
    db = static_cast<float>(20.0 * std::log10(std::max(gain, 1e-6)));
    return true;
}

} // namespace mkaudio
