// Sounds without a file, by themselves (src/SynthVoice.h, src/SynthDefs.h).
#include "../src/SynthDefs.h"
#include "../src/SynthVoice.h"
#include "TestKit.h"

#include "mkaudio/Loudness.h"
#include "mkaudio/Synth.h"

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

constexpr uint32_t kRate = 48000;
constexpr SynthKind kAll[] = {SynthKind::Wind, SynthKind::Engine, SynthKind::Ui};

void put(SynthDef& def, const char* key, float value) {
    const uint32_t i = synthKeyNamed(def.kind, key);
    CHECK(i < kSynthValues);
    if (i < kSynthValues) def.values[i] = value;
}
SynthDef with(SynthKind kind, std::initializer_list<std::pair<const char*, float>> values) {
    SynthDef def = defaultSynth(kind);
    for (const auto& [key, value] : values) put(def, key, value);
    return def;
}
float peakOf(const std::vector<float>& s) {
    float peak = 0.0f;
    for (const float x : s) peak = std::fmax(peak, std::fabs(x));
    return peak;
}
float stepOf(const std::vector<float>& s) { // the largest jump between two samples
    float most = 0.0f;
    for (size_t i = 1; i < s.size(); ++i) most = std::fmax(most, std::fabs(s[i] - s[i - 1]));
    return most;
}
// Strength of one frequency over a stretch of the sound, with a Hann window: 1 for a sine of 1
double toneAt(const std::vector<float>& s, size_t from, size_t count, double hz, double rate = kRate) {
    double re = 0.0, im = 0.0, sum = 0.0;
    for (size_t i = 0; i < count && from + i < s.size(); ++i) {
        const double w = 0.5 - 0.5 * std::cos(6.283185307179586 * static_cast<double>(i) / static_cast<double>(count)), a = 6.283185307179586 * hz * static_cast<double>(i) / rate;
        re += w * static_cast<double>(s[from + i]) * std::cos(a);
        im += w * static_cast<double>(s[from + i]) * std::sin(a);
        sum += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / sum;
}

// Samples in blocks of one size. `turn` changes values before the block that begins at a frame
template <class Turn>
std::vector<float> inBlocks(const SynthDef& def, uint32_t block, uint32_t frames, Turn&& turn) {
    Synth synth;
    synth.start(def, 7, kRate, true);
    std::vector<float> out(frames);
    uint32_t at = 0;
    while (at < frames) {
        const uint32_t until = std::min(frames, at / 9600 * 9600 + 9600); // the values change every 9600 frames, whatever the blocks are
        if (at % 9600 == 0) turn(synth, at / 9600);
        const uint32_t got = synth.render(out.data() + at, std::min(block, until - at));
        if (got == 0) break;
        at += got;
    }
    out.resize(at);
    return out;
}

void testRepeats() {
    for (const SynthKind kind : kAll) {
        const SynthDef def = with(kind, {});
        const std::vector<float> a = renderSynth(def, 3, 1.0f, kRate), b = renderSynth(def, 3, 1.0f, kRate), c = renderSynth(def, 4, 1.0f, kRate);
        CHECK(!a.empty() && a == b);
        CHECK((a == c) == (kind == SynthKind::Ui)); // a plain tone has nothing random
        CHECK(peakOf(a) > 0.05f);
    }
    SynthDef click = with(SynthKind::Ui, {{"click", 1.0f}});
    CHECK(renderSynth(click, 3, 0.0f, kRate) != renderSynth(click, 4, 0.0f, kRate));
    put(click, "click", 0.0f);
    put(click, "shape", static_cast<float>(SynthShape::Noise));
    CHECK(renderSynth(click, 3, 0.0f, kRate) != renderSynth(click, 4, 0.0f, kRate));
}

void testBlocks() {
    for (const SynthKind kind : kAll) {
        SynthDef def = defaultSynth(kind);
        if (kind == SynthKind::Ui) {
            put(def, "length", 1.0f);
            put(def, "decay", 1.0f);
        }
        const uint32_t key = synthKeyNamed(kind, kind == SynthKind::Wind ? "tone" : kind == SynthKind::Engine ? "rpm" : "freq");
        const auto still = [](Synth&, uint32_t) {};
        const auto moving = [&](Synth& s, uint32_t n) { s.set(key, 400.0f + 350.0f * static_cast<float>(n % 5)); };
        const std::vector<float> a = inBlocks(def, 480, 96000, still), b = inBlocks(def, 480, 96000, moving);
        CHECK(a.size() == (kind == SynthKind::Ui ? 48000u : 96000u) && a != b);
        for (const uint32_t block : {1u, 64u, 441u, 5000u}) {
            CHECK(inBlocks(def, block, 96000, still) == a);
            CHECK(inBlocks(def, block, 96000, moving) == b);
        }
    }
}

void testLimits() {
    std::srand(11);
    const auto fine = [](const SynthDef& def, uint32_t rate) {
        const std::vector<float> s = renderSynth(def, 5, 0.3f, rate);
        return std::all_of(s.begin(), s.end(), [](float x) { return std::isfinite(x) && std::fabs(x) <= 4.0f; });
    };
    for (const SynthKind kind : kAll) {
        const std::span<const SynthKey> keys = synthKeys(kind);
        for (const uint32_t rate : {8000u, 44100u, 48000u, 96000u})
            for (size_t i = 0; i < keys.size(); ++i)
                for (const float value : {keys[i].min, keys[i].max, -1e9f, 1e9f, std::nanf("")}) {
                    SynthDef def = defaultSynth(kind);
                    def.values[i] = value;
                    CHECK(fine(def, rate));
                }
        SynthDef low = defaultSynth(kind), high = low;
        for (size_t i = 0; i < keys.size(); ++i) {
            low.values[i] = keys[i].min;
            high.values[i] = keys[i].max;
        }
        CHECK(fine(low, kRate) && fine(high, kRate));
        bool all = true;
        for (int n = 0; n < 200; ++n) {
            SynthDef def = defaultSynth(kind);
            for (size_t i = 0; i < keys.size(); ++i) def.values[i] = keys[i].min + (keys[i].max - keys[i].min) * static_cast<float>(std::rand()) / static_cast<float>(RAND_MAX);
            all = all && fine(def, n % 2 ? 44100 : kRate);
        }
        CHECK(all);
        // Values that jump about while it plays
        Synth synth;
        synth.start(defaultSynth(kind), 9, kRate, true);
        std::vector<float> block(100);
        bool good = true;
        for (int n = 0; n < 500; ++n) {
            for (uint32_t i = 0; i < keys.size(); ++i) synth.set(i, n % 2 ? keys[i].min : keys[i].max);
            const uint32_t got = synth.render(block.data(), 100);
            good = good && std::all_of(block.begin(), block.begin() + got, [](float x) { return std::isfinite(x) && std::fabs(x) <= 4.0f; });
        }
        CHECK(good);
    }
}

void testEngine() {
    for (const float rpm : {800.0f, 3000.0f, 6000.0f}) {
        const std::vector<float> s = renderSynth(with(SynthKind::Engine, {{"rpm", rpm}, {"noise", 0.0f}}), 1, 3.0f, kRate);
        const double firing = static_cast<double>(rpm) / 60.0 * 2.0; // four cylinders
        const double there = toneAt(s, 24000, 96000, firing);
        CHECK(there > 0.02);
        for (double hz = firing / 4.0; hz < firing * 12.0; hz += firing / 4.0)
            if (std::fabs(hz - firing) > 1.0) CHECK(toneAt(s, 24000, 96000, hz) < there);
        CHECK(toneAt(s, 24000, 96000, firing * 1.01) < there && toneAt(s, 24000, 96000, firing * 0.99) < there);
    }
    // Nothing near half the rate, where the harmonics of a fast engine with many cylinders would fold back
    const std::vector<float> fast = renderSynth(with(SynthKind::Engine, {{"rpm", 20000.0f}, {"cylinders", 16.0f}, {"load", 0.0f}, {"rough", 0.0f}, {"noise", 0.0f}}), 1, 1.0f, kRate); // so quiet that nothing is limited, which adds harmonics
    double all = 0.0, high = 0.0;
    for (const float x : fast) all += static_cast<double>(x * x) / static_cast<double>(fast.size());
    for (double hz = 21650.0; hz < 24000.0; hz += 23.0) {
        const double a = toneAt(fast, 9600, 9600, hz);
        high += a * a * 0.5;
    }
    CHECK(all > 0.0 && high < all * 1e-6);
    // Revving up and down has no steps
    Synth synth;
    synth.start(with(SynthKind::Engine, {{"rpm", 0.0f}, {"noise", 0.0f}}), 1, kRate, true);
    std::vector<float> sweep(4 * kRate);
    for (uint32_t i = 0; i < 400; ++i) {
        synth.set(synthKeyNamed(SynthKind::Engine, "rpm"), i < 200 ? 35.0f * static_cast<float>(i) : 35.0f * static_cast<float>(400 - i));
        synth.render(sweep.data() + i * 480, 480);
    }
    CHECK(peakOf(sweep) > 0.1f && stepOf(sweep) < 0.1f);
    CHECK(peakOf(renderSynth(with(SynthKind::Engine, {{"rpm", 0.0f}}), 1, 1.0f, kRate)) < 1e-6f);
}

void testWind() {
    const auto centre = [](float tone) { // the middle of the spectrum, by third octaves
        const std::vector<float> s = renderSynth(with(SynthKind::Wind, {{"tone", tone}, {"gust", 0.0f}}), 1, 4.0f, kRate);
        double sum = 0.0, by = 0.0;
        for (double hz = 40.0; hz < 16000.0; hz *= 1.26)
            for (int k = 0; k < 12; ++k) { // noise: several points of each
                const double at = hz * (1.0 + 0.02 * k), a = toneAt(s, 9600, 48000, at);
                sum += a * a * hz;
                by += a * a * hz * std::log2(at);
            }
        return by / sum;
    };
    const double low = centre(200.0f), mid = centre(800.0f), high = centre(3200.0f);
    CHECK(low + 0.5 < mid && mid + 0.5 < high);
    CHECK(peakOf(renderSynth(with(SynthKind::Wind, {{"strength", 0.0f}, {"howl", 1.0f}}), 1, 1.0f, kRate)) < 1e-6f);
    double mean = 0.0;
    const std::vector<float> s = renderSynth(defaultSynth(SynthKind::Wind), 1, 8.0f, kRate);
    for (const float x : s) mean += static_cast<double>(x) / static_cast<double>(s.size());
    CHECK(std::fabs(mean) < 0.01);
    // Gusts move the level
    const std::vector<float> gusty = renderSynth(with(SynthKind::Wind, {{"gust", 1.0f}, {"gustRate", 1.0f}}), 1, 8.0f, kRate);
    float least = 10.0f, most = 0.0f;
    for (size_t at = 48000; at + 12000 <= gusty.size(); at += 12000) {
        float sum = 0.0f;
        for (size_t i = 0; i < 12000; ++i) sum += gusty[at + i] * gusty[at + i];
        least = std::fmin(least, sum);
        most = std::fmax(most, sum);
    }
    CHECK(most > least * 2.0f);
}

void testUi() {
    for (const float shape : {0.0f, 1.0f, 2.0f, 3.0f}) {
        const std::vector<float> s = renderSynth(with(SynthKind::Ui, {{"shape", shape}, {"length", 0.2f}, {"decay", 5.0f}}), 1, 0.0f, kRate);
        CHECK(s.size() == 9600 && std::fabs(s.back()) < 0.001f && peakOf(s) > 0.2f);
    }
    const std::vector<float> slide = renderSynth(with(SynthKind::Ui, {{"freq", 500.0f}, {"to", 2000.0f}, {"length", 1.0f}, {"decay", 5.0f}}), 1, 0.0f, kRate);
    CHECK(closeTo(hzOf(slide, 0.0, 0.03), 500.0, 25.0) && closeTo(hzOf(slide, 0.96, 0.99), 2000.0, 100.0));
    CHECK(closeTo(hzOf(slide, 0.48, 0.52), 1000.0, 40.0)); // even in ratios
    // The edges of a square hold no tones over half the rate: 7 kHz has a harmonic at 21 kHz, the next one would fold back to 13 kHz
    const std::vector<float> square = renderSynth(with(SynthKind::Ui, {{"shape", 2.0f}, {"freq", 7000.0f}, {"length", 1.0f}, {"decay", 5.0f}, {"bright", 1.0f}}), 1, 0.0f, kRate);
    CHECK(toneAt(square, 4800, 38400, 13000.0) < toneAt(square, 4800, 38400, 7000.0) * 0.05);
    // It is 60 dB down after `decay`
    const std::vector<float> s = renderSynth(with(SynthKind::Ui, {{"length", 0.3f}, {"decay", 0.1f}, {"attack", 0.0f}}), 1, 0.0f, kRate);
    CHECK(mkaudio::Synth::kStep == 64 && ::peakOf(s, 0.1, 0.12) < 0.002f && ::peakOf(s, 0.045, 0.055) > 0.01f);
}

void testLevels() {
    for (const SynthKind kind : {SynthKind::Wind, SynthKind::Engine}) {
        const std::vector<float> s = renderSynth(defaultSynth(kind), 1, 12.0f, kRate);
        LoudnessMeter meter(kRate);
        meter.process(s.data(), s.size(), 1);
        const LoudnessInfo info = meter.info();
        CHECK(closeTo(info.integrated, -20.0, 4.0)); // the levels in Synth.cpp are calculated, not measured. Once they are, 1 is enough
        if (!closeTo(info.integrated, -20.0, 1.0)) std::printf("  %s: %.2f LUFS, change its level in src/Synth.cpp\n", synthName(kind), static_cast<double>(info.integrated));
    }
    CHECK(closeTo(peakOf(renderSynth(defaultSynth(SynthKind::Ui), 1, 0.0f, kRate)), 0.5, 0.06)); // -6 dB
}

void testLength() {
    Synth synth;
    std::vector<float> out(kRate);
    synth.start(defaultSynth(SynthKind::Wind), 1, kRate, true);
    CHECK(synth.length() == 0 && synth.render(out.data(), kRate) == kRate);
    synth.start(with(SynthKind::Engine, {{"length", 0.33333f}}), 1, kRate, false);
    CHECK(synth.length() == 16000);
    CHECK(synth.render(out.data(), 15999) == 15999 && synth.render(out.data(), 5) == 1 && synth.render(out.data(), 5) == 0);
    synth.restart();
    CHECK(synth.render(out.data(), kRate) == 16000 && std::fabs(out[0]) < 1e-6f && std::fabs(out[15999]) < 1e-6f);
    CHECK(::peakOf(out, 0.1, 0.2) > 0.05f);
    // To go on where it would be is the same as to have played
    const std::vector<float> whole = renderSynth(with(SynthKind::Ui, {{"length", 0.5f}, {"decay", 1.0f}, {"click", 0.5f}}), 6, 0.0f, kRate);
    synth.start(with(SynthKind::Ui, {{"length", 0.5f}, {"decay", 1.0f}, {"click", 0.5f}}), 6, kRate, false);
    synth.skip(1001);
    CHECK(synth.render(out.data(), 2000) == 2000 && std::equal(out.begin(), out.begin() + 2000, whole.begin() + 1001));
    synth.skip(1u << 30);
    CHECK(synth.render(out.data(), 1) == 0);
    synth.seek(1001);
    CHECK(synth.render(out.data(), 2000) == 2000 && std::equal(out.begin(), out.begin() + 2000, whole.begin() + 1001));
    // Wind and engines aren't made up to there, but they end where they should, and quietly
    for (const SynthKind kind : {SynthKind::Wind, SynthKind::Engine})
        for (const uint32_t left : {4800u, 4801u, 1u, 0u}) {
            const SynthDef def = with(kind, {{"length", 60.0f}});
            synth.start(def, 1, kRate, false);
            const uint64_t length = synth.length();
            synth.seek(length - left);
            CHECK(length == 60u * kRate && synth.render(out.data(), kRate) == left);
            if (left < 100) continue;
            CHECK(std::fabs(out[left - 1]) < 1e-6f && ::peakOf({out.begin(), out.begin() + left}, 0.0, 0.03) > 0.02f);
            synth.seek(0); // the same again
            const std::vector<float> again = renderSynth(def, 1, 0.0f, kRate);
            CHECK(synth.render(out.data(), 9600) == 9600 && std::equal(out.begin(), out.begin() + 9600, again.begin()));
        }
    // Keys no curve may turn stay
    synth.start(defaultSynth(SynthKind::Engine), 1, kRate, true);
    const std::vector<float> plain = renderSynth(defaultSynth(SynthKind::Engine), 1, 1.0f, kRate);
    synth.set(synthKeyNamed(SynthKind::Engine, "cylinders"), 8.0f);
    synth.set(99, 1.0f);
    CHECK(synth.render(out.data(), kRate) == kRate && out == plain);
}

void testLines() {
    for (const SynthKind kind : kAll) {
        SynthKind back = SynthKind::Wind;
        CHECK(synthNamed(synthName(kind), back) && back == kind);
        const std::span<const SynthKey> keys = synthKeys(kind);
        CHECK(!keys.empty() && keys.size() <= kSynthValues);
        for (const SynthKey& key : keys) CHECK(key.min <= key.def && key.def <= key.max && key.min < key.max);
        // Every key goes round
        SynthDef def = defaultSynth(kind), read;
        def.seed = 4000000000u;
        for (size_t i = 0; i < keys.size(); ++i) def.values[i] = i == 0 && kind == SynthKind::Ui ? 2.0f : keys[i].min + (keys[i].max - keys[i].min) * 0.37f;
        std::string text;
        writeSynthValues(text, "a", def, nullptr);
        CHECK(static_cast<size_t>(std::count(text.begin(), text.end(), '\n')) == keys.size() + 1);
        CHECK(readSynthKind(synthKindText(def), read) && sameSynthKind(def, read));
        for (size_t at = 0; at < text.size();) {
            const size_t end = text.find('\n', at), space = text.find(' ', at);
            CHECK(setSynthValue(read, text.substr(at + 2, space - at - 2), text.substr(space + 1, end - space - 1)) == 1);
            at = end + 1;
        }
        CHECK(read.seed == def.seed && std::equal(def.values, def.values + kSynthValues, read.values));
        text.clear();
        writeSynthValues(text, "a", def, &read);
        CHECK(text.empty());
        writeSynthValues(text, "a", defaultSynth(kind), nullptr);
        CHECK(text.empty());
    }
    SynthDef s = defaultSynth(SynthKind::Ui);
    CHECK(setSynthValue(s, "shape", "square") == 1 && s.values[0] == 2.0f && setSynthValue(s, "shape", "round") == 0 && setSynthValue(s, "shape", "2") == 0);
    CHECK(setSynthValue(s, "rpm", "3") == -1 && setSynthValue(s, "freq", "high") == 0 && setSynthValue(s, "freq", "nan") == 0 && setSynthValue(s, "seed", "-1") == 0);
    std::string text;
    writeSynthValues(text, "blip", s, nullptr);
    CHECK(text == "blip.shape square\n");
    // Back to the default although the preset has something else
    text.clear();
    writeSynthValues(text, "blip", defaultSynth(SynthKind::Ui), &s);
    CHECK(text == "blip.shape sine\n");
    // A kind of a newer version is kept
    SynthDef newer;
    CHECK(!readSynthKind("", newer) && readSynthKind("wind2", newer) && synthKindText(newer) == "wind2" && !sameSynthKind(newer, defaultSynth(SynthKind::Wind)));
    CHECK(setSynthValue(newer, "tone", "300") == 1 && setSynthValue(newer, "leaves", "many small") == 1 && setSynthValue(newer, "tone", "400") == 1);
    text.clear();
    writeSynthValues(text, "a", newer, nullptr);
    CHECK(text == "a.tone 400\na.leaves many small\n");
    CHECK(peakOf(renderSynth(newer, 1, 1.0f, kRate)) == 0.0f && synthOutOfRange(newer).empty());
    // For the check
    SynthDef wind = defaultSynth(SynthKind::Wind);
    CHECK(synthOutOfRange(wind).empty());
    put(wind, "tone", 9000.0f);
    CHECK(synthOutOfRange(wind) == std::vector<std::string>{"tone 9000 (50 to 5000)"} && synthValue(wind, "tone") == 5000.0f);
    CHECK(synthCurves(wind, "tone") && !synthCurves(wind, "length") && !synthCurves(wind, "seed") && !synthCurves(wind, "rpm"));
    const std::vector<CurveDef> curves = {{"storm", "air.tone", {}}, {"speed", "air.tone", {}}, {"storm", "air.gust", {}}, {"storm", "far.tone", {}}};
    CHECK(synthTwoCurves(curves, "air", wind) == std::vector<std::string>{"air.tone"} && synthTwoCurves(curves, "far", wind).empty());
}

} // namespace

void synthTests() {
    testRepeats();
    testBlocks();
    testLimits();
    testEngine();
    testWind();
    testUi();
    testLevels();
    testLength();
    testLines();
}
