#pragma once

// Editing sounds without a file (mkaudio/Synth.h) without any drawing: ready ones to begin with, another kind, curves on their values, a waveform to look
// at, and the clip that can take their place.
#include "Shorthand.h"
#include "Structure.h"
#include "mkaudio/Synth.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio::tool {

inline constexpr float kSynthShown = 4.0f; // seconds of an endless kind in a waveform

inline constexpr SynthKind kEverySynth[] = {SynthKind::Wind, SynthKind::Engine, SynthKind::Ui};

inline bool isSynth(const NodeDef* n) { return n && n->kind == NodeKind::Synth; }
inline std::string synthClip(const std::string& id) { return "synth:" + id; } // PartInfo::clip and VoiceInfo::clip of it
inline size_t synthCount(const EventDef& e) {
    return static_cast<size_t>(std::count_if(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) { return n.kind == NodeKind::Synth; }));
}
inline const NodeDef* firstSynth(const EventDef& e) {
    const auto at = std::find_if(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) { return n.kind == NodeKind::Synth; });
    return at == e.nodes.end() ? nullptr : &*at;
}

inline void setSynthKey(SynthDef& def, std::string_view name, float value) {
    const uint32_t i = synthKeyNamed(def.kind, name);
    if (i >= kSynthValues) return;
    const SynthKey& key = synthKeys(def.kind)[i];
    def.values[i] = std::clamp(value, key.min, key.max);
}

// What a sound is begun with
struct SynthStart {
    const char* name; // SynthEditor.cpp has it for the translation
    const char* id;
    SynthKind kind;
    std::vector<std::pair<const char*, float>> values;
};
inline const std::vector<SynthStart>& synthStarts() {
    static const std::vector<SynthStart> all = {
        {"Light wind", "wind", SynthKind::Wind, {{"strength", 0.25f}, {"tone", 350.0f}, {"gust", 0.4f}}},
        {"Storm", "storm", SynthKind::Wind, {{"strength", 0.95f}, {"tone", 700.0f}, {"width", 0.6f}, {"gust", 0.8f}, {"gustRate", 0.5f}, {"howl", 0.4f}}},
        {"Small engine", "engine", SynthKind::Engine, {{"rpm", 3000.0f}, {"idle", 1500.0f}, {"cylinders", 1.0f}, {"rough", 0.3f}, {"body", 320.0f}}},
        {"Lorry", "lorry", SynthKind::Engine, {{"rpm", 900.0f}, {"idle", 600.0f}, {"cylinders", 6.0f}, {"rough", 0.35f}, {"noise", 0.3f}, {"body", 90.0f}}},
        {"Click", "click", SynthKind::Ui, {{"shape", static_cast<float>(SynthShape::Noise)}, {"freq", 2500.0f}, {"length", 0.02f}, {"decay", 0.015f}, {"click", 0.8f}}},
        {"Confirm", "confirm", SynthKind::Ui, {{"freq", 880.0f}, {"to", 1320.0f}, {"length", 0.15f}, {"decay", 0.14f}}},
        {"Error", "error", SynthKind::Ui, {{"shape", static_cast<float>(SynthShape::Square)}, {"freq", 330.0f}, {"to", 220.0f}, {"length", 0.25f}, {"decay", 0.22f}, {"bright", 0.3f}}},
        {"Hover", "hover", SynthKind::Ui, {{"shape", static_cast<float>(SynthShape::Triangle)}, {"freq", 1200.0f}, {"length", 0.04f}, {"decay", 0.035f}}},
    };
    return all;
}
inline SynthDef synthOf(const SynthStart& start) {
    SynthDef out = defaultSynth(start.kind);
    for (const auto& [name, value] : start.values) setSynthKey(out, name, value);
    return out;
}

// Another kind: values with the same name and meaning stay
inline SynthDef withKind(const SynthDef& def, SynthKind kind) {
    if (def.other.empty() && def.kind == kind) return def;
    SynthDef out = defaultSynth(kind);
    out.seed = def.seed;
    if (!def.other.empty()) return out;
    const std::span<const SynthKey> keys = synthKeys(def.kind);
    for (size_t i = 0; i < keys.size(); ++i)
        if (def.values[i] != keys[i].def) setSynthKey(out, keys[i].name, def.values[i]);
    return out;
}

// Curves on values that the part has no longer as another kind. Those on its volume and pitch, and on values both have, stay
inline void dropDeadCurves(EventDef& e, const std::string& id, SynthKind kind) {
    std::erase_if(e.curves, [&](const CurveDef& c) {
        if (c.target.compare(0, id.size() + 1, id + ".") != 0) return false;
        const std::string_view name = std::string_view(c.target).substr(id.size() + 1);
        const uint32_t i = synthKeyNamed(kind, name);
        if (i < kSynthValues) return !synthKeys(kind)[i].curve;
        return std::any_of(std::begin(kEverySynth), std::end(kEverySynth), [&](SynthKind k) { return synthKeyNamed(k, name) < kSynthValues; });
    });
}

// One more in a holder. Wind and engines go on for ever, which takes a looping event: one that was empty loops from now on. Returns its id
inline std::string addSynth(EventDef& e, const std::string& holder, const SynthDef& def, const std::string& wish) {
    if (synthEndless(def.kind) && e.clips.empty() && e.nodes.empty()) e.loop = true;
    NodeDef n;
    n.id = freeId(e, wish);
    n.in = holder;
    n.kind = NodeKind::Synth;
    n.synth = def;
    e.nodes.push_back(n);
    return n.id;
}

// ---------------------------------------------------------------- Curves on its values

inline const CurveDef* curveTo(const EventDef& e, const std::string& target) {
    const CurveDef* found = nullptr; // of two the last counts
    for (const CurveDef& c : e.curves)
        if (c.target == target) found = &c;
    return found;
}
// param: one the event has, and the value stays as it is until the curve is drawn. Empty: a new one that is the value itself
inline void connectKey(EventDef& e, const std::string& id, const std::string& name, std::string param = {}) {
    const NodeDef* n = findNode(e, id);
    const uint32_t i = isSynth(n) ? synthKeyNamed(n->synth.kind, name) : kSynthValues;
    if (i >= kSynthValues || !synthKeys(n->synth.kind)[i].curve || curveTo(e, id + "." + name)) return;
    const SynthKey key = synthKeys(n->synth.kind)[i];
    const float now = synthValue(n->synth, name);
    CurveDef c;
    c.target = id + "." + name;
    if (param.empty()) {
        ParamDef p;
        p.name = param = freeId(e, name);
        p.min = key.min;
        p.max = name == "rpm" ? std::max(7000.0f, now) : key.max; // few engines go beyond
        p.initial = now;
        p.hasInitial = true;
        c.points = {{p.min, p.min, CurveShape::Linear}, {p.max, p.max, CurveShape::Linear}};
        e.params.push_back(std::move(p));
    } else {
        const ParamDef p = impliedParam(e, param);
        const ParamDef* own = findParam(e, param);
        const float lo = own ? own->min : p.min, hi = own ? own->max : p.max;
        c.points = {{lo, now, CurveShape::Linear}};
        if (hi > lo) c.points.push_back({hi, now, CurveShape::Linear});
    }
    c.from = param;
    e.curves.push_back(std::move(c));
}
// What moves the curve is a parameter of the event, or can be declared as one: not a wave or envelope of it, nor a name with a dot
inline bool movedByParam(const EventDef& e, const CurveDef& c) { return findParam(e, c.from) || (validId(c.from) && freeId(e, c.from) == c.from); }
// The parameter of a curve gets a range where it has none: one the event only uses (a global one), or with nothing between its ends. lo, hi: for a
// curve whose points don't say it
inline void giveRange(EventDef& e, const CurveDef& c, float lo, float hi) {
    const auto at = std::find_if(e.params.begin(), e.params.end(), [&](const ParamDef& p) { return p.name == c.from; });
    if ((at != e.params.end() && at->max > at->min) || !movedByParam(e, c)) return;
    if (!c.points.empty()) {
        const auto [least, most] = std::minmax_element(c.points.begin(), c.points.end(), [](const CurvePoint& l, const CurvePoint& r) { return l.x < r.x; });
        if (most->x > least->x) lo = least->x, hi = most->x;
    }
    if (at != e.params.end()) {
        at->min = lo;
        at->max = hi;
        at->initial = std::clamp(at->initial, lo, hi);
        return;
    }
    if (c.from == e.param && canDeclare(e)) { // its own one, in the short form: with all that hangs on it
        if (e.paramMin == e.paramMax) e.paramMin = lo, e.paramMax = hi;
        declareParam(e);
        return;
    }
    ParamDef p;
    p.name = c.from;
    p.min = lo;
    p.max = hi;
    e.params.push_back(std::move(p));
}
// The parameters of a gas pedal: revs, and how hard the engine works. Those the event has already are used
inline void connectPedal(EventDef& e, const std::string& id) {
    if (!isSynth(findNode(e, id))) return;
    if (const CurveDef* revs = curveTo(e, id + ".rpm")) {
        giveRange(e, CurveDef(*revs), 0.0f, 7000.0f);
    } else if (const ParamDef* own = findParam(e, "rpm"); own && own->max > own->min) {
        CurveDef c;
        c.from = "rpm";
        c.target = id + ".rpm";
        c.points = {{own->min, own->min, CurveShape::Linear}, {own->max, own->max, CurveShape::Linear}};
        e.curves.push_back(std::move(c));
    } else {
        connectKey(e, id, "rpm");
    }
    if (const CurveDef* load = curveTo(e, id + ".load")) {
        giveRange(e, CurveDef(*load), 0.0f, 1.0f);
        return;
    }
    const ParamDef* own = findParam(e, "gas");
    ParamDef p = own && own->max > own->min ? *own : ParamDef{};
    if (!own || own->max <= own->min) {
        p.name = freeId(e, "gas");
        e.params.push_back(p);
    }
    CurveDef c;
    c.from = p.name;
    c.target = id + ".load";
    c.points = {{p.min, 0.1f, CurveShape::Linear}, {p.max, 1.0f, CurveShape::Linear}};
    e.curves.push_back(std::move(c));
}
// Revs (0..1) a moment later: they rise fast at first, and fall back to idle more slowly than the foot
inline float revsAfter(float revs, bool gas, float idle, float seconds) {
    const float to = gas ? 1.0f : idle;
    return to + (revs - to) * std::exp(-seconds * (gas ? 0.7f : 0.9f));
}

// ---------------------------------------------------------------- Seeing it, and a file of it

// The same text, the same samples
inline std::string synthLook(const SynthDef& def, uint32_t seed) {
    std::string out = synthName(def.kind);
    char text[32];
    for (const float v : def.values) std::snprintf(text, sizeof(text), " %.6g", static_cast<double>(v)), out += text;
    return out + " " + std::to_string(seed);
}
inline float shownSeconds(const SynthDef& def) { return synthEndless(def.kind) ? kSynthShown : 0.0f; } // for renderSynth
inline std::vector<float> peaksOf(const std::vector<float>& samples, uint32_t bins) {
    std::vector<float> out(samples.empty() ? 0 : bins, 0.0f);
    for (size_t i = 0; i < samples.size() && bins; ++i) {
        float& bin = out[i * bins / samples.size()];
        bin = std::max(bin, std::min(std::fabs(samples[i]), 1.0f));
    }
    return out;
}
// How long a loop of it is, near `wish` frames: whole cycles of an engine (two turns), so that the end meets the same place of a cycle
inline size_t loopFrames(const SynthDef& def, size_t wish, uint32_t rate) {
    const double rpm = def.kind == SynthKind::Engine ? static_cast<double>(synthValue(def, "rpm")) : 0.0;
    if (rpm <= 0.0) return wish; // wind, or it stands still
    const double cycle = 120.0 / rpm * static_cast<double>(rate), cycles = std::round(static_cast<double>(wish) / cycle);
    return cycles < 1.0 ? wish : static_cast<size_t>(std::llround(cycles * cycle)); // below 1: hardly turns
}
// The last `fade` samples go over the first ones and are gone: played round, the end meets the start. alike: both are the same wave, whose sum
// would swell in the middle with the curve that keeps the loudness of noise
inline std::vector<float> seamless(const std::vector<float>& samples, size_t fade, bool alike) {
    if (fade == 0 || samples.size() < fade * 2) return samples;
    const size_t size = samples.size() - fade;
    std::vector<float> out(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(size));
    for (size_t i = 0; i < fade; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(fade);
        out[i] = alike ? samples[i] * t + samples[size + i] * (1.0f - t) : samples[i] * std::sqrt(t) + samples[size + i] * std::sqrt(1.0f - t);
    }
    return out;
}
// The clip plays in its place. Curves on its volume and pitch stay, those on its own values have nothing to move any more
inline void synthToClip(EventDef& e, const std::string& id, const std::string& file) {
    NodeDef* n = findNode(e, id);
    if (!isSynth(n)) return;
    std::erase_if(e.curves, [&](const CurveDef& c) {
        return c.target.compare(0, id.size() + 1, id + ".") == 0 && synthKeyNamed(n->synth.kind, std::string_view(c.target).substr(id.size() + 1)) < kSynthValues;
    });
    const bool endless = synthEndless(n->synth.kind);
    n->kind = NodeKind::Clip;
    n->clip = {file, {}};
    n->synth = {};
    n->loop = endless && e.loop && hasTimeline(e);
}

} // namespace mkaudio::tool
