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

// Two-pole low-pass of both channels. 20000 Hz and more: off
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
    void process(float* s, uint32_t frames, const float* v) override {
        float values[Equalizer::kValues];
        std::copy(v, v + Equalizer::kValues, values);
        eq.process(s, frames, 2, values, rate);
    }
    void clear() override { eq = {}; }
};

struct CompressorEffect : Effect {
    uint32_t rate;
    const std::atomic<float>* key; // null: its own sound
    Compressor compressor;
    float lowest = 1.0f;
    CompressorEffect(uint32_t r, const std::atomic<float>* k) : rate(r), key(k) {}
    void process(float* s, uint32_t frames, const float* v) override {
        lowest = compressor.process(s, frames, 2, key ? key->load(std::memory_order_relaxed) : -1.0f, v[0], v[1], v[2], v[3], v[4], rate);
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
    void process(float* s, uint32_t frames, const float* v) override { echo.process(s, frames, 2, v[0], v[1], v[2], rate); }
    void clear() override { echo.clear(); }
};

struct ReverbEffect : Effect {
    Freeverb verb;
    explicit ReverbEffect(uint32_t rate) { verb.allocate(rate); }
    void process(float* s, uint32_t frames, const float* v) override {
        const float feedback = v[0] * 0.28f + 0.7f, damp = v[1] * 0.4f, width = v[2]; // as on a bus
        const float wet1 = v[3] * 3.0f * (width * 0.5f + 0.5f), wet2 = v[3] * 3.0f * ((1.0f - width) * 0.5f), dry = v[4];
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
            float tail[2];
            verb.process((s[0] + s[1]) * 0.015f, feedback, damp, tail);
            s[0] = s[0] * dry + tail[0] * wet1 + tail[1] * wet2;
            s[1] = s[1] * dry + tail[1] * wet1 + tail[0] * wet2;
        }
    }
    void clear() override { verb.clear(); }
};

struct LimiterEffect : Effect {
    Limiter limiter;
    float lowest = 1.0f;
    explicit LimiterEffect(uint32_t rate) { limiter.allocate(rate); }
    void process(float* s, uint32_t frames, const float* v) override {
        const float now = limiter.process(s, frames, 2, gainOf(v[0]));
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
    void process(float* s, uint32_t frames, const float* v) override {
        drive.set(v[0]);
        tone.set(v[1], rate);
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
            float y[2] = {drive(s[0]), drive(s[1])};
            if (tone.on()) tone.filter.process(y, 1, 2);
            for (int c = 0; c < 2; ++c) s[c] += v[2] * (y[c] - s[c]);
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
    void process(float* s, uint32_t frames, const float* v) override {
        const double base = (flanger ? 0.0005 : 0.015) * rate, depth = static_cast<double>(v[1]) * 0.001 * rate, step = kTurn * static_cast<double>(v[0]) / rate;
        const float feedback = flanger ? v[2] : 0.0f, mix = flanger ? v[3] : v[2];
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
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
    void process(float* s, uint32_t frames, const float* v) override {
        const double step = (1.0 - std::pow(2.0, static_cast<double>(v[0]) / 12.0)) / window, back = 0.25 / window;
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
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
    void process(float* s, uint32_t frames, const float* v) override {
        const double step = kTurn * static_cast<double>(v[0]) / rate;
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
            const float gain = 1.0f - v[1] * (0.5f - 0.5f * static_cast<float>(std::cos(phase)));
            s[0] *= gain;
            s[1] *= gain;
            phase += step;
            if (phase >= kTurn) phase -= kTurn;
        }
    }
    void clear() override { phase = 0.0; }
};

struct RadioEffect : Effect {
    uint32_t rate;
    float low = -1.0f, high = -1.0f;
    Biquad bands[4]; // two high-passes, two low-passes
    Drive drive;
    float level = 0.0f, up, down; // of the voice in it: the noise comes and goes with it
    uint32_t noise = 0x9E3779B9u;
    explicit RadioEffect(uint32_t r) : rate(r), up(1.0f - std::exp(-1.0f / (0.01f * static_cast<float>(r)))), down(1.0f - std::exp(-1.0f / (0.2f * static_cast<float>(r)))) {}
    void process(float* s, uint32_t frames, const float* v) override {
        if (v[0] != low || v[1] != high) {
            low = v[0];
            high = v[1];
            for (int i = 0; i < 2; ++i) bands[i].highpass(std::min(static_cast<double>(low), rate * 0.45), rate);
            for (int i = 2; i < 4; ++i) bands[i].lowpass(std::min(static_cast<double>(high), rate * 0.45), rate);
        }
        drive.set(v[2]);
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
            float y = (s[0] + s[1]) * 0.5f;
            for (Biquad& b : bands) b.process(&y, 1, 1);
            const float loud = std::fabs(y);
            level += (loud - level) * (loud > level ? up : down);
            noise ^= noise << 13;
            noise ^= noise >> 17;
            noise ^= noise << 5;
            y = drive(y) + v[3] * level * (static_cast<float>(noise >> 8) / 8388608.0f - 1.0f);
            s[0] += v[4] * (y - s[0]);
            s[1] += v[4] * (y - s[1]);
        }
    }
    void clear() override {
        for (Biquad& b : bands) b.clear();
        level = 0.0f;
        noise = 0x9E3779B9u;
    }
};

struct ConvolutionEffect : Effect {
    Convolver convolver;
    explicit ConvolutionEffect(std::shared_ptr<const Impulse> impulse) : convolver(std::move(impulse)) {}
    void process(float* s, uint32_t frames, const float* v) override {
        const float wet = v[0] * gainOf(v[2]), dry = v[1];
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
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
    explicit StereoEffect(uint32_t rate) : delay(0.0003 * rate), pole(1.0f - std::exp(-6.2831853f * 700.0f / static_cast<float>(rate))), line(0.0004, rate) {}
    void process(float* s, uint32_t frames, const float* v) override {
        for (uint32_t f = 0; f < frames; ++f, s += 2) {
            if (v[0] != 1.0f) {
                const float middle = (s[0] + s[1]) * 0.5f, side = (s[0] - s[1]) * 0.5f * v[0];
                s[0] = middle + side;
                s[1] = middle - side;
            }
            line.write(s[0], s[1]);
            for (uint32_t c = 0; c < 2; ++c) low[c] += (line.read(delay, 1 - c) - low[c]) * pole; // what comes around the head
            for (uint32_t c = 0; c < 2; ++c) s[c] = (s[c] + v[1] * low[c]) / (1.0f + v[1]);
        }
    }
    void clear() override {
        line.clear();
        low[0] = low[1] = 0.0f;
    }
};

std::unique_ptr<Effect> make(const EffectDef& d, const ChainNeeds& needs) {
    switch (d.kind) {
    case EffectKind::Eq: return std::make_unique<EqEffect>(needs.rate);
    case EffectKind::Compressor: return std::make_unique<CompressorEffect>(needs.rate, d.sidechain.empty() || !needs.level ? nullptr : needs.level(d.sidechain));
    case EffectKind::Echo: return std::make_unique<EchoEffect>(needs.rate);
    case EffectKind::Reverb: return std::make_unique<ReverbEffect>(needs.rate);
    case EffectKind::Limiter: return std::make_unique<LimiterEffect>(needs.rate);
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
    case EffectKind::Stereo: return std::make_unique<StereoEffect>(needs.rate);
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

void Chain::process(float* stereo, uint32_t frames) {
    const auto most = static_cast<uint32_t>(dry.size() / 2);
    for (uint32_t f = 0; f < frames; f += most) part(stereo + static_cast<size_t>(f) * 2, std::min(most, frames - f));
}

void Chain::part(float* stereo, uint32_t frames) {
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
        if (blend) std::copy(stereo, stereo + frames * 2, dry.begin());
        if (settled(slot, count)) {
            slot.effect->process(stereo, frames, slot.now);
        } else {
            for (uint32_t f = 0; f < frames; f += kMovingFrames) {
                const uint32_t n = std::min(kMovingFrames, frames - f);
                moveValues(slot, count, n, rate, false);
                slot.effect->process(stereo + f * 2, n, slot.now);
            }
        }
        slot.gain.store(slot.effect->gain(), std::memory_order_relaxed);
        if (!blend) continue;
        const float step = (on ? 1.0f : -1.0f) / (kOnSeconds * static_cast<float>(rate));
        for (uint32_t f = 0; f < frames; ++f) {
            slot.wet = std::clamp(slot.wet + step, 0.0f, 1.0f);
            for (uint32_t s = f * 2; s < f * 2 + 2; ++s) stereo[s] = dry[s] + slot.wet * (stereo[s] - dry[s]);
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
    chain->dry.resize(static_cast<size_t>(std::max(needs.frames, 1u)) * 2);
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

} // namespace mkaudio
