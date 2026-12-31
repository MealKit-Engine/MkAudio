// The effects themselves, without a mixer: chains (src/Effects.h) and the convolution (src/Convolver.h)
#include "TestKit.h"

#include "../src/BusEffects.h"
#include "../src/EffectDefs.h"
#include "../src/Effects.h"
#include "../src/Fft.h"
#include "mkaudio/Events.h"

#include <algorithm>
#include <memory>
#include <random>

using namespace mkaudio;

namespace {

constexpr uint32_t kRate = 48000;

EffectDef effect(EffectKind kind, std::initializer_list<std::pair<const char*, float>> values = {}, const char* id = "x") {
    EffectDef e = defaultEffect(kind);
    e.id = id;
    for (const auto& [name, value] : values) {
        const uint32_t k = effectKeyNamed(kind, name);
        CHECK(k != kNoKey);
        if (k != kNoKey) e.values[k] = value;
    }
    return e;
}
std::shared_ptr<const Impulse> impulseOf(const std::vector<float>& samples, uint32_t channels = 1) {
    return Impulse::make(samples.data(), samples.size() / channels, channels, kRate);
}
std::unique_ptr<Chain> chainOf(const std::vector<EffectDef>& effects, std::shared_ptr<const Impulse> impulse = nullptr, const std::atomic<float>* level = nullptr) {
    ChainNeeds needs;
    needs.rate = kRate;
    needs.level = [level](const std::string&) { return level; };
    needs.impulse = [impulse](const ClipRef&) { return impulse; };
    return buildChain(effects, kMaxBusEffects, needs);
}
std::vector<float> through(Chain& chain, std::vector<float> stereo, uint32_t block = 480) {
    const auto frames = static_cast<uint32_t>(stereo.size() / 2);
    for (uint32_t f = 0; f < frames; f += block) chain.process(stereo.data() + static_cast<size_t>(f) * 2, std::min(block, frames - f));
    return stereo;
}
std::vector<float> through(const EffectDef& e, const std::vector<float>& stereo, uint32_t block = 480) { return through(*chainOf({e}), stereo, block); }
std::vector<float> sine(double hz, double seconds, float level = 0.3f, double right = 0.0) { // right: how far its phase is on
    const auto frames = static_cast<size_t>(seconds * kRate);
    std::vector<float> out(frames * 2);
    for (size_t i = 0; i < frames; ++i) {
        const double at = 6.283185307179586 * hz * static_cast<double>(i) / kRate;
        out[i * 2] = level * static_cast<float>(std::sin(at));
        out[i * 2 + 1] = level * static_cast<float>(std::sin(at + right));
    }
    return out;
}
std::vector<float> noise(size_t frames, float level, unsigned seed = 1) {
    std::mt19937 random(seed);
    std::vector<float> out(frames * 2);
    for (float& s : out) s = level * (static_cast<float>(random() >> 8) / 8388608.0f - 1.0f);
    return out;
}
float loudest(const std::vector<float>& stereo, size_t from, size_t to) { // frames
    float peak = 0.0f;
    for (size_t i = from * 2; i < std::min(to * 2, stereo.size()); ++i) peak = std::fmax(peak, std::fabs(stereo[i]));
    return peak;
}
// The largest difference when b comes `late` frames after a
float apart(const std::vector<float>& a, const std::vector<float>& b, size_t late = 0) {
    float most = a.size() == b.size() ? 0.0f : 1e9f;
    for (size_t i = late * 2; i < std::min(a.size(), b.size()); ++i) most = std::fmax(most, std::fabs(b[i] - a[i - late * 2]));
    return most;
}

void testTable() {
    for (uint32_t i = 0; i < kEffectKinds; ++i) {
        const auto kind = static_cast<EffectKind>(i);
        EffectKind back = EffectKind::Eq;
        CHECK(effectNamed(effectName(kind), back) && back == kind);
        CHECK(!effectKeys(kind).empty() && effectKeys(kind).size() <= kEffectValues);
        for (const EffectKey& k : effectKeys(kind)) CHECK(k.min < k.max && k.initial >= k.min && k.initial <= k.max && std::string(k.name) != "on");
        const EffectDef e = defaultEffect(kind);
        CHECK(e.kind == kind && e.on);
    }
}

void testNeutral() {
    const std::vector<float> in = noise(9600, 0.4f);
    struct Neutral {
        EffectDef e;
        size_t late;
    };
    const std::vector<Neutral> all = {
        {effect(EffectKind::Eq), 0},
        {effect(EffectKind::Compressor, {{"ratio", 1.0f}}), 0},
        {effect(EffectKind::Echo, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Reverb, {{"wet", 0.0f}}), 0},
        {effect(EffectKind::Limiter, {{"ceiling", 0.0f}}), 239}, // it looks 5 ms ahead
        {effect(EffectKind::Distortion, {{"drive", 0.0f}, {"tone", 20000.0f}}), 0},
        {effect(EffectKind::Distortion, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Chorus, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Flanger, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Pitch, {{"semitones", 0.0f}}), 1200}, // the middle of its window
        {effect(EffectKind::Pitch, {{"mix", 0.0f}, {"semitones", 5.0f}}), 0},
        {effect(EffectKind::Tremolo, {{"depth", 0.0f}}), 0},
        {effect(EffectKind::Radio, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Convolution, {{"wet", 0.0f}}), 0},
        {effect(EffectKind::Stereo), 0},
        {effect(EffectKind::Filter, {{"type", 4.0f}}), 0}, // a peak of 0 dB
        {effect(EffectKind::Gate, {{"range", 0.0f}}), 0},
        {effect(EffectKind::Phaser, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Crusher, {{"mix", 0.0f}}), 0},
        {effect(EffectKind::Parametric), 0}, // every band at 0 dB
    };
    const auto impulse = impulseOf({0.5f, 0.25f});
    for (const Neutral& n : all)
        for (const uint32_t block : {137u, 480u, 1024u}) {
            const auto chain = chainOf({n.e}, impulse);
            CHECK(chain && chain->slots.size() == 1);
            const float most = apart(in, through(*chain, in, block), n.late);
            CHECK(most <= 1e-6f);
            if (most > 1e-6f) std::printf("  %s changes by %g\n", effectName(n.e.kind), static_cast<double>(most));
        }
    // Bypassed: the very same samples
    for (uint32_t i = 0; i < kEffectKinds; ++i) {
        EffectDef e = effect(static_cast<EffectKind>(i));
        e.on = false;
        CHECK(through(*chainOf({e}, impulse), in) == in);
    }
    // Without its recording a convolution isn't there at all
    CHECK(!chainOf({effect(EffectKind::Convolution)}) && !chainOf({}));
}

void testOrder() {
    const std::vector<float> in = sine(150.0, 0.5, 0.6f);
    const EffectDef drive = effect(EffectKind::Distortion, {{"drive", 24.0f}}, "drive"), bass = effect(EffectKind::Eq, {{"eqLow", -18.0f}}, "bass");
    const std::vector<float> one = through(*chainOf({drive, bass}), in), other = through(*chainOf({bass, drive}), in);
    CHECK(apart(one, other) > 0.05f);
    CHECK(apart(one, through(bass, through(drive, in))) == 0.0f && apart(other, through(drive, through(bass, in))) == 0.0f);
}

void testDistortion() {
    const std::vector<float> in = sine(300.0, 0.2, 0.7f), out = through(effect(EffectKind::Distortion, {{"drive", 12.0f}, {"tone", 20000.0f}}), in);
    const double k = std::pow(10.0, 12.0 / 20.0) - 1.0;
    float most = 0.0f;
    for (size_t i = 0; i < in.size(); ++i) most = std::fmax(most, std::fabs(out[i] - static_cast<float>(std::tanh(k * static_cast<double>(in[i])) / std::tanh(k))));
    CHECK(most < 1e-5f);
    CHECK(loudest(through(effect(EffectKind::Distortion, {{"drive", 40.0f}}), sine(12000.0, 0.2)), 4800, 9600) < 0.6f); // tone holds the highs back
}

void testTremolo() {
    const std::vector<float> flat(static_cast<size_t>(kRate) * 2, 0.5f), out = through(effect(EffectKind::Tremolo, {{"rate", 5.0f}, {"depth", 0.7f}}), flat);
    const auto [low, high] = std::minmax_element(out.begin(), out.end());
    CHECK(closeTo(*low, 0.15, 1e-4) && closeTo(*high, 0.5, 1e-4));
    int dips = 0; // it goes down through the middle five times a second
    for (size_t i = 2; i < out.size(); i += 2) dips += out[i - 2] >= 0.325f && out[i] < 0.325f;
    CHECK(dips == 5);
}

void testFilter() {
    const auto level = [](float type, double hz) { return loudest(through(effect(EffectKind::Filter, {{"type", type}, {"cutoff", 1000.0f}}), sine(hz, 0.4)), 14400, 19200); };
    CHECK(level(0.0f, 100.0) > 0.28f && level(0.0f, 10000.0) < 0.02f); // low-pass
    CHECK(level(1.0f, 10000.0) > 0.28f && level(1.0f, 100.0) < 0.02f); // high-pass
    CHECK(level(2.0f, 1000.0) > 0.28f && level(2.0f, 100.0) < 0.05f);  // band-pass
    CHECK(level(3.0f, 1000.0) < 0.02f && level(3.0f, 100.0) > 0.28f);  // notch
    const float lifted = loudest(through(effect(EffectKind::Filter, {{"type", 4.0f}, {"gain", 6.0f}}), sine(1000.0, 0.4)), 14400, 19200);
    CHECK(closeTo(lifted, 0.3 * std::pow(10.0, 6.0 / 20.0), 0.01));
}

void testGate() {
    const EffectDef e = effect(EffectKind::Gate, {{"threshold", -20.0f}, {"attack", 0.0f}, {"hold", 0.0f}, {"release", 0.0f}});
    CHECK(loudest(through(e, sine(500.0, 0.2, 0.02f)), 4800, 9600) < 1e-5f); // under it: silent
    CHECK(loudest(through(e, sine(500.0, 0.2, 0.5f)), 4800, 9600) > 0.49f);  // over it: as it was
}

void testCrusher() {
    const std::vector<float> out = through(effect(EffectKind::Crusher, {{"bits", 2.0f}, {"sampleRate", 4800.0f}}), sine(300.0, 0.1, 0.9f));
    size_t changes = 0;
    bool steps = true;
    for (size_t i = 2; i < out.size(); i += 2) {
        changes += out[i] != out[i - 2];
        steps = steps && std::fabs(out[i] * 2.0f - std::round(out[i] * 2.0f)) < 1e-6f; // 2 bits: halves
    }
    CHECK(steps && changes > 20 && changes < 480); // at most a new value every 10th frame
}

void testPhaser() {
    const std::vector<float> in = noise(48000, 0.3f), out = through(effect(EffectKind::Phaser), in);
    CHECK(apart(in, out) > 0.1f && loudest(out, 0, 48000) < 1.5f);
}

// A choice is written by its name
void testChoices() {
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\nmixbus sfx\neffect f filter\nf.type notch\nf.cutoff 440\n", f, &messages) && messages.empty());
    CHECK(f.buses.size() == 1 && f.buses[0].effects.size() == 1 && f.buses[0].effects[0].values[0] == 3.0f);
    CHECK(writeEvents(f).find("f.type notch\n") != std::string::npos);
    CHECK(parseEvents("@format audio-events 3\n\nmixbus sfx\neffect f filter\nf.type round\n", f, &messages) && messages.size() == 1);
}

// The drawn curve is what is heard
void testParametric() {
    const EffectDef e = effect(EffectKind::Parametric, {{"gain2", 9.0f}, {"q2", 2.0f}, {"gain4", -12.0f}});
    for (const double hz : {100.0, 500.0, 700.0, 8000.0}) {
        float db = 0.0f;
        CHECK(effectResponseDb(e, static_cast<float>(hz), db));
        CHECK(closeTo(loudest(through(e, sine(hz, 0.4)), 14400, 19200), 0.3 * std::pow(10.0, db / 20.0), 0.015));
    }
    float db = 0.0f;
    CHECK(effectResponseDb(e, 500.0f, db) && closeTo(db, 9.0, 0.2));
    CHECK(!effectResponseDb(effect(EffectKind::Reverb), 500.0f, db));
}

void testMultiband() {
    // With nothing to hold down the three bands add up to every tone as loud as it was, also where they meet
    const EffectDef flat = effect(EffectKind::Multiband, {{"ratio", 1.0f}});
    for (const double hz : {60.0, 200.0, 700.0, 2500.0, 9000.0}) CHECK(closeTo(loudest(through(flat, sine(hz, 0.4)), 14400, 19200), 0.3, 0.006));
    // Only the band that is over its threshold is turned down
    const EffectDef lows = effect(EffectKind::Multiband, {{"lowThreshold", -40.0f}, {"midThreshold", 0.0f}, {"highThreshold", 0.0f}, {"ratio", 20.0f}});
    CHECK(loudest(through(lows, sine(60.0, 0.6)), 24000, 28800) < 0.1f);
    CHECK(closeTo(loudest(through(lows, sine(7000.0, 0.6)), 24000, 28800), 0.3, 0.01));
}

void testRadio() {
    const EffectDef e = effect(EffectKind::Radio, {{"drive", 0.0f}, {"noise", 0.0f}});
    const auto level = [&](double hz) { return loudest(through(e, sine(hz, 0.6)), 24000, 28800); };
    const float middle = level(1000.0);
    CHECK(middle > 0.25f && level(100.0) < middle * 0.063f && level(10000.0) < middle * 0.063f); // 24 dB
    // One voice in the middle: what is only on the sides is gone
    CHECK(loudest(through(e, sine(1000.0, 0.3, 0.3f, 3.141592653589793)), 0, 14400) < 1e-4f);
    // Its noise comes and goes with the voice
    std::vector<float> in = sine(1000.0, 0.5);
    in.resize(static_cast<size_t>(kRate) * 2 * 4, 0.0f);
    const EffectDef noisy = effect(EffectKind::Radio, {{"noise", 1.0f}});
    const std::vector<float> out = through(noisy, in), quiet = through(noisy, std::vector<float>(48000, 0.0f));
    CHECK(loudest(quiet, 0, 24000) == 0.0f && loudest(out, 25000, 26000) > 0.01f && loudest(out, kRate * 3, kRate * 4) < 1e-4f);
    CHECK(out == through(noisy, in)); // the same every time
}

void testPitch() {
    const std::vector<float> out = through(effect(EffectKind::Pitch, {{"semitones", 12.0f}}), sine(440.0, 1.0));
    constexpr size_t kSize = 32768;
    std::vector<float> re(kSize), im(kSize, 0.0f);
    for (size_t i = 0; i < kSize; ++i) re[i] = out[(i + 9600) * 2] * static_cast<float>(0.5 - 0.5 * std::cos(6.283185307179586 * static_cast<double>(i) / kSize));
    Fft(kSize).run(re.data(), im.data());
    size_t best = 1;
    for (size_t i = 1; i < kSize / 2; ++i)
        if (std::hypot(re[i], im[i]) > std::hypot(re[best], im[best])) best = i;
    CHECK(closeTo(static_cast<double>(best) * kRate / kSize, 880.0, 5.0));

    // Back at no change it is only late, by the middle of its window: no comb is left
    const auto chain = chainOf({effect(EffectKind::Pitch, {{"semitones", 7.0f}})});
    through(*chain, noise(10007, 0.4f));
    setValue(*chain->slots[0], 0, 0.0f);
    through(*chain, noise(kRate, 0.4f, 2));
    const std::vector<float> in = noise(9600, 0.4f, 3);
    CHECK(apart(in, through(*chain, in), 1200) <= 1e-6f);
}

void testChorus() {
    // Its copy is the input 15 to 21 ms ago, the right side a quarter of a turn on
    std::vector<float> in(9600, 0.0f);
    in[0] = in[1] = 1.0f;
    const std::vector<float> out = through(effect(EffectKind::Chorus, {{"mix", 1.0f}}), in);
    const auto peakAt = [&](size_t side) {
        size_t best = 0;
        for (size_t i = 0; i < out.size() / 2; ++i)
            if (std::fabs(out[i * 2 + side]) > std::fabs(out[best * 2 + side])) best = i;
        return best;
    };
    CHECK(closeTo(static_cast<double>(peakAt(0)), 870.0, 20.0)); // 18 ms
    CHECK(closeTo(static_cast<double>(peakAt(1)), 1008.0, 20.0)); // 21 ms
}

void testStereo() {
    const std::vector<float> in = noise(4800, 0.4f);
    const std::vector<float> mono = through(effect(EffectKind::Stereo, {{"width", 0.0f}}), in);
    float most = 0.0f;
    for (size_t i = 0; i < mono.size(); i += 2) most = std::fmax(most, std::fabs(mono[i] - mono[i + 1]) + std::fabs(mono[i] - (in[i] + in[i + 1]) * 0.5f));
    CHECK(most < 1e-6f);
    std::vector<float> left = sine(200.0, 0.3); // only left: some of the low tone comes to the right ear
    for (size_t i = 1; i < left.size(); i += 2) left[i] = 0.0f;
    const std::vector<float> crossed = through(effect(EffectKind::Stereo, {{"cross", 0.5f}}), left);
    std::atomic<bool> headphones{true}; // whose directions it would blur
    ChainNeeds needs;
    needs.rate = kRate;
    needs.headphones = &headphones;
    const std::unique_ptr<Chain> chain = buildChain({effect(EffectKind::Stereo, {{"cross", 0.5f}})}, kMaxBusEffects, needs);
    (void)through(*chain, left);
    CHECK(through(*chain, left) == left);
    headphones = false;
    (void)through(*chain, left);
    CHECK(through(*chain, left) != left);
    float right = 0.0f;
    for (size_t i = 9601; i < crossed.size(); i += 2) right = std::fmax(right, std::fabs(crossed[i]));
    CHECK(right > 0.06f && right < 0.11f); // 0.3 * 0.5 / 1.5, a little less by the low-pass
}

// Values at both ends, jumping, under loud noise: nothing breaks, and it dies away
void testExtremes() {
    std::mt19937 random(11);
    const auto impulse = impulseOf(noise(3000, 1.0f, 5), 2);
    for (uint32_t kind = 0; kind < kEffectKinds; ++kind) {
        const EffectDef e = effect(static_cast<EffectKind>(kind));
        const auto chain = chainOf({e}, impulse);
        const std::span<const EffectKey> keys = effectKeys(e.kind);
        bool finite = true;
        float most = 0.0f;
        const auto run = [&](std::vector<float> block) {
            chain->process(block.data(), static_cast<uint32_t>(block.size() / 2));
            float peak = 0.0f;
            for (const float s : block) {
                finite = finite && std::isfinite(s);
                peak = std::fmax(peak, std::fabs(s));
            }
            return peak;
        };
        for (int i = 0; i < 400; ++i) {
            const uint32_t k = random() % static_cast<uint32_t>(keys.size());
            const float ends[] = {keys[k].min, keys[k].max, keys[k].initial, -1e30f, 1e30f}; // the last two are brought into the range
            setValue(*chain->slots[0], k, ends[random() % 5]);
            chain->slots[0]->on = random() % 8 != 0;
            most = std::fmax(most, run(noise(480, 4.0f, random())));
        }
        chain->slots[0]->on = true;
        for (uint32_t k = 0; k < keys.size(); ++k) setValue(*chain->slots[0], k, keys[k].initial);
        float last = 0.0f;
        for (int i = 0; i < 1000; ++i) last = run(std::vector<float>(960, 0.0f)); // 10 s
        CHECK(finite && last < 1e-3f);
        if (!finite || last >= 1e-3f) std::printf("  %s: loudest %g, after 10 s %g\n", effectName(e.kind), static_cast<double>(most), static_cast<double>(last));
    }
}

// On, off and other values come without a jump
void testMoves() {
    const std::vector<float> in = sine(200.0, 0.1, 0.5f);
    const auto steepest = [](const std::vector<float>& s) {
        float most = 0.0f;
        for (size_t i = 2; i < s.size(); ++i) most = std::fmax(most, std::fabs(s[i] - s[i - 2]));
        return most;
    };
    const float natural = steepest(in);
    const auto chain = chainOf({effect(EffectKind::Reverb, {{"wet", 0.0f}, {"dry", 0.0f}})}); // silent while it is on
    chain->slots[0]->on = false;
    CHECK(through(*chain, in) == in);
    chain->slots[0]->on = true;
    std::vector<float> out = through(*chain, in);
    CHECK(steepest(out) < natural + 0.5f / 480.0f * 1.1f && loudest(out, 490, 4800) == 0.0f && loudest(out, 100, 300) > 0.1f);
    setValue(*chain->slots[0], 4, 1.0f); // dry
    out = through(*chain, in);
    CHECK(steepest(out) < natural * 2.0f && loudest(out, 0, 100) < 0.2f && loudest(out, 4000, 4800) > 0.48f);
    chain->slots[0]->on = false;
    through(*chain, in);
    CHECK(through(*chain, in) == in); // and all the way off again
    // clear: as new
    const auto echo = chainOf({effect(EffectKind::Echo, {{"time", 0.05f}})});
    const std::vector<float> first = through(*echo, in);
    echo->clear();
    CHECK(through(*echo, in) == first);
}

void testSidechain() {
    std::atomic<float> key{0.0f};
    EffectDef e = effect(EffectKind::Compressor, {{"threshold", -20.0f}, {"attack", 0.0f}, {"release", 0.0f}});
    e.sidechain = "voice";
    const auto chain = chainOf({e}, nullptr, &key);
    const std::vector<float> in(9600, 0.5f);
    CHECK(closeTo(through(*chain, in).back(), 0.5, 1e-4) && closeTo(chain->slots[0]->gain, 1.0, 1e-4)); // its own level doesn't count
    key = 1.0f; // 20 dB over, 4:1
    CHECK(closeTo(through(*chain, in).back(), 0.5 * std::pow(10.0, -15.0 / 20.0), 1e-3) && closeTo(chain->slots[0]->gain, std::pow(10.0, -15.0 / 20.0), 1e-3));
}

void testConvolution() {
    const std::vector<float> in = noise(9000, 0.5f, 3);
    const size_t frames = in.size() / 2;
    const EffectDef wet = effect(EffectKind::Convolution, {{"wet", 1.0f}, {"dry", 0.0f}});
    for (const size_t length : {1u, 511u, 512u, 513u, 5000u})
        for (const uint32_t channels : {1u, 2u}) {
            std::vector<float> h = noise(length, 1.0f, static_cast<unsigned>(length));
            h.resize(length * channels);
            for (size_t i = 0; i < length; ++i)
                for (uint32_t c = 0; c < channels; ++c) h[i * channels + c] *= std::exp(-3.0f * static_cast<float>(i) / static_cast<float>(length));
            double energy = 0.0;
            for (uint32_t c = 0; c < channels; ++c) {
                double sum = 0.0;
                for (size_t i = 0; i < length; ++i) sum += static_cast<double>(h[i * channels + c]) * static_cast<double>(h[i * channels + c]);
                energy = std::max(energy, sum);
            }
            const std::vector<float> out = through(*chainOf({wet}, impulseOf(h, channels)), in, 137);
            float most = 0.0f;
            for (size_t n = 0; n < frames; n += n < 1200 || n > frames - 600 ? 1 : 37) // each one takes `length` products
                for (uint32_t c = 0; c < 2; ++c) {
                    double sum = 0.0;
                    for (size_t k = 0; n >= 512 + k && k < length; ++k)
                        sum += static_cast<double>(h[k * channels + std::min(c, channels - 1)]) * static_cast<double>(in[(n - 512 - k) * 2 + c]);
                    most = std::fmax(most, std::fabs(out[n * 2 + c] - static_cast<float>(sum / std::sqrt(energy))));
                }
            CHECK(most < 1e-4f);
            if (most >= 1e-4f) std::printf("  %zu frames, %u channels: %g away from the direct sum\n", length, channels, static_cast<double>(most));
        }
    CHECK(apart(in, through(*chainOf({wet}, impulseOf({1.0f})), in), 512) < 1e-6f); // one 1 gives the input
    CHECK(loudest(through(*chainOf({wet}, impulseOf(std::vector<float>(800, 0.0f))), in), 0, frames) == 0.0f); // a silent recording
    const auto again = chainOf({wet}, impulseOf(noise(5000, 1.0f, 7), 2)); // cleared, it is as new
    const std::vector<float> first = through(*again, in);
    again->clear();
    CHECK(through(*again, in) == first);

    // What it costs (ROADMAP A5: spread the parts if one call takes over 1 ms on a slow machine)
    const auto chain = chainOf({wet}, impulseOf(noise(kRate * 2, 1.0f), 2));
    double worst = 0.0, all = 0.0;
    std::vector<float> block(512 * 2, 0.1f);
    for (int i = 0; i < 400; ++i) {
        const auto begin = std::chrono::steady_clock::now();
        chain->process(block.data(), 512);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        worst = std::fmax(worst, ms);
        all += ms;
    }
    std::printf("convolution with 2 s: %.3f ms for 512 frames (10.7 ms), at most %.3f\n", all / 400.0, worst);
}

// More than two channels: what is made for two ears works on the front pair as in stereo, the rest passes or gets the same as the front
void testWide() {
    const std::vector<float> in = noise(24000, 0.3f), around = noise(24000, 0.2f, 2);
    const std::shared_ptr<const Impulse> click = impulseOf({1.0f, 0.0f, 0.5f});
    for (int k = 0; k <= static_cast<int>(EffectKind::Stereo); ++k) {
        const auto kind = static_cast<EffectKind>(k);
        EffectDef e = effect(kind);
        if (kind == EffectKind::Eq) e = effect(kind, {{"eqLow", 6.0f}});
        if (kind == EffectKind::Pitch) e = effect(kind, {{"semitones", 5.0f}});
        for (const uint32_t channels : {6u, 8u}) {
            const auto run = [&](bool silent, bool same) { // what is around: nothing, the front again, or something else
                ChainNeeds needs;
                needs.rate = kRate;
                needs.channels = channels;
                needs.impulse = [&](const ClipRef&) { return click; };
                const std::unique_ptr<Chain> chain = buildChain({e}, 1, needs);
                std::vector<float> wide(in.size() / 2 * channels);
                for (size_t f = 0; f < in.size() / 2; ++f)
                    for (size_t c = 0; c < channels; ++c) wide[f * channels + c] = c < 2 ? in[f * 2 + c] : silent ? 0.0f : same ? in[f * 2 + c % 2] : around[f * 2 + c % 2];
                for (uint32_t f = 0; f < 24000; f += 480) chain->process(wide.data() + static_cast<size_t>(f) * channels, 480);
                return wide;
            };
            const std::vector<float> stereo = through(*chainOf({e}, click), in), alone = run(true, false), full = run(false, true), other = run(false, false);
            const bool all = kind == EffectKind::Eq || kind == EffectKind::Compressor || kind == EffectKind::Limiter || kind == EffectKind::Distortion || kind == EffectKind::Tremolo;
            bool front = true, rest = true, finite = true;
            for (size_t f = 0; f < 24000; ++f)
                for (size_t c = 0; c < channels; ++c) {
                    finite = finite && std::isfinite(other[f * channels + c]);
                    if (kind == EffectKind::Radio) continue; // each channel by itself
                    if (c < 2) front = front && alone[f * channels + c] == stereo[f * 2 + c];
                    else if (all) rest = rest && alone[f * channels + c] == 0.0f && full[f * channels + c] == full[f * channels + c % 2];
                    else if (kind != EffectKind::Reverb) rest = rest && other[f * channels + c] == around[f * 2 + c % 2];
                    else if (c < kSurrounds) rest = rest && alone[f * channels + c] == 0.0f;
                }
            CHECK(front && rest && finite);
            if (!(front && rest && finite)) std::printf("  effect %d, %u channels\n", k, channels);
        }
    }
    // The limiter hears every channel
    ChainNeeds needs;
    needs.channels = 6;
    const std::unique_ptr<Chain> limiter = buildChain({effect(EffectKind::Limiter, {{"ceiling", -6.0f}})}, 1, needs);
    std::vector<float> loud(4800 * 6);
    for (size_t f = 0; f < 4800; ++f) loud[f * 6] = 0.25f, loud[f * 6 + 5] = 1.0f;
    for (uint32_t f = 0; f < 4800; f += 480) limiter->process(loud.data() + static_cast<size_t>(f) * 6, 480);
    CHECK(closeTo(loud[4799 * 6 + 5], 0.501f, 0.002f) && closeTo(loud[4799 * 6], 0.125f, 0.002f));
}

} // namespace

void effectTests() {
    testTable();
    testNeutral();
    testOrder();
    testDistortion();
    testTremolo();
    testRadio();
    testFilter();
    testGate();
    testCrusher();
    testPhaser();
    testChoices();
    testParametric();
    testMultiband();
    testPitch();
    testChorus();
    testStereo();
    testExtremes();
    testMoves();
    testSidechain();
    testConvolution();
    testWide();
}
