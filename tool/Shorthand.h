#pragma once

// The short form of an event is one parameter (EventDef::param with its range) and straight curves from one end to the other (volumeAtMin ...).
// declareParam turns it into a declared parameter and curves, which can have more points, without a change in sound.
#include "mkaudio/Events.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace mkaudio::tool {

struct ShortCurve {
    const char* target;
    float EventDef::*atMin;
    float EventDef::*atMax;
    float neutral; // both ends here: no curve
};
inline constexpr ShortCurve kShortCurves[] = {{"volume", &EventDef::volumeAtMin, &EventDef::volumeAtMax, 1.0f},
                                              {"pitch", &EventDef::pitchAtMin, &EventDef::pitchAtMax, 1.0f},
                                              {"lowpass", &EventDef::lowpassAtMin, &EventDef::lowpassAtMax, 0.0f}};

inline bool isSet(const EventDef& e, const ShortCurve& c) { return e.*c.atMin != c.neutral || e.*c.atMax != c.neutral; }

inline const ParamDef* findParam(const EventDef& e, const std::string& name) {
    const auto at = std::find_if(e.params.begin(), e.params.end(), [&](const ParamDef& p) { return p.name == name; });
    return at == e.params.end() ? nullptr : &*at;
}

// The points of a short curve, in rising order of x
inline std::vector<CurvePoint> shortPoints(const EventDef& e, const ShortCurve& c) {
    CurvePoint a{e.paramMin, e.*c.atMin, CurveShape::Linear}, b{e.paramMax, e.*c.atMax, CurveShape::Linear};
    if (a.x == b.x) return {a}; // the runtime stays at the min end
    if (a.x > b.x) std::swap(a, b);
    return {a, b};
}

// The parameter `name` as a declaration, for one an event only uses: its own parameter, or that of a group. A switch takes the number as it is, so the
// range covers all it can pick
inline ParamDef impliedParam(const EventDef& e, const std::string& name) {
    const bool own = name == e.param;
    float lo = own ? std::min(e.paramMin, e.paramMax) : 0.0f, hi = own ? std::max(e.paramMin, e.paramMax) : 0.0f;
    const float start = own ? e.paramMin : 0.0f;
    bool picks = false; // by its number
    const auto cover = [&](float v) {
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    };
    const auto pick = [&](Container container, const std::string& id, size_t clips) { // its clips, then what is in it
        if (container != Container::Switch) return;
        for (const NodeDef& n : e.nodes) clips += n.in == id && n.kind != NodeKind::Track && n.part == Part::Body;
        picks = true;
        cover(0.0f);
        if (clips > 0) cover(static_cast<float>(clips - 1));
    };
    if (own) pick(e.container, {}, e.clips.size());
    for (const NodeDef& n : e.nodes) {
        if (n.kind == NodeKind::Group && paramOf(e, &n) == name) pick(n.container, n.id, n.clips.size());
        if (n.when.empty() || whenParamOf(e, n) != name) continue;
        char* end = nullptr;
        const float when = std::strtof(n.when.c_str(), &end);
        if (end && !*end && std::isfinite(when)) cover(when);
    }
    ParamDef p;
    p.name = name;
    p.min = lo;
    p.max = !own && hi <= lo ? lo + 1.0f : hi;
    p.initial = picks ? 0.0f : start; // what the runtime takes when the game says nothing
    p.hasInitial = p.initial != p.min;
    return p;
}

// A name that can't be declared: with a space or a dot, or taken by another part of the event
inline bool canDeclare(const EventDef& e) { return !e.param.empty() && validId(e.param) && !findParam(e, e.param) && freeId(e, e.param) == e.param; }

// The curve from this source to this target (there is at most one), -1: none
inline int curveOf(const EventDef& e, const std::string& from, const std::string& target) {
    for (size_t i = 0; i < e.curves.size(); ++i)
        if (e.curves[i].from == from && e.curves[i].target == target) return static_cast<int>(i);
    return -1;
}

// false, and nothing changes: canDeclare is
inline bool declareParam(EventDef& e) {
    if (!canDeclare(e)) return false;
    ParamDef p = impliedParam(e, e.param);
    for (const ShortCurve& c : kShortCurves) {
        if (curveOf(e, e.param, c.target) >= 0) {
            if (e.paramMin > e.paramMax) std::swap(e.*c.atMin, e.*c.atMax); // see below
            continue;
        }
        if (!isSet(e, c)) continue;
        e.curves.push_back({e.param, c.target, shortPoints(e, c)});
        e.*c.atMin = e.*c.atMax = c.neutral;
    }
    // A blend goes from the first clip to the last over the range, which only runs upward once it is declared
    if (e.container == Container::Blend && e.paramMin > e.paramMax) {
        std::reverse(e.clips.begin(), e.clips.end());
        std::reverse(e.weights.begin(), e.weights.end());
    }
    // What is left of the short form still runs over paramMin..paramMax: those follow the declaration, so it must be the same range
    e.paramMin = p.min;
    e.paramMax = p.max;
    e.params.push_back(std::move(p));
    return true;
}

// Curves and groups that read a parameter or modulator, under its new name (empty: without it)
inline void renameSource(EventDef& e, const std::string& from, const std::string& to, bool parameter) {
    if (to.empty()) std::erase_if(e.curves, [&](const CurveDef& c) { return c.from == from; });
    for (CurveDef& c : e.curves)
        if (c.from == from) c.from = to;
    if (!parameter) return;
    if (e.param == from) e.param = to;
    for (NodeDef& n : e.nodes)
        if (n.param == from) n.param = to;
}

// `when` of the clips and groups that a state of this parameter picks
inline void renameState(EventDef& e, const std::string& param, const std::string& from, const std::string& to) {
    for (NodeDef& n : e.nodes)
        if (n.when == from && whenParamOf(e, n) == param) n.when = to;
}

} // namespace mkaudio::tool
