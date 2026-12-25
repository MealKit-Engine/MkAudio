#include "SynthDefs.h"

#include "EventText.h"

#include <algorithm>
#include <iterator>

namespace mkaudio {
namespace {

const char* const kKinds[] = {"wind", "engine", "ui"};
static_assert(std::size(kKinds) == kSynthKinds);
const char* const kShapes[] = {"sine", "triangle", "square", "noise"};

// The indexes are those of the enums in Synth.cpp
constexpr SynthKey kWind[] = {
    {"strength", 0.5f, 0.0f, 1.0f, true, "", false},
    {"tone", 500.0f, 50.0f, 5000.0f, true, "Hz", true},
    {"width", 0.5f, 0.0f, 1.0f, true, "", false}, // a whistle .. noise
    {"gust", 0.3f, 0.0f, 1.0f, true, "", false},
    {"gustRate", 0.2f, 0.01f, 5.0f, true, "Hz", true},
    {"howl", 0.0f, 0.0f, 1.0f, true, "", false},
    {"length", 2.0f, 0.1f, 60.0f, false, "s", true},
};
constexpr SynthKey kEngine[] = {
    {"rpm", 1000.0f, 0.0f, 20000.0f, true, "rpm", false},
    {"idle", 800.0f, 100.0f, 5000.0f, true, "rpm", true},
    {"cylinders", 4.0f, 1.0f, 16.0f, false, "", false},
    {"load", 0.5f, 0.0f, 1.0f, true, "", false},
    {"rough", 0.2f, 0.0f, 1.0f, true, "", false},
    {"noise", 0.2f, 0.0f, 1.0f, true, "", false},
    {"body", 180.0f, 40.0f, 1000.0f, true, "Hz", true},
    {"length", 2.0f, 0.1f, 60.0f, false, "s", true},
};
constexpr SynthKey kUi[] = {
    {"shape", 0.0f, 0.0f, 3.0f, false, "", false},
    {"freq", 880.0f, 20.0f, 16000.0f, true, "Hz", true},
    {"to", 0.0f, 0.0f, 16000.0f, true, "Hz", true}, // 0: stays at freq
    {"length", 0.1f, 0.005f, 5.0f, false, "s", true},
    {"attack", 0.002f, 0.0f, 5.0f, true, "s", true},
    {"decay", 0.08f, 0.001f, 5.0f, true, "s", true}, // until it is 60 dB down
    {"click", 0.0f, 0.0f, 1.0f, true, "", false},
    {"bright", 0.5f, 0.0f, 1.0f, true, "", false},
};
static_assert(std::size(kWind) <= kSynthValues && std::size(kEngine) <= kSynthValues && std::size(kUi) <= kSynthValues);

std::string valueText(const SynthDef& s, size_t key) {
    if (s.kind == SynthKind::Ui && key == 0) return synthShapeName(static_cast<SynthShape>(static_cast<int>(clampTo(kUi[0], s.values[0]))));
    return exactNumber(s.values[key]);
}

} // namespace

std::span<const SynthKey> synthKeys(SynthKind kind) {
    switch (kind) {
    case SynthKind::Wind: return kWind;
    case SynthKind::Engine: return kEngine;
    case SynthKind::Ui: return kUi;
    }
    return {};
}

SynthDef defaultSynth(SynthKind kind) {
    SynthDef s;
    s.kind = kind;
    const std::span<const SynthKey> keys = synthKeys(kind);
    for (size_t i = 0; i < keys.size(); ++i) s.values[i] = keys[i].def;
    return s;
}

const char* synthName(SynthKind kind) { return static_cast<size_t>(kind) < kSynthKinds ? kKinds[static_cast<size_t>(kind)] : ""; }

bool synthNamed(std::string_view name, SynthKind& out) {
    for (uint32_t i = 0; i < kSynthKinds; ++i)
        if (name == kKinds[i]) {
            out = static_cast<SynthKind>(i);
            return true;
        }
    return false;
}

const char* synthShapeName(SynthShape shape) { return static_cast<size_t>(shape) < std::size(kShapes) ? kShapes[static_cast<size_t>(shape)] : ""; }

uint32_t synthKeyNamed(SynthKind kind, std::string_view name) {
    const std::span<const SynthKey> keys = synthKeys(kind);
    for (size_t i = 0; i < keys.size(); ++i)
        if (name == keys[i].name) return static_cast<uint32_t>(i);
    return kNoSynthKey;
}

float clampTo(const SynthKey& key, float value) { return value == value ? std::clamp(value, key.min, key.max) : key.def; }

float synthValue(const SynthDef& s, std::string_view key) {
    const uint32_t i = synthKeyNamed(s.kind, key);
    return i == kNoSynthKey || !s.other.empty() ? 0.0f : clampTo(synthKeys(s.kind)[i], s.values[i]);
}

bool synthEndless(SynthKind kind) { return kind != SynthKind::Ui; }

double synthSeconds(const SynthDef& s) { return static_cast<double>(synthValue(s, "length")); }

bool readSynthKind(std::string_view text, SynthDef& out) {
    if (text.empty()) return false;
    SynthKind kind = SynthKind::Wind;
    if (synthNamed(text, kind)) {
        out = defaultSynth(kind);
    } else {
        out = {};
        out.other = std::string(text);
    }
    return true;
}

std::string synthKindText(const SynthDef& s) { return s.other.empty() ? synthName(s.kind) : s.other; }

bool sameSynthKind(const SynthDef& a, const SynthDef& b) { return a.other == b.other && (!a.other.empty() || a.kind == b.kind); }

int setSynthValue(SynthDef& s, std::string_view key, const std::string& value) {
    if (!s.other.empty()) {
        for (auto& [name, text] : s.otherValues)
            if (name == key) {
                text = value;
                return 1;
            }
        s.otherValues.emplace_back(std::string(key), value);
        return 1;
    }
    if (key == "seed") return parseUInt(value, s.seed);
    const uint32_t i = synthKeyNamed(s.kind, key);
    if (i == kNoSynthKey) return -1;
    if (s.kind == SynthKind::Ui && i == 0) {
        for (size_t shape = 0; shape < std::size(kShapes); ++shape)
            if (value == kShapes[shape]) {
                s.values[0] = static_cast<float>(shape);
                return 1;
            }
        return 0;
    }
    return parseFinite(value, s.values[i]);
}

void writeSynthValues(std::string& out, const std::string& id, const SynthDef& s, const SynthDef* base) {
    const auto line = [&](std::string_view key, const std::string& value) {
        out += id + '.';
        out += key;
        if (!value.empty()) out += ' ' + value;
        out += '\n';
    };
    if (!s.other.empty()) {
        for (const auto& [name, text] : s.otherValues)
            if (!base || std::find(base->otherValues.begin(), base->otherValues.end(), std::pair(name, text)) == base->otherValues.end()) line(name, text);
        return;
    }
    const SynthDef initial = base ? SynthDef{} : defaultSynth(s.kind);
    eachSynthSetting(s, base ? *base : initial, [&](std::string_view name, bool same, const auto&) {
        if (!same) line(name, name == "seed" ? std::to_string(s.seed) : valueText(s, synthKeyNamed(s.kind, name)));
    });
}

std::vector<std::string> synthOutOfRange(const SynthDef& s) {
    std::vector<std::string> out;
    if (!s.other.empty()) return out;
    const std::span<const SynthKey> keys = synthKeys(s.kind);
    for (size_t i = 0; i < keys.size(); ++i)
        if (clampTo(keys[i], s.values[i]) != s.values[i]) out.push_back(std::string(keys[i].name) + ' ' + number(s.values[i]) + " (" + number(keys[i].min) + " to " + number(keys[i].max) + ')');
    return out;
}

bool synthCurves(const SynthDef& s, std::string_view key) {
    if (!s.other.empty()) return true; // nobody knows
    const uint32_t i = synthKeyNamed(s.kind, key);
    return i != kNoSynthKey && synthKeys(s.kind)[i].curve;
}

std::vector<std::string> synthTwoCurves(const std::vector<CurveDef>& curves, std::string_view id, const SynthDef& s) {
    std::vector<std::string> out;
    if (!s.other.empty()) return out;
    for (const SynthKey& key : synthKeys(s.kind)) {
        const std::string target = std::string(id) + '.' + key.name;
        if (key.curve && std::count_if(curves.begin(), curves.end(), [&](const CurveDef& c) { return c.target == target; }) > 1) out.push_back(target);
    }
    return out;
}

} // namespace mkaudio
