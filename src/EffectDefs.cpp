#include "EffectDefs.h"

#include "EventText.h"
#include "mkaudio/Events.h"

#include <algorithm>
#include <iterator>

namespace mkaudio {
namespace {

const char* const kNames[] = {"eq", "compressor", "echo", "reverb", "limiter", "distortion", "chorus", "flanger", "pitch", "tremolo", "radio", "convolution", "stereo", "filter", "gate", "phaser", "crusher", "parametric", "multiband"};
static_assert(std::size(kNames) == kEffectKinds);

// The one table of effect values: the file, checkEvents, the mixer, the tool, snapshots and curves go by it. The order is that of EffectDef::values
constexpr EffectKey kEq[] = { // as Equalizer::process takes them
    {"highpass", 0.0f, 20000.0f, 0.0f, true, "Hz"},
    {"eqLow", -24.0f, 24.0f, 0.0f, false, "dB"},
    {"eqLowHz", 20.0f, 20000.0f, 200.0f, true, "Hz"},
    {"eqMid", -24.0f, 24.0f, 0.0f, false, "dB"},
    {"eqMidHz", 20.0f, 20000.0f, 1000.0f, true, "Hz"},
    {"eqHigh", -24.0f, 24.0f, 0.0f, false, "dB"},
    {"eqHighHz", 20.0f, 20000.0f, 5000.0f, true, "Hz"},
};
constexpr EffectKey kCompressor[] = {
    {"threshold", -80.0f, 0.0f, -18.0f, false, "dB"},
    {"ratio", 1.0f, 50.0f, 4.0f, true, ":1"},
    {"attack", 0.0f, 1.0f, 0.01f, true, "s"},
    {"release", 0.0f, 5.0f, 0.2f, true, "s"},
    {"makeup", -24.0f, 24.0f, 0.0f, false, "dB"},
};
constexpr EffectKey kEcho[] = {
    {"time", 0.001f, 2.0f, 0.3f, true, "s"},
    {"feedback", 0.0f, 0.95f, 0.35f, false, ""},
    {"mix", 0.0f, 1.0f, 0.3f, false, ""},
};
constexpr EffectKey kReverb[] = {
    {"room", 0.0f, 1.0f, 0.5f, false, ""},
    {"damp", 0.0f, 1.0f, 0.5f, false, ""},
    {"width", 0.0f, 1.0f, 1.0f, false, ""},
    {"wet", 0.0f, 1.0f, 0.3f, false, ""},
    {"dry", 0.0f, 1.0f, 1.0f, false, ""},
};
constexpr EffectKey kFilter[] = {
    {"type", 0.0f, 4.0f, 0.0f, false, "", "lowpass highpass bandpass notch peak"},
    {"cutoff", 20.0f, 20000.0f, 1000.0f, true, "Hz"},
    {"q", 0.1f, 20.0f, 0.71f, true, ""},
    {"gain", -24.0f, 24.0f, 0.0f, false, "dB"}, // of a peak
};
constexpr EffectKey kGate[] = {
    {"threshold", -80.0f, 0.0f, -40.0f, false, "dB"},
    {"range", -80.0f, 0.0f, -80.0f, false, "dB"},
    {"attack", 0.0f, 0.5f, 0.002f, true, "s"},
    {"hold", 0.0f, 2.0f, 0.05f, true, "s"},
    {"release", 0.0f, 5.0f, 0.15f, true, "s"},
};
constexpr EffectKey kPhaser[] = {
    {"rate", 0.01f, 20.0f, 0.4f, true, "Hz"},
    {"depth", 0.0f, 1.0f, 0.8f, false, ""},
    {"feedback", -0.95f, 0.95f, 0.4f, false, ""},
    {"mix", 0.0f, 1.0f, 0.5f, false, ""},
};
constexpr EffectKey kCrusher[] = {
    {"bits", 1.0f, 16.0f, 8.0f, false, ""},
    {"sampleRate", 100.0f, 48000.0f, 11025.0f, true, "Hz"},
    {"mix", 0.0f, 1.0f, 1.0f, false, ""},
};
constexpr EffectKey kParametric[] = { // pitch, gain, width of each band
    {"freq1", 20.0f, 20000.0f, 100.0f, true, "Hz"}, {"gain1", -24.0f, 24.0f, 0.0f, false, "dB"}, {"q1", 0.1f, 20.0f, 1.0f, true, ""},
    {"freq2", 20.0f, 20000.0f, 500.0f, true, "Hz"}, {"gain2", -24.0f, 24.0f, 0.0f, false, "dB"}, {"q2", 0.1f, 20.0f, 1.0f, true, ""},
    {"freq3", 20.0f, 20000.0f, 2000.0f, true, "Hz"}, {"gain3", -24.0f, 24.0f, 0.0f, false, "dB"}, {"q3", 0.1f, 20.0f, 1.0f, true, ""},
    {"freq4", 20.0f, 20000.0f, 8000.0f, true, "Hz"}, {"gain4", -24.0f, 24.0f, 0.0f, false, "dB"}, {"q4", 0.1f, 20.0f, 1.0f, true, ""},
};
constexpr EffectKey kMultiband[] = {
    {"lowSplit", 40.0f, 1000.0f, 200.0f, true, "Hz"},
    {"highSplit", 1000.0f, 12000.0f, 2500.0f, true, "Hz"},
    {"lowThreshold", -80.0f, 0.0f, -18.0f, false, "dB"},
    {"midThreshold", -80.0f, 0.0f, -18.0f, false, "dB"},
    {"highThreshold", -80.0f, 0.0f, -18.0f, false, "dB"},
    {"ratio", 1.0f, 50.0f, 3.0f, true, ":1"},
    {"attack", 0.0f, 1.0f, 0.01f, true, "s"},
    {"release", 0.0f, 5.0f, 0.15f, true, "s"},
    {"lowGain", -24.0f, 24.0f, 0.0f, false, "dB"},
    {"midGain", -24.0f, 24.0f, 0.0f, false, "dB"},
    {"highGain", -24.0f, 24.0f, 0.0f, false, "dB"},
};
constexpr EffectKey kLimiter[] = {{"ceiling", -60.0f, 0.0f, -1.0f, false, "dB"}};
constexpr EffectKey kDistortion[] = {
    {"drive", 0.0f, 60.0f, 12.0f, false, "dB"},
    {"tone", 100.0f, 20000.0f, 8000.0f, true, "Hz"},
    {"mix", 0.0f, 1.0f, 1.0f, false, ""},
};
constexpr EffectKey kChorus[] = {
    {"rate", 0.01f, 20.0f, 0.8f, true, "Hz"},
    {"depth", 0.0f, 30.0f, 6.0f, false, "ms"},
    {"mix", 0.0f, 1.0f, 0.5f, false, ""},
};
constexpr EffectKey kFlanger[] = {
    {"rate", 0.01f, 20.0f, 0.3f, true, "Hz"},
    {"depth", 0.0f, 10.0f, 3.0f, false, "ms"},
    {"feedback", -0.95f, 0.95f, 0.5f, false, ""},
    {"mix", 0.0f, 1.0f, 0.5f, false, ""},
};
constexpr EffectKey kPitch[] = {
    {"semitones", -24.0f, 24.0f, 0.0f, false, "semitones"},
    {"mix", 0.0f, 1.0f, 1.0f, false, ""},
};
constexpr EffectKey kTremolo[] = {
    {"rate", 0.01f, 40.0f, 5.0f, true, "Hz"},
    {"depth", 0.0f, 1.0f, 0.5f, false, ""},
};
constexpr EffectKey kRadio[] = {
    {"low", 20.0f, 5000.0f, 300.0f, true, "Hz"},
    {"high", 200.0f, 20000.0f, 3400.0f, true, "Hz"},
    {"drive", 0.0f, 60.0f, 12.0f, false, "dB"},
    {"noise", 0.0f, 1.0f, 0.02f, false, ""},
    {"mix", 0.0f, 1.0f, 1.0f, false, ""},
};
constexpr EffectKey kConvolution[] = {
    {"wet", 0.0f, 1.0f, 0.3f, false, ""},
    {"dry", 0.0f, 1.0f, 1.0f, false, ""},
    {"gain", -24.0f, 24.0f, 0.0f, false, "dB"},
};
constexpr EffectKey kStereo[] = {
    {"width", 0.0f, 2.0f, 1.0f, false, ""},
    {"cross", 0.0f, 1.0f, 0.0f, false, ""},
};

// The first kBusEffectKeys are in the order a mixbus is written in
const BusKey kBusKeys[] = {
    {{"highpass", 0.0f, 20000.0f, 0.0f, true, "Hz"}, &BusDef::highpass},
    {{"eqLow", -24.0f, 24.0f, 0.0f, false, "dB"}, &BusDef::eqLow},
    {{"eqLowHz", 20.0f, 20000.0f, 200.0f, true, "Hz"}, &BusDef::eqLowHz},
    {{"eqMid", -24.0f, 24.0f, 0.0f, false, "dB"}, &BusDef::eqMid},
    {{"eqMidHz", 20.0f, 20000.0f, 1000.0f, true, "Hz"}, &BusDef::eqMidHz},
    {{"eqHigh", -24.0f, 24.0f, 0.0f, false, "dB"}, &BusDef::eqHigh},
    {{"eqHighHz", 20.0f, 20000.0f, 5000.0f, true, "Hz"}, &BusDef::eqHighHz},
    {{"compThreshold", -80.0f, 0.0f, -18.0f, false, "dB"}, &BusDef::compThreshold},
    {{"compRatio", 1.0f, 50.0f, 4.0f, true, ":1"}, &BusDef::compRatio},
    {{"compAttack", 0.0f, 1.0f, 0.01f, true, "s"}, &BusDef::compAttack},
    {{"compRelease", 0.0f, 5.0f, 0.2f, true, "s"}, &BusDef::compRelease},
    {{"compMakeup", -24.0f, 24.0f, 0.0f, false, "dB"}, &BusDef::compMakeup},
    {{"echoTime", 0.0f, 2.0f, 0.0f, true, "s"}, &BusDef::echoTime},
    {{"echoFeedback", 0.0f, 0.95f, 0.35f, false, ""}, &BusDef::echoFeedback},
    {{"echoMix", 0.0f, 1.0f, 0.3f, false, ""}, &BusDef::echoMix},
    {{"ceiling", -60.0f, 0.0f, -1.0f, false, "dB"}, &BusDef::ceiling},
    {{"duckVolume", 0.0f, 1.0f, 0.4f, false, ""}, &BusDef::duckVolume},
    {{"duckAttack", 0.0f, 5.0f, 0.08f, true, "s"}, &BusDef::duckAttack},
    {{"duckRelease", 0.0f, 10.0f, 0.6f, true, "s"}, &BusDef::duckRelease},
    {{"hdrWindow", 0.0f, 100.0f, 0.0f, false, "dB"}, &BusDef::hdrWindow},
    {{"hdrRelease", 0.0f, 10.0f, 0.5f, true, "s"}, &BusDef::hdrRelease},
    {{"sub", 0.0f, 1.0f, 0.0f, false, ""}, &BusDef::sub},
};

} // namespace

std::span<const EffectKey> effectKeys(EffectKind kind) {
    switch (kind) {
    case EffectKind::Eq: return kEq;
    case EffectKind::Compressor: return kCompressor;
    case EffectKind::Echo: return kEcho;
    case EffectKind::Reverb: return kReverb;
    case EffectKind::Limiter: return kLimiter;
    case EffectKind::Distortion: return kDistortion;
    case EffectKind::Chorus: return kChorus;
    case EffectKind::Flanger: return kFlanger;
    case EffectKind::Pitch: return kPitch;
    case EffectKind::Tremolo: return kTremolo;
    case EffectKind::Radio: return kRadio;
    case EffectKind::Convolution: return kConvolution;
    case EffectKind::Stereo: return kStereo;
    case EffectKind::Filter: return kFilter;
    case EffectKind::Gate: return kGate;
    case EffectKind::Phaser: return kPhaser;
    case EffectKind::Crusher: return kCrusher;
    case EffectKind::Parametric: return kParametric;
    case EffectKind::Multiband: return kMultiband;
    }
    return {};
}

std::span<const BusKey> busKeys() { return kBusKeys; }

EffectDef defaultEffect(EffectKind kind) {
    EffectDef e;
    e.kind = kind;
    const std::span<const EffectKey> keys = effectKeys(kind);
    for (size_t i = 0; i < keys.size(); ++i) e.values[i] = keys[i].initial;
    return e;
}

const char* effectName(EffectKind k) { return static_cast<size_t>(k) < kEffectKinds ? kNames[static_cast<size_t>(k)] : ""; }

bool effectNamed(std::string_view name, EffectKind& out) {
    for (uint32_t i = 0; i < kEffectKinds; ++i)
        if (name == kNames[i]) {
            out = static_cast<EffectKind>(i);
            return true;
        }
    return false;
}

uint32_t effectKeyNamed(EffectKind kind, std::string_view name) {
    const std::span<const EffectKey> keys = effectKeys(kind);
    for (size_t i = 0; i < keys.size(); ++i)
        if (name == keys[i].name) return static_cast<uint32_t>(i);
    return kNoKey;
}

const BusKey* busKeyNamed(std::string_view name) {
    for (const BusKey& k : kBusKeys)
        if (name == k.key.name) return &k;
    return nullptr;
}

std::string choiceName(const EffectKey& key, float value) {
    const std::vector<std::string> names = splitWords(key.choices);
    const long n = std::lround(clampTo(key, value));
    return names[std::min(static_cast<size_t>(std::max(n, 0l)), names.size() - 1)];
}

float clampTo(const EffectKey& key, float value) { return value == value ? std::clamp(value, key.min, key.max) : key.initial; }

int setEffectValue(EffectDef& e, std::string_view key, const std::string& value) {
    if (key == "on") return parseBool(value, e.on);
    if (key == "sidechain" && e.kind == EffectKind::Compressor) {
        if (!value.empty() && !validName(value)) return 0;
        e.sidechain = value;
        return 1;
    }
    if (key == "ir" && e.kind == EffectKind::Convolution) {
        e.ir = {value, {}};
        return 1;
    }
    const uint32_t i = effectKeyNamed(e.kind, key);
    if (i == kNoKey) return -1;
    if (const char* choices = effectKeys(e.kind)[i].choices) { // by its name
        const std::vector<std::string> names = splitWords(choices);
        for (size_t n = 0; n < names.size(); ++n)
            if (names[n] == value) {
                e.values[i] = static_cast<float>(n);
                return 1;
            }
        return 0;
    }
    return parseFinite(value, e.values[i]);
}

void writeEffectValues(std::string& out, const EffectDef& e, const EffectDef& base) {
    eachEffectSetting(e, base, [&](std::string_view name, bool same, const auto&) {
        if (same) return;
        out += e.id + '.';
        out += name;
        std::string value;
        if (name == "on") value = e.on ? "true" : "false";
        else if (name == "sidechain") value = e.sidechain;
        else if (name == "ir") value = e.ir.name;
        else {
            const uint32_t i = effectKeyNamed(e.kind, name);
            const char* const choices = effectKeys(e.kind)[i].choices;
            value = choices ? choiceName(effectKeys(e.kind)[i], e.values[i]) : exactNumber(e.values[i]);
        }
        if (!value.empty()) out += ' ' + value;
        out += '\n';
    });
}

bool readSend(std::vector<SendDef>& sends, const std::string& value) {
    const std::vector<std::string> words = splitWords(value);
    float amount = 0.0f;
    if (words.size() != 2 || !validName(words[0]) || !parseFinite(words[1], amount)) return false;
    for (SendDef& s : sends)
        if (s.bus == words[0]) {
            s.amount = amount;
            return true;
        }
    sends.push_back({words[0], amount});
    return true;
}

std::vector<bool> sendsThatPlay(const std::vector<uint32_t>& parents, const std::vector<std::pair<uint32_t, uint32_t>>& sends) {
    std::vector<bool> plays(sends.size(), false);
    std::vector<std::vector<uint32_t>> to(parents.size());
    for (size_t i = 1; i < parents.size(); ++i) to[i].push_back(parents[i]);
    std::vector<bool> seen;
    std::vector<uint32_t> next;
    for (size_t i = 0; i < sends.size(); ++i) {
        const auto [from, target] = sends[i];
        if (from == 0) continue;
        seen.assign(parents.size(), false);
        next.assign(1, target);
        while (!next.empty() && !seen[from]) {
            const uint32_t at = next.back();
            next.pop_back();
            if (seen[at]) continue;
            seen[at] = true;
            next.insert(next.end(), to[at].begin(), to[at].end());
        }
        if (seen[from]) continue;
        plays[i] = true;
        to[from].push_back(target);
    }
    return plays;
}

void forEachImpulse(std::vector<EffectDef>& effects, const std::function<void(ClipRef&)>& visit) {
    for (EffectDef& e : effects)
        if (e.kind == EffectKind::Convolution && !e.ir.name.empty()) visit(e.ir);
}
void forEachImpulse(const std::vector<EffectDef>& effects, const std::function<void(const ClipRef&)>& visit) {
    for (const EffectDef& e : effects)
        if (e.kind == EffectKind::Convolution && !e.ir.name.empty()) visit(e.ir);
}

namespace {

template <class File, class Visit>
void eachFile(File& file, const Visit& visit) {
    for (auto* defs : {&file.presets, &file.events})
        for (auto& e : *defs) {
            forEachClip(e, visit);
            forEachImpulse(e.effects, visit);
        }
    for (auto& b : file.buses) forEachImpulse(b.effects, visit);
    for (auto& m : file.music) {
        for (auto& c : m.stems) visit(c);
        for (auto& s : m.stemItems) visit(s.clip);
    }
}

} // namespace

void forEachFile(EventFile& file, const std::function<void(ClipRef&)>& visit) { eachFile(file, visit); }
void forEachFile(const EventFile& file, const std::function<void(const ClipRef&)>& visit) { eachFile(file, visit); }

} // namespace mkaudio
