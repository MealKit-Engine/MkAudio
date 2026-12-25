#include "SynthVoice.h"

#include "Random.h"
#include "SynthDefs.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace mkaudio {
namespace {

// Keys by their place in SynthDefs.cpp
enum WindKey : uint32_t { kStrength, kTone, kWidth, kGust, kGustRate, kHowl };
enum EngineKey : uint32_t { kRpm, kIdle, kCylinders, kLoad, kRough, kNoise, kBody };
enum UiKey : uint32_t { kShape, kFreq, kTo, kLength, kAttack, kDecay, kClick, kBright };

constexpr double kTop = 0.45;      // of the rate: nothing is made above
constexpr double kFade = 0.05;     // seconds, wind and engines
constexpr double kEnd = 0.005;     // the same of Ui, at its end
constexpr double kWhole = 18446744073709551616.0; // 2^64, a cycle in Synth::m_phase
constexpr float kWindLevel = 0.102f, kEngineLevel = 0.17f; // rms of the defaults, computed for -20 LUFS from their spectra and the K filter
constexpr float kUiLevel = 0.5f;   // peak

// ---------------------------------------------------------------- Math of our own: the last bits of sin and exp of the C library differ from system to system
constexpr double sineOf(double turns) { // its series over a quarter
    turns -= static_cast<double>(static_cast<int64_t>(turns));
    if (turns < 0.0) turns += 1.0;
    const double sign = turns >= 0.5 ? -1.0 : 1.0;
    if (turns >= 0.5) turns -= 0.5;
    if (turns > 0.25) turns = 0.5 - turns;
    const double x = turns * 6.283185307179586;
    double term = x, sum = x;
    for (int i = 1; i <= 9; ++i) {
        term *= -x * x / static_cast<double>(2 * i * (2 * i + 1));
        sum += term;
    }
    return sign * sum;
}

constexpr uint32_t kSineBits = 10, kSineSize = 1u << kSineBits;
constexpr std::array<float, kSineSize + 1> kSine = [] {
    std::array<float, kSineSize + 1> table{};
    for (uint32_t i = 0; i <= kSineSize; ++i) table[i] = static_cast<float>(sineOf(static_cast<double>(i) / kSineSize));
    return table;
}();
float sine(uint32_t phase) { // 2^32 is a turn
    const uint32_t i = phase >> (32 - kSineBits);
    const float between = static_cast<float>(phase & ((1u << (32 - kSineBits)) - 1)) * (1.0f / static_cast<float>(1u << (32 - kSineBits)));
    return kSine[i] + (kSine[i + 1] - kSine[i]) * between;
}

double exp2Of(double x) {
    x = std::clamp(x, -1000.0, 1000.0);
    const double whole = std::floor(x), y = (x - whole) * 0.6931471805599453;
    double term = 1.0, sum = 1.0;
    for (int i = 1; i <= 14; ++i) {
        term *= y / static_cast<double>(i);
        sum += term;
    }
    return sum * std::bit_cast<double>(static_cast<uint64_t>(static_cast<int64_t>(whole) + 1023) << 52);
}
double log2Of(double v) { // v over 0
    const auto bits = std::bit_cast<uint64_t>(v);
    const double m = std::bit_cast<double>((bits & 0x000fffffffffffffull) | 0x3ff0000000000000ull); // 1..2
    const double z = (m - 1.0) / (m + 1.0);
    double power = z, sum = z;
    for (int i = 3; i <= 25; i += 2) {
        power *= z * z;
        sum += power / static_cast<double>(i);
    }
    return static_cast<double>(static_cast<int64_t>((bits >> 52) & 0x7ff) - 1023) + sum * 2.0 * 1.4426950408889634;
}

float soft(float x) { // straight up to 1, never over 2
    const float size = std::fabs(x);
    return size <= 1.0f ? x : std::copysign(2.0f - 1.0f / size, x);
}

// What rounds the edge of a square and the corner of a triangle, so that they hold no tones over half the rate. t: 0..1 of the wave, dt: a frame
float edge(float t, float dt) {
    if (t < dt) {
        t /= dt;
        return t + t - t * t - 1.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt;
        return t * t + t + t + 1.0f;
    }
    return 0.0f;
}
float corner(float t, float dt) {
    if (t < dt) {
        t = t / dt - 1.0f;
        return -t * t * t / 3.0f;
    }
    if (t > 1.0f - dt) {
        t = (t - 1.0f) / dt + 1.0f;
        return t * t * t / 3.0f;
    }
    return 0.0f;
}
float fraction(float t) { return t >= 1.0f ? t - 1.0f : t; }

} // namespace

// ---------------------------------------------------------------- Shared
void Synth::Filter::tune(double hz, double q, uint32_t rate) noexcept {
    const double turn = std::clamp(hz / static_cast<double>(rate), 1e-5, kTop) * 0.5;
    const double g = sineOf(turn) / sineOf(turn + 0.25), damp = 1.0 / q; // tan
    const double a = 1.0 / (1.0 + g * (g + damp));
    k = static_cast<float>(damp);
    a1 = static_cast<float>(a);
    a2 = static_cast<float>(g * a);
    a3 = static_cast<float>(g * g * a);
    level = static_cast<float>(1.0 / std::sqrt(g * damp * a)); // its share of the power of white noise
}

float Synth::white(uint64_t& state) noexcept {
    Random r(0);
    r.state = state;
    const float x = r.range(-1.0f, 1.0f);
    state = r.state;
    return x;
}

void Synth::start(const SynthDef& def, uint32_t seed, uint32_t rate, bool loop) noexcept {
    m_kind = def.kind;
    m_silent = !def.other.empty() || synthKeys(def.kind).empty();
    m_rate = std::max(rate, 1000u);
    m_seed = seed;
    const std::span<const SynthKey> keys = synthKeys(def.kind);
    for (size_t i = 0; i < kSynthValues; ++i) m_target[i] = i < keys.size() ? clampTo(keys[i], def.values[i]) : 0.0f;
    const bool endless = loop && synthEndless(def.kind) && !m_silent;
    m_length = endless ? 0 : std::max<uint64_t>(static_cast<uint64_t>(synthSeconds(def) * static_cast<double>(m_rate) + 0.5), 1);
    m_ease = static_cast<float>(1.0 - exp2Of(-static_cast<double>(kStep) / static_cast<double>(m_rate) * 150.0 * 1.4426950408889634)); // 95% after 20 ms
    restart();
}

void Synth::restart() noexcept {
    m_first = true;
    m_frame = 0;
    m_left = 0;
    m_noise = Random((static_cast<uint64_t>(m_seed) << 1) | 1u).state;
    m_slow = Random((static_cast<uint64_t>(m_seed) << 33) | 2u).state;
    for (Filter& f : m_filters) f = {};
    m_level = m_level2 = m_rumble = m_envelope = 0.0f;
    m_phase = 0;
    m_speed = 0.0;
    m_gustAt = 0.0;
    m_gustFrom = white(m_slow);
    m_gustTo = white(m_slow);
    m_partialCount = 0;
    if (m_kind != SynthKind::Engine || m_silent) return;
    const auto cylinders = static_cast<uint32_t>(m_target[kCylinders] + 0.5f);
    for (uint32_t h = 1; h <= kHarmonics; ++h) {
        Partial& p = m_partials[m_partialCount++];
        p = {};
        p.order = h * cylinders;
        p.offset = (1u << 30) + h * h * 0x0a3d70a4u; // a cosine, each turned a little more: all peaks at one point would crackle
        p.share = static_cast<float>(log2Of(static_cast<double>(h)));
        p.firing = true;
    }
    // Cylinders that aren't quite alike: tones between the harmonics, the same in every cycle
    for (uint32_t order = 1; order <= kPartials - kHarmonics; ++order) {
        const float strength = 0.7f + 0.3f * white(m_slow), turned = white(m_slow);
        if (order % cylinders == 0) continue;
        Partial& p = m_partials[m_partialCount++];
        p = {};
        p.order = order;
        p.offset = static_cast<uint32_t>(static_cast<int32_t>(turned * 2147483000.0f));
        p.share = strength;
    }
}

void Synth::set(uint32_t key, float value) noexcept {
    const std::span<const SynthKey> keys = synthKeys(m_kind);
    if (key < keys.size() && keys[key].curve) m_target[key] = clampTo(keys[key], value);
}

uint32_t Synth::render(float* mono, uint32_t frames) noexcept {
    uint32_t done = 0;
    while (done < frames) {
        if (m_left == 0) {
            if (m_length > 0 && m_frame >= m_length) break;
            step();
        }
        const uint32_t n = std::min(frames - done, m_left), at = kStep - m_left;
        if (mono) std::copy_n(m_out + at, n, mono + done);
        m_left -= n;
        done += n;
        if (m_length > 0 && m_frame >= m_length && m_left <= m_frame - m_length) { // the rest of the last step is behind the end
            done -= static_cast<uint32_t>(m_frame - m_length) - m_left;
            m_left = 0;
            break;
        }
    }
    return done;
}

void Synth::skip(uint64_t frames) noexcept {
    while (frames > 0) {
        const auto n = static_cast<uint32_t>(std::min<uint64_t>(frames, 1u << 20));
        if (render(nullptr, n) < n) return;
        frames -= n;
    }
}

void Synth::seek(uint64_t frame) noexcept {
    if (m_length > 0) frame = std::min(frame, m_length);
    if (frame == 0 || !synthEndless(m_kind)) {
        restart();
        skip(frame);
        return;
    }
    m_left = 0;
    m_frame = frame - frame % kStep;
    skip(frame - m_frame);
}

void Synth::step() noexcept {
    for (uint32_t i = 0; i < kSynthValues; ++i) {
        const float to = m_target[i];
        m_now[i] = m_first || std::fabs(to - m_now[i]) <= std::fabs(to) * 1e-5f ? to : m_now[i] + (to - m_now[i]) * m_ease;
    }
    if (m_silent) std::fill_n(m_out, kStep, 0.0f);
    else if (m_kind == SynthKind::Wind) wind(m_out);
    else if (m_kind == SynthKind::Engine) engine(m_out);
    else ui(m_out);
    if (synthEndless(m_kind)) { // in, and out before its end
        const double over = std::min(kFade * m_rate, m_length > 0 ? static_cast<double>(m_length) * 0.5 : 1e9);
        const bool in = static_cast<double>(m_frame) < over, out = m_length > 0 && static_cast<double>(m_frame + kStep) + over > static_cast<double>(m_length);
        for (uint32_t i = 0; (in || out) && i < kStep; ++i) {
            const auto at = static_cast<double>(m_frame + i);
            double gain = std::min(at / over, 1.0);
            if (m_length > 0) gain = std::min(gain, std::max(static_cast<double>(m_length) - 1.0 - at, 0.0) / over);
            m_out[i] *= static_cast<float>(gain);
        }
    }
    for (float& x : m_out) x = soft(x);
    m_first = false;
    m_frame += kStep;
    m_left = kStep;
}

// ---------------------------------------------------------------- Wind: two bands of noise and a low rumble that gusts move, and one narrow band that howls
void Synth::wind(float* out) noexcept {
    m_gustAt += static_cast<double>(value(kGustRate)) * kStep / m_rate;
    while (m_gustAt >= 1.0) {
        m_gustAt -= 1.0;
        m_gustFrom = m_gustTo;
        m_gustTo = white(m_slow);
    }
    const auto t = static_cast<float>(m_gustAt);
    const float gust = value(kGust) * (m_gustFrom + (m_gustTo - m_gustFrom) * t * t * (3.0f - 2.0f * t)); // -1..1
    const double centre = static_cast<double>(value(kTone)) * exp2Of(0.7 * static_cast<double>(gust));
    const double q = 0.6 * exp2Of((1.0 - static_cast<double>(value(kWidth))) * 4.3);
    m_filters[0].tune(centre / 1.25, q, m_rate);
    m_filters[1].tune(centre * 1.5, q, m_rate);
    m_filters[2].tune(centre * 2.0 * exp2Of(0.3 * static_cast<double>(gust)), 30.0, m_rate);
    const double low = 6.283185307179586 * 120.0 / m_rate;
    const auto slow = static_cast<float>(low / (1.0 + low)); // one pole at 120 Hz
    const float strength = value(kStrength);
    // Power 1, 0.5 and 0.12 of the three; noise of -1..1 has a power of a third
    const float level = kWindLevel * strength * std::sqrt(strength) * 2.8284271f * (1.0f + 0.8f * gust) * std::sqrt(3.0f / 1.62f);
    const float howl = level * value(kHowl) * (0.35f + 0.65f * 0.5f * (1.0f + gust)) * m_filters[2].level;
    const float first = m_filters[0].level, second = 0.70710678f * m_filters[1].level, rumble = std::sqrt(0.12f * (2.0f - slow) / slow);
    if (m_first) {
        m_level = level;
        m_level2 = howl;
    }
    for (uint32_t i = 0; i < kStep; ++i) {
        const float a = white(m_noise), b = white(m_noise), at = static_cast<float>(i) * (1.0f / kStep);
        m_filters[0].run(a);
        m_filters[1].run(b);
        m_filters[2].run(a);
        m_rumble += (b - m_rumble) * slow;
        out[i] = (m_filters[0].outBand * first + m_filters[1].outBand * second + m_rumble * rumble) * (m_level + (level - m_level) * at) +
                 m_filters[2].outBand * (m_level2 + (howl - m_level2) * at);
    }
    m_level = level;
    m_level2 = howl;
}

// ---------------------------------------------------------------- Engine: the harmonics of the firing, uneven cylinders between them, and noise in time with it
void Synth::engine(float* out) noexcept {
    const float rpm = value(kRpm), idle = value(kIdle), load = value(kLoad), rough = value(kRough);
    const double speed = static_cast<double>(rpm) / 120.0 / m_rate, body = static_cast<double>(value(kBody)); // a cycle is two turns
    const double rise = static_cast<double>(rpm < idle ? rpm / idle : 1.0f + 0.6f * std::min((rpm - idle) / 6000.0f, 1.0f));
    const double slope = 2.2 - 1.2 * static_cast<double>(load);
    double gains[kPartials], power = 0.0;
    for (uint32_t i = 0; i < m_partialCount; ++i) {
        const Partial& p = m_partials[i];
        const double hz = speed * m_rate * p.order;
        double gain = p.firing ? exp2Of(-slope * static_cast<double>(p.share)) : static_cast<double>(p.share * rough) * 0.45;
        const double x = hz / body, wide = x * x / 2.25; // the exhaust and the housing ring at `body`
        gain *= 1.0 + 2.0 * std::sqrt(wide / ((1.0 - x * x) * (1.0 - x * x) + wide));
        power += gain * gain * 0.5;
        gains[i] = gain * std::clamp((kTop - hz / m_rate) / 0.05, 0.0, 1.0);
    }
    const double level = static_cast<double>(kEngineLevel) * (0.5 + static_cast<double>(load)) * rise;
    const double scale = level / std::sqrt(std::max(power, 1e-9));
    // Noise that is louder at each firing: 0.25 + 0.75 * pulse has a power of 0.3066, the noise itself a third
    m_filters[0].tune(body * exp2Of(2.5 + static_cast<double>(load)), 0.8, m_rate);
    const float hiss = static_cast<float>(level) * value(kNoise) * (0.4f + 1.2f * load) * m_filters[0].level * 3.128f;
    if (m_first) {
        m_speed = speed;
        m_level = hiss;
        for (uint32_t i = 0; i < m_partialCount; ++i) m_partials[i].gain = static_cast<float>(gains[i] * scale);
    }
    uint32_t phases[kStep];
    for (uint32_t i = 0; i < kStep; ++i) {
        phases[i] = static_cast<uint32_t>(m_phase >> 32);
        m_phase += static_cast<uint64_t>((m_speed + (speed - m_speed) * (static_cast<double>(i) / kStep)) * kWhole);
    }
    std::fill_n(out, kStep, 0.0f);
    for (uint32_t i = 0; i < m_partialCount; ++i) {
        Partial& p = m_partials[i];
        const auto gain = static_cast<float>(gains[i] * scale);
        const float by = (gain - p.gain) * (1.0f / kStep);
        if (gain > 0.0f || p.gain > 0.0f)
            for (uint32_t f = 0; f < kStep; ++f) out[f] += sine(phases[f] * p.order + p.offset) * (p.gain + by * static_cast<float>(f));
        p.gain = gain;
    }
    const uint32_t cylinders = m_partials[0].order;
    for (uint32_t i = 0; i < kStep; ++i) {
        const float open = 0.5f + 0.5f * sine(phases[i] * cylinders + (1u << 30));
        m_filters[0].run(white(m_noise) * (0.25f + 0.75f * open * open * open));
        out[i] += m_filters[0].outBand * (m_level + (hiss - m_level) * (static_cast<float>(i) * (1.0f / kStep)));
    }
    m_speed = speed;
    m_level = hiss;
}

// ---------------------------------------------------------------- Ui: one wave that slides, under a short envelope
void Synth::ui(float* out) noexcept {
    const auto shape = static_cast<SynthShape>(static_cast<int>(value(kShape)));
    const double length = static_cast<double>(m_length), rate = static_cast<double>(m_rate);
    const double from = log2Of(std::max(static_cast<double>(value(kFreq)), 1.0));
    const double to = value(kTo) > 0.0f ? log2Of(std::max(static_cast<double>(value(kTo)), 20.0)) : from;
    const auto speedAt = [&](double frame) { return std::min(exp2Of(from + (to - from) * std::min(frame / length, 1.0)) / rate, kTop); };
    const double speed = speedAt(static_cast<double>(m_frame + kStep));
    if (m_frame == 0) m_speed = speedAt(0.0);
    const double hz = speed * rate;
    if (shape == SynthShape::Noise) m_filters[0].tune(hz, 1.0, m_rate);
    m_filters[1].tune(hz * exp2Of(1.0 + 4.0 * static_cast<double>(value(kBright))), 0.70710678, m_rate);
    const float attack = value(kAttack) * static_cast<float>(rate);
    const auto fall = static_cast<float>(exp2Of(-9.965784284662087 / (static_cast<double>(value(kDecay)) * rate))); // 60 dB
    const double fade = std::max(std::min(kEnd * rate, length * 0.25), 1.0), clickFrames = 0.003 * rate;
    const float click = value(kClick);
    for (uint32_t i = 0; i < kStep; ++i) {
        const double frame = static_cast<double>(m_frame + i);
        const auto dt = static_cast<float>(m_speed + (speed - m_speed) * (static_cast<double>(i) / kStep));
        const float t = std::min(static_cast<float>(static_cast<double>(m_phase) / kWhole), 0.99999994f);
        float x = 0.0f;
        switch (shape) {
        case SynthShape::Sine: x = sine(static_cast<uint32_t>(m_phase >> 32)); break;
        case SynthShape::Triangle:
            x = t < 0.25f ? 4.0f * t : t < 0.75f ? 2.0f - 4.0f * t : 4.0f * t - 4.0f;
            x += 4.0f * dt * (corner(fraction(t + 0.25f), dt) - corner(fraction(t + 0.75f), dt));
            break;
        case SynthShape::Square: x = (t < 0.5f ? 1.0f : -1.0f) + edge(t, dt) - edge(fraction(t + 0.5f), dt); break;
        case SynthShape::Noise:
            m_filters[0].run(white(m_noise));
            x = m_filters[0].outBand * m_filters[0].level * 0.6f; // the peaks of noise are about three times its mean: near those of a wave
            break;
        }
        m_phase += static_cast<uint64_t>(static_cast<double>(dt) * kWhole);
        m_envelope = frame + 1.0 < static_cast<double>(attack) ? static_cast<float>(frame + 1.0) / attack : frame < static_cast<double>(attack) || m_frame + i == 0 ? 1.0f : m_envelope * fall;
        x *= m_envelope;
        if (click > 0.0f && frame < clickFrames) x += white(m_slow) * click * static_cast<float>(1.0 - frame / clickFrames);
        m_filters[1].run(x);
        out[i] = m_filters[1].outLow * kUiLevel * static_cast<float>(std::clamp((length - 1.0 - frame) / fade, 0.0, 1.0));
    }
    m_speed = speed;
}

// ----------------------------------------------------------------
std::vector<float> renderSynth(const SynthDef& def, uint32_t seed, float seconds, uint32_t rate) {
    Synth synth;
    synth.start(def, seed, rate, seconds > 0.0f);
    const uint64_t length = synth.length();
    uint64_t frames = seconds > 0.0f ? static_cast<uint64_t>(std::min(static_cast<double>(seconds), 3600.0) * std::max(rate, 1000u) + 0.5) : length;
    if (length > 0) frames = std::min(frames, length);
    std::vector<float> out(static_cast<size_t>(frames));
    out.resize(synth.render(out.data(), static_cast<uint32_t>(out.size())));
    return out;
}

} // namespace mkaudio
