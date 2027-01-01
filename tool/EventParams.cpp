// The Parameters section of the event editor in App (App.h): parameters, curves and modulators, and what the preview passes for the parameters.
// An event with only the short form (Shorthand.h) shows it until it needs more: a second parameter, a third point, another shape.
#include "App.h"
#include "AppShared.h"
#include "CurveEditor.h"
#include "EffectEditor.h"
#include "MusicEdit.h"
#include "Shorthand.h"
#include "Strings.h"
#include "SynthEdit.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <optional>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr double kTrailSeconds = 4.0;

const char* sourceText(ParamSource s) {
    switch (s) {
    case ParamSource::Game: return tr("the game");
    case ParamSource::Distance: return tr("distance to the listener");
    case ParamSource::Angle: return tr("angle to the listener");
    case ParamSource::Speed: return tr("speed of the sound");
    }
    return "";
}

const char* kindName(ModulatorKind k) { return k == ModulatorKind::Lfo ? tr("wave (LFO)") : k == ModulatorKind::Adsr ? tr("envelope (ADSR)") : tr("loudness of a bus"); }

const char* waveText(LfoShape s) {
    switch (s) {
    case LfoShape::Sine: return tr("sine");
    case LfoShape::Triangle: return tr("triangle");
    case LfoShape::Square: return tr("square");
    case LfoShape::Saw: return tr("saw");
    case LfoShape::Random: return tr("random steps");
    case LfoShape::Noise: return tr("smooth random");
    }
    return "";
}

// What the target of a curve is. A send is told by its beginning, since a bus name can have dots
struct Target {
    enum class Of : uint8_t { Sound, Send, Effect } of = Of::Sound;
    std::string part, what; // "engine", "volume". Of a send, the bus
    const EffectDef* effect = nullptr;
    EffectKey key{};
    bool on = false, synth = false; // synth: of a sound without a file. It has a key like an effect
    float start = 1.0f; // where a new curve lies: nothing is heard of it yet
    bool space() const { return of == Of::Sound && part.empty() && (what == "flat" || what == "spread"); } // of the whole sound only
    bool hertz() const { return of == Of::Sound && what == "lowpass"; }
};
Target targetOf(const EventDef& e, const std::string& target) {
    Target t;
    if (target.rfind("send.", 0) == 0) {
        t.of = Target::Of::Send;
        t.what = target.substr(5);
        return t;
    }
    const size_t dot = target.rfind('.');
    t.what = target.substr(dot == std::string::npos ? 0 : dot + 1);
    if (dot != std::string::npos) t.part = target.substr(0, dot);
    if (t.what == "lowpass") t.start = 20000.0f;
    if (t.part.empty() && (t.what == "flat" || t.what == "spread")) t.start = 0.0f;
    if (const EffectDef* d = t.part.empty() ? nullptr : effectIn(e.effects, t.part)) {
        t.of = Target::Of::Effect;
        t.effect = d;
        t.on = t.what == "on";
        t.key = {"on", 0.0f, 1.0f, 1.0f, false, ""};
        if (const int i = keyIndex(d->kind, t.what); i >= 0) t.key = effectKeys(d->kind)[static_cast<size_t>(i)], t.start = d->values[i];
    }
    if (const NodeDef* n = t.part.empty() ? nullptr : findNode(e, t.part); isSynth(n)) { // a value of it, in its own unit
        if (const uint32_t i = synthKeyNamed(n->synth.kind, t.what); n->synth.other.empty() && i < kSynthValues) {
            const SynthKey& k = synthKeys(n->synth.kind)[i];
            t.of = Target::Of::Effect;
            t.synth = true;
            t.key = {k.name, k.min, k.max, k.def, k.log, k.unit};
            t.start = n->synth.values[i];
        }
    }
    return t;
}

// All a curve can move, the whole sound first
std::vector<std::string> curveTargets(const EventDef& e) {
    std::vector<std::string> out;
    for (const ShortCurve& t : kShortCurves) out.push_back(t.target);
    const auto used = [&](const char* target) { return std::any_of(e.curves.begin(), e.curves.end(), [&](const CurveDef& c) { return c.target == target; }); };
    for (const char* t : {"flat", "spread"})
        if (e.spatial || used(t)) out.push_back(t);
    for (const NodeDef& n : e.nodes) {
        for (const ShortCurve& t : kShortCurves) out.push_back(n.id + "." + t.target);
        if (isSynth(&n) && n.synth.other.empty())
            for (const SynthKey& k : synthKeys(n.synth.kind))
                if (k.curve) out.push_back(n.id + "." + k.name);
    }
    for (const SendDef& d : e.sends) out.push_back("send." + d.bus);
    for (const EffectDef& d : e.effects) {
        for (const EffectKey& k : effectKeys(d.kind)) out.push_back(d.id + "." + k.name);
        out.push_back(d.id + ".on");
    }
    return out;
}

// "engine.volume" → "engine: Volume"
std::string targetText(const EventDef& e, const std::string& target) {
    const Target t = targetOf(e, target);
    if (t.of == Target::Of::Send) return trf("send to %s", t.what.c_str());
    const char* text = t.synth ? synthKeyText(t.what) : t.effect ? (t.on ? tr("on") : effectKeyText(t.effect->kind, t.what)) : t.what == "volume" ? tr("Volume") : t.what == "pitch" ? tr("Pitch") : t.what == "lowpass" ? tr("Low-pass") : t.space() ? t.what == "flat" ? tr("No direction (2D)") : tr("Spread") : "";
    const std::string words = *text ? text : t.what;
    return t.part.empty() ? words : t.part + ": " + words;
}

CurveView viewOf(const EventDef& e, const std::string& target, float xMin, float xMax, float at) {
    CurveView v{.xMin = xMin, .xMax = xMax, .at = at};
    const Target t = targetOf(e, target);
    v.yMax = 2.0f;
    if (t.of == Target::Of::Effect) {
        v.yMin = v.yLeast = t.key.min;
        v.yMax = t.key.max;
        if (t.key.log) v.logFrom = std::max(t.key.min, std::string_view(t.key.unit) == "Hz" && t.key.min <= 0.0f ? 20.0f : t.key.max * 1e-3f);
        v.offAtZero = t.key.min <= 0.0f && std::string_view(t.key.unit) == "Hz";
        v.yFormat = unitFormat(t.key);
    } else if (t.of == Target::Of::Send) {
        v.yFormat = "x %.2f";
    } else if (t.space()) {
        v.yMax = t.what == "flat" ? 1.0f : 360.0f;
        if (t.what == "spread") v.yFormat = "%.0f\xC2\xB0";
    } else if (t.what == "pitch") {
        v.yMin = 0.25f;
    } else if (t.hertz()) {
        v.yMax = 20000.0f;
        v.logFrom = 20.0f;
        v.offAtZero = true;
        v.yFormat = "%.0f Hz";
    }
    return v;
}

} // namespace

// The name of a part of an event: applied when typing ends, and only if it is free. True when it changed
bool idField(std::string& id, const std::function<bool(const std::string&)>& free, std::string& error, bool music) {
    char text[64];
    std::snprintf(text, sizeof(text), "%s", id.c_str());
    ImGui::InputText("##id", text, sizeof(text));
    if (!ImGui::IsItemDeactivatedAfterEdit() || id == text) return false;
    const std::string next = text;
    if (!validId(next)) error = tr("Names of parts use letters, digits, _ and - only");
    else if (music && reservedInMusic(next)) error = trf("%s has a meaning of its own in jumps and transitions", next.c_str());
    else if (!free(next)) error = trf("Name already used: %s", next.c_str());
    else {
        id = next;
        return true;
    }
    return false;
}

// A value the mouse just changed gets a short number, a typed one stays
void dragged(float& v, float range) {
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) v = rounded(v, range);
}

// ---------------------------------------------------------------- Pieces

// The line of a parameter or modulator: opens it, its name and what it is, remove at the right end
bool App::partHeader(const std::string& name, const std::string& detail, bool own, bool open, bool& remove, bool& back, const std::function<void()>& onName) {
    const float square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    bool shown = false;
    {
        const OwnFont font(own);
        ImGui::AlignTextToFramePadding();
        shown = ImGui::TreeNodeEx("###part", (open ? ImGuiTreeNodeFlags_DefaultOpen : 0) | ImGuiTreeNodeFlags_NoTreePushOnOpen, "%s", name.c_str());
    }
    if (onName) onName();
    back = backMenu("part", own);
    ImGui::SameLine();
    form::fitText(detail.c_str(), ImGui::GetContentRegionAvail().x - square - gap, ImGuiCol_TextDisabled);
    ImGui::SameLine();
    remove = iconButton(kIconRemove, tr("Remove"));
    return shown;
}

// With several events selected a new name would look like one part gone and another one added, and the others would lose their values: it is off then
bool App::partName(std::string& id, const std::function<bool(const std::string&)>& free, bool music) {
    const bool many = !m_others.empty();
    std::string next = id, error;
    ImGui::BeginDisabled(many);
    const bool renamed = idField(next, free, error, music) && !many; // typing may end because more events were selected
    ImGui::EndDisabled();
    if (many) ImGui::SetItemTooltip("%s", tr("Select one event to rename its parts"));
    else if (!error.empty()) notify(error, true);
    if (renamed) id = next;
    return renamed;
}

// A title inside the section; bold with a menu when the whole kind isn't the preset's
bool App::kindTitle(const char* title, bool own) {
    bool back = false;
    {
        const OwnFont font(own);
        ImGui::Dummy(ImVec2(0.0f, 2.0f * form::dpi()));
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(title);
    }
    back = backMenu(title, own, true);
    return back;
}

// ---------------------------------------------------------------- Section

void App::drawEventParams(EventDef& e) {
    const std::vector<ParamDef>* const baseParams = m_base ? &m_base->params : nullptr;
    const std::vector<ModulatorDef>* const baseModulators = m_base ? &m_base->modulators : nullptr;
    const bool ownParams = m_base && differs(&EventDef::params, e.params, m_base->params), ownCurves = m_base && differs(&EventDef::curves, e.curves, m_base->curves),
               ownModulators = m_base && differs(&EventDef::modulators, e.modulators, m_base->modulators);
    const bool ownShort = own(e, &EventDef::param, &EventDef::volumeAtMin, &EventDef::volumeAtMax, &EventDef::pitchAtMin, &EventDef::pitchAtMax, &EventDef::lowpassAtMin,
                              &EventDef::lowpassAtMax) ||
                          (!findParam(e, e.param) && own(e, &EventDef::paramMin, &EventDef::paramMax));
    std::string summary;
    for (const ParamDef& p : e.params) summary += (summary.empty() ? "" : ", ") + p.name;
    if (!e.param.empty() && !findParam(e, e.param)) summary = e.param + (summary.empty() ? "" : ", ") + summary;
    for (const ModulatorDef& m : e.modulators) summary += (summary.empty() ? "" : ", ") + m.name;
    bool shown = false;
    {
        const OwnFont font(ownParams || ownCurves || ownModulators || ownShort);
        shown = form::foldSection(tr("Parameters"), summary.empty() ? tr("none") : summary.c_str(), true);
    }
    if (!shown) return;

    ImGui::PushID("params");
    const bool shortForm = e.params.empty() && e.curves.empty();
    const bool leftShort = !e.param.empty() && (!findParam(e, e.param) || std::any_of(std::begin(kShortCurves), std::end(kShortCurves), [&](const ShortCurve& c) { return isSet(e, c); }));
    if (shortForm || leftShort) drawShortParam(e);
    if (!e.params.empty() || ownParams) {
        if (kindTitle(tr("Declared parameters"), ownParams)) e.params = *baseParams;
        drawParamList(e, baseParams);
    }
    if (ImGui::Button(tr("Add parameter"))) {
        declareParam(e);
        ParamDef p;
        p.name = freeId(e, "param");
        e.params.push_back(std::move(p));
    }
    if (!e.curves.empty() || ownCurves) {
        if (kindTitle(tr("Curves"), ownCurves)) e.curves = m_base->curves;
        drawCurveList(e);
    }
    // Something to read, and a place that has no curve of it yet. The short form's parameter comes last: a curve of it makes it a declared one
    std::vector<std::string> sources;
    for (const ParamDef& p : e.params) sources.push_back(p.name);
    for (const ModulatorDef& m : e.modulators) sources.push_back(m.name);
    if (!sources.empty()) {
        if (canDeclare(e)) sources.push_back(e.param);
        const auto unused = [&](const std::string& s) { return s != e.param && std::none_of(e.curves.begin(), e.curves.end(), [&](const CurveDef& c) { return c.from == s; }); };
        std::stable_partition(sources.begin(), sources.end(), unused); // first what does nothing yet
        std::string from, target;
        for (const std::string& s : sources)
            for (const ShortCurve& c : kShortCurves)
                if (from.empty() && curveOf(e, s, c.target) < 0 && !(s == e.param && isSet(e, c))) from = s, target = c.target;
        const std::vector<std::string> targets = curveTargets(e); // all sources have these three: then parts, sends and effects
        for (const std::string& s : sources)
            for (const std::string& t : targets)
                if (from.empty() && curveOf(e, s, t) < 0 && std::none_of(std::begin(kShortCurves), std::end(kShortCurves), [&](const ShortCurve& c) { return t == c.target; })) from = s, target = t;
        ImGui::BeginDisabled(from.empty());
        if (ImGui::Button(tr("Add curve"))) {
            if (from == e.param) declareParam(e);
            addCurve(e, from, target);
        }
        ImGui::EndDisabled();
    }
    if (!e.modulators.empty() || ownModulators) {
        if (kindTitle(tr("Modulators"), ownModulators)) e.modulators = *baseModulators;
        drawModulatorList(e, baseModulators);
    }
    const bool addModulator = ImGui::Button(tr("Add modulator"));
    ImGui::SetItemTooltip("%s", tr("Moves a value by itself: a wave, the start and end of the sound, or how loud a bus is"));
    if (addModulator) {
        ModulatorDef m = defaultModulator(ModulatorKind::Lfo);
        m.name = freeId(e, "lfo");
        e.modulators.push_back(std::move(m));
    }
    // An event's own parameter has the range of its declaration (mkaudio/Events.h)
    if (const ParamDef* p = findParam(e, e.param)) {
        e.paramMin = p->min;
        e.paramMax = p->max;
    }
    ImGui::PopID();
}

void App::addCurve(EventDef& e, const std::string& from, const std::string& target) {
    const ParamDef* p = findParam(e, from);
    const float lo = p ? p->min : 0.0f, hi = p ? p->max : 1.0f, y = targetOf(e, target).start;
    CurveDef c{from, target, {{lo, y, CurveShape::Linear}}};
    if (hi > lo) c.points.push_back({hi, y, CurveShape::Linear});
    e.curves.push_back(std::move(c));
}

// ---------------------------------------------------------------- The short form

void App::drawShortParam(EventDef& e) {
    setting(e, tr("Name"), nullptr, &EventDef::param);
    char param[64];
    std::snprintf(param, sizeof(param), "%s", e.param.c_str());
    const bool declared = findParam(e, e.param) != nullptr;
    ImGui::BeginDisabled(declared); // it is renamed in the list
    if (ImGui::InputTextWithHint("##param", tr("e.g. speed"), param, sizeof(param))) e.param = param;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", tr("No parameter: the curves below are not used. Game code passes it as {{\"name\", value}}."));
    if (e.param.empty()) return;
    if (!declared) {
        setting(e, tr("Range"), nullptr, &EventDef::paramMin, &EventDef::paramMax);
        ImGui::DragFloatRange2("##range", &e.paramMin, &e.paramMax, 0.05f);
    }
    const float lo = std::min(e.paramMin, e.paramMax), hi = std::max(e.paramMin, e.paramMax);
    const std::string name = e.param; // e changes when a curve needs more than two ends
    for (const ShortCurve& c : kShortCurves) {
        if (declared && !isSet(e, c)) continue;
        const float a = e.*c.atMin, b = e.*c.atMax;
        const std::string title = c.neutral != 0.0f ? c.atMin == &EventDef::volumeAtMin ? trf("Volume curve (%.2f -> %.2f)", static_cast<double>(a), static_cast<double>(b))
                                                                                       : trf("Pitch curve (%.2f -> %.2f)", static_cast<double>(a), static_cast<double>(b))
                                  : a <= 0.0f && b <= 0.0f ? std::string(tr("Low-pass curve (off)"))
                                                           : trf("Low-pass curve (%.0f -> %.0f Hz, 0 = off)", static_cast<double>(a), static_cast<double>(b));
        {
            const OwnFont font(own(e, c.atMin, c.atMax));
            form::fitText(title.c_str(), ImGui::GetContentRegionAvail().x);
        }
        settingMenu(e, c.target, c.atMin, c.atMax);
        std::vector<CurvePoint> points = shortPoints(e, c);
        CurveView view = viewOf(e, c.target, lo, hi, previewParam(e, impliedParam(e, name)));
        view.endsOnly = true;
        view.xName = name;
        view.yName = targetText(e, c.target);
        if (!curveEditor(c.target, points, view)) continue;
        const bool ends = points.size() == (lo == hi ? 1u : 2u) && points.front().shape == CurveShape::Linear;
        if (ends) {
            const bool turned = e.paramMin > e.paramMax;
            e.*c.atMin = turned ? points.back().y : points.front().y;
            if (points.size() > 1) e.*c.atMax = turned ? points.front().y : points.back().y;
        } else if (declareParam(e)) {
            const int at = curveOf(e, name, c.target);
            if (at >= 0) e.curves[static_cast<size_t>(at)].points = std::move(points);
            else e.curves.push_back({name, c.target, std::move(points)});
            return;
        } else {
            notify(trf("Rename the parameter first: %s has a space or a dot, or another part has that name", name.c_str()), true);
        }
    }
}

// ---------------------------------------------------------------- Parameters

void App::drawParamList(EventDef& e, const std::vector<ParamDef>* baseParams) {
    int removeAt = -1;
    for (size_t i = 0; i < e.params.size(); ++i) {
        ParamDef& p = e.params[i];
        const ParamDef* const base = named(baseParams, p.name);
        ImGui::PushID(static_cast<int>(i));
        bool remove = false, back = false;
        const std::string detail = trf("%g to %g", static_cast<double>(p.min), static_cast<double>(p.max)) +
                                   (p.source == ParamSource::Game ? std::string() : std::string(", ") + sourceText(p.source));
        const bool shown = partHeader(p.name, detail, base && differs(&EventDef::params, {p}, {*base}), e.params.size() <= 3, remove, back);
        if (remove) removeAt = static_cast<int>(i);
        if (back) p = *base;
        if (shown) {
            form::label(tr("Name"), trf("game code: {{\"%s\", value}}", p.name.c_str()).c_str());
            const std::string was = p.name;
            if (partName(p.name, [&](const std::string& n) { return freeId(e, n) == n; })) {
                renameSource(e, was, p.name, true);
                if (const auto at = m_params.find(was); at != m_params.end()) m_params[p.name] = at->second;
            }
            const float range = std::max(p.max - p.min, 0.001f), speed = range / 200.0f;

            settingIn(p, base, tr("Value from"), tr("The game passes a value, or it is measured while the sound plays. A value the game passes comes first."), &ParamDef::source);
            if (ImGui::BeginCombo("##source", sourceText(p.source))) {
                for (const ParamSource s : {ParamSource::Game, ParamSource::Distance, ParamSource::Angle, ParamSource::Speed}) {
                    if (!ImGui::Selectable(sourceText(s), s == p.source) || s == p.source) continue;
                    const bool untouched = p.min == 0.0f && p.max == 1.0f && !std::any_of(e.curves.begin(), e.curves.end(), [&](const CurveDef& c) { return c.from == p.name; });
                    p.source = s;
                    if (untouched && s != ParamSource::Game) p.max = s == ParamSource::Distance ? e.maxDistance : s == ParamSource::Angle ? 180.0f : 30.0f;
                }
                ImGui::EndCombo();
            }
            settingIn(p, base, tr("Range"), p.source == ParamSource::Distance ? tr("Meters") : p.source == ParamSource::Angle ? tr("Degrees: 0 is ahead of the listener, 180 behind")
                                            : p.source == ParamSource::Speed  ? tr("Meters per second") : nullptr, &ParamDef::min, &ParamDef::max);
            if (ImGui::DragFloatRange2("##range", &p.min, &p.max, speed, 0.0f, 0.0f, "%.6g", "%.6g")) {
                dragged(p.min, range);
                dragged(p.max, range);
            }
            if (p.source == ParamSource::Game) {
                settingIn(p, base, tr("Default"), tr("When the game says nothing"), &ParamDef::initial, &ParamDef::hasInitial);
                float initial = p.hasInitial ? p.initial : p.min;
                if (ImGui::DragFloat("##default", &initial, speed, p.min, p.max, "%.6g", ImGuiSliderFlags_AlwaysClamp)) {
                    dragged(initial, range);
                    p.hasInitial = initial != p.min;
                    p.initial = p.hasInitial ? initial : 0.0f;
                }
            }
            settingIn(p, base, tr("Moves by"), tr("At most this much a second toward a new value, so a jump in the game becomes a slide. 0: at once"), &ParamDef::speed);
            if (ImGui::DragFloat("##speed", &p.speed, speed, 0.0f, 1.0e9f, p.speed > 0.0f ? tr("%.6g a second") : tr("at once"), ImGuiSliderFlags_AlwaysClamp)) dragged(p.speed, range);
            if (p.source == ParamSource::Game) drawStates(e, p, base);
        }
        ImGui::PopID();
    }
    if (removeAt < 0) return;
    const std::string gone = e.params[static_cast<size_t>(removeAt)].name;
    e.params.erase(e.params.begin() + removeAt);
    renameSource(e, gone, {}, true);
}

// Names for values: "wood" is 1. The game can pass the name, and clips and groups say which one they play at
void App::drawStates(EventDef& e, ParamDef& p, const ParamDef* base) {
    const auto same = [](const ParamState& a, const ParamState& b) { return a.name == b.name && a.value == b.value; };
    const bool ownStates = base && !std::equal(p.states.begin(), p.states.end(), base->states.begin(), base->states.end(), same);
    int removeAt = -1;
    bool back = false;
    const char* const about = tr("Names for values, such as grass 0, wood 1. The game can pass the name, and a switch can play a part at it.");
    const float square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    for (size_t i = 0; i < p.states.size(); ++i) {
        ParamState& s = p.states[i];
        ImGui::PushID(static_cast<int>(i));
        const float width = i == 0 ? settingLabel(tr("Named values"), about, ownStates, back) : form::label("");
        const float number = (width - square - gap * 2.0f) * 0.4f;
        ImGui::SetNextItemWidth(width - square - gap * 2.0f - number);
        const std::string was = s.name;
        if (partName(s.name, [&](const std::string& n) {
                char* end = nullptr;
                std::strtof(n.c_str(), &end); // a number would mean itself
                return end && *end && std::none_of(p.states.begin(), p.states.end(), [&](const ParamState& o) { return o.name == n; });
            }))
            renameState(e, p.name, was, s.name);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(number);
        if (ImGui::DragFloat("##value", &s.value, 0.05f, 0.0f, 0.0f, "%.6g")) {
            dragged(s.value, 100.0f);
            p.min = std::min(p.min, s.value);
            p.max = std::max(p.max, s.value);
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (p.states.empty()) settingLabel(tr("Named values"), about, ownStates, back);
    else form::label("");
    if (iconButton(kIconAdd, tr("Add a name"))) {
        ParamState s;
        for (int n = 1; s.name.empty() || std::any_of(p.states.begin(), p.states.end(), [&](const ParamState& o) { return o.name == s.name; }); ++n) s.name = "state" + std::to_string(n);
        s.value = p.states.empty() ? p.min : p.states.back().value + 1.0f;
        p.max = std::max(p.max, s.value);
        p.states.push_back(std::move(s));
    }
    if (removeAt >= 0) p.states.erase(p.states.begin() + removeAt);
    if (back) p.states = base->states;
}

// ---------------------------------------------------------------- Curves

void App::drawCurveList(EventDef& e) {
    int removeAt = -1;
    const float square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x, arrow = ImGui::CalcTextSize("\xE2\x86\x92").x; // U+2192 rightwards arrow
    for (size_t i = 0; i < e.curves.size(); ++i) {
        CurveDef& c = e.curves[i];
        ImGui::PushID(static_cast<int>(i));
        const ParamDef* param = findParam(e, c.from);
        const ModulatorDef* modulator = named(&e.modulators, c.from);
        const float width = (ImGui::GetContentRegionAvail().x - square - arrow - gap * 3.0f) * 0.5f;
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo("##from", param || modulator ? c.from.c_str() : trf("%s (missing)", c.from.c_str()).c_str())) {
            const auto item = [&](const std::string& name, float lo, float hi) {
                const bool taken = name != c.from && curveOf(e, name, c.target) >= 0;
                if (!ImGui::Selectable(name.c_str(), name == c.from, taken ? ImGuiSelectableFlags_Disabled : 0) || name == c.from) return;
                // The same picture over the other range
                const float oldLo = param ? param->min : 0.0f, oldHi = param ? param->max : 1.0f;
                if (oldHi > oldLo && hi > lo)
                    for (CurvePoint& p : c.points) p.x = lo + (p.x - oldLo) / (oldHi - oldLo) * (hi - lo);
                c.from = name;
            };
            for (const ParamDef& p : e.params) item(p.name, p.min, p.max);
            for (const ModulatorDef& m : e.modulators) item(m.name, 0.0f, 1.0f);
            ImGui::EndCombo();
            param = findParam(e, c.from);
            modulator = named(&e.modulators, c.from);
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", "\xE2\x86\x92");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo("##target", targetText(e, c.target).c_str(), ImGuiComboFlags_HeightLarge)) {
            const auto item = [&](const std::string& target) {
                const bool taken = target != c.target && curveOf(e, c.from, target) >= 0;
                if (!ImGui::Selectable((targetText(e, target) + "##" + target).c_str(), target == c.target, taken ? ImGuiSelectableFlags_Disabled : 0) || target == c.target) return;
                const Target was = targetOf(e, c.target), is = targetOf(e, target);
                if (was.effect || is.effect || was.hertz() != is.hertz() || was.space() || is.space()) // hertz mean nothing as a volume
                    for (CurvePoint& p : c.points) p.y = is.start;
                c.target = target;
            };
            for (const std::string& t : curveTargets(e)) item(t);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
        const float at = param ? previewParam(e, *param) : modulator ? modulatorNow(*modulator) : NAN;
        CurveView view = viewOf(e, c.target, param ? param->min : 0.0f, param ? param->max : 1.0f, at);
        view.xName = c.from;
        view.yName = targetText(e, c.target);
        curveEditor("curve", c.points, view);
        ImGui::PopID();
    }
    if (removeAt >= 0) e.curves.erase(e.curves.begin() + removeAt);
}

// ---------------------------------------------------------------- Modulators

void App::drawModulatorList(EventDef& e, const std::vector<ModulatorDef>* baseModulators) {
    int removeAt = -1;
    for (size_t i = 0; i < e.modulators.size(); ++i) {
        ModulatorDef& m = e.modulators[i];
        const ModulatorDef* base = named(baseModulators, m.name);
        ImGui::PushID(static_cast<int>(i));
        bool remove = false, back = false;
        const bool shown = partHeader(m.name, kindName(m.kind), base && differs(&EventDef::modulators, {m}, {*base}), e.modulators.size() <= 3, remove, back);
        if (remove) removeAt = static_cast<int>(i);
        if (back) m = *base;
        if (base && base->kind != m.kind) base = nullptr; // nothing to compare line by line
        if (shown) {
            form::label(tr("Name"));
            const std::string was = m.name;
            if (partName(m.name, [&](const std::string& n) { return freeId(e, n) == n; })) renameSource(e, was, m.name, false);
            form::label(tr("Kind"));
            if (ImGui::BeginCombo("##kind", kindName(m.kind))) {
                for (const ModulatorKind k : {ModulatorKind::Lfo, ModulatorKind::Adsr, ModulatorKind::Follower})
                    if (ImGui::Selectable(kindName(k), k == m.kind) && k != m.kind) {
                        const std::string name = m.name;
                        m = defaultModulator(k);
                        m.name = name;
                        if (k == ModulatorKind::Adsr) m.attack = 0.1f, m.release = 0.3f; // all 0 would do nothing
                    }
                ImGui::EndCombo();
            }
            const auto seconds = [&](const char* name, const char* about, const char* id, float ModulatorDef::*field) {
                settingIn(m, base, name, about, field);
                ImGui::DragFloat(id, &(m.*field), 0.005f, 0.0f, 60.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
            };
            if (m.kind == ModulatorKind::Lfo) {
                settingIn(m, base, tr("Wave"), nullptr, &ModulatorDef::shape);
                if (ImGui::BeginCombo("##shape", waveText(m.shape))) {
                    for (const LfoShape s : {LfoShape::Sine, LfoShape::Triangle, LfoShape::Square, LfoShape::Saw, LfoShape::Random, LfoShape::Noise})
                        if (ImGui::Selectable(waveText(s), s == m.shape)) m.shape = s;
                    ImGui::EndCombo();
                }
                settingIn(m, base, tr("Rate"), tr("Times a second"), &ModulatorDef::rate);
                form::slider("##rate", &m.rate, 0.01f, 20.0f, "%.2f Hz", ImGuiSliderFlags_Logarithmic);
                settingIn(m, base, tr("Starts at"), tr("Where in the wave a sound begins (0 to 1)"), &ModulatorDef::phase);
                form::slider("##phase", &m.phase, 0.0f, 1.0f, "%.2f");
            } else if (m.kind == ModulatorKind::Adsr) {
                seconds(tr("Attack"), tr("From 0 up to 1"), "##attack", &ModulatorDef::attack);
                seconds(tr("Decay"), tr("From 1 down to the sustain level"), "##decay", &ModulatorDef::decay);
                settingIn(m, base, tr("Sustain"), tr("The level while the sound goes on"), &ModulatorDef::sustain);
                form::slider("##sustain", &m.sustain, 0.0f, 1.0f, "%.2f");
                seconds(tr("Release"), tr("Down to 0 after the game stops the sound"), "##release", &ModulatorDef::release);
            } else {
                settingIn(m, base, tr("Bus"), nullptr, &ModulatorDef::bus);
                busCombo("##bus", m.bus, m_file, false, true);
                settingIn(m, base, tr("From, to"), tr("Loudness of the bus that is 0, and that is 1"), &ModulatorDef::min, &ModulatorDef::max);
                ImGui::DragFloatRange2("##db", &m.min, &m.max, 0.2f, -80.0f, 12.0f, "%.1f dB", "%.1f dB", ImGuiSliderFlags_AlwaysClamp);
                seconds(tr("Attack"), tr("How fast it follows up"), "##attack", &ModulatorDef::attack);
                seconds(tr("Release"), tr("How fast it follows down"), "##release", &ModulatorDef::release);
            }
            drawModulatorGraph(m);
        }
        ImGui::PopID();
    }
    if (removeAt < 0) return;
    const std::string gone = e.modulators[static_cast<size_t>(removeAt)].name;
    e.modulators.erase(e.modulators.begin() + removeAt);
    renameSource(e, gone, {}, false);
}

// While the sound plays: what the runtime gave over the last seconds. Else the shape of it
void App::drawModulatorGraph(const ModulatorDef& m) {
    const float dpi = form::dpi(), pad = 6.0f * dpi;
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, pad * 3.0f), std::floor(48.0f * dpi)), p0 = ImGui::GetCursorScreenPos(), p1(p0.x + size.x, p0.y + size.y);
    ImGui::Dummy(size);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    const auto point = [&](float x, float y) { return ImVec2(p0.x + pad + x * (size.x - 2 * pad), p1.y - pad - std::clamp(y, 0.0f, 1.0f) * (size.y - 2 * pad)); };
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_PlotLines);
    const float now = modulatorNow(m);
    if (!std::isnan(now)) {
        const auto trail = m_trails.find(m.name);
        if (trail != m_trails.end())
            for (const auto& [time, value] : trail->second) draw->PathLineTo(point(1.0f - static_cast<float>((m_time - time) / kTrailSeconds), value));
        draw->PathStroke(color, 0, 2.0f * dpi);
        draw->AddCircleFilled(point(1.0f, now), 4.0f * dpi, color);
        ImGui::SetItemTooltip("%s", trf("now %.2f", static_cast<double>(now)).c_str());
        return;
    }
    if (m.kind == ModulatorKind::Follower) { // moves with the bus, there is no shape to draw
        const char* text = tr("Shown while the sound plays");
        const ImVec2 t = ImGui::CalcTextSize(text);
        draw->AddText(ImVec2(p0.x + (size.x - t.x) * 0.5f, p0.y + (size.y - t.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), text);
        return;
    }
    if (m.kind == ModulatorKind::Adsr) {
        const float hold = std::max((m.attack + m.decay + m.release) * 0.3f, 0.05f), all = m.attack + m.decay + hold + m.release;
        for (const ImVec2 p : {ImVec2(0.0f, m.attack > 0.0f ? 0.0f : 1.0f), ImVec2(m.attack, 1.0f), ImVec2(m.attack + m.decay, m.sustain), ImVec2(m.attack + m.decay + hold, m.sustain),
                               ImVec2(all, 0.0f)})
            draw->PathLineTo(point(p.x / all, p.y));
        draw->PathStroke(color, 0, 2.0f * dpi);
        const float stop = point((m.attack + m.decay + hold) / all, 0.0f).x;
        draw->AddLine(ImVec2(stop, p0.y + 2), ImVec2(stop, p1.y - 2), ImGui::GetColorU32(ImGuiCol_TextDisabled));
        ImGui::SetItemTooltip("%s", tr("The line is where the game stops the sound"));
        return;
    }
    constexpr int kSteps = 240; // three waves
    for (int i = 0; i <= kSteps; ++i) draw->PathLineTo(point(static_cast<float>(i) / kSteps, lfoValue(m.shape, static_cast<double>(m.phase) + 3.0 * i / kSteps)));
    draw->PathStroke(color, 0, 2.0f * dpi);
}

// ---------------------------------------------------------------- Preview

// Everything the game can tell this event: what it declares, and what it only uses
std::vector<ParamDef> App::previewParams(const EventDef& e) {
    std::vector<ParamDef> out = e.params;
    const auto used = [&](const std::string& name) {
        if (!name.empty() && std::none_of(out.begin(), out.end(), [&](const ParamDef& p) { return p.name == name; })) out.push_back(impliedParam(e, name));
    };
    used(e.param);
    for (const NodeDef& n : e.nodes)
        if (n.kind == NodeKind::Group && (n.container == Container::Switch || n.container == Container::Blend)) used(paramOf(e, &n));
    return out;
}

// What the preview says for a parameter; nothing for one that is measured, unless it is overridden
std::optional<float> App::givenParam(const ParamDef& p) const {
    if (const auto at = m_params.find(p.name); at != m_params.end()) return std::clamp(at->second, std::min(p.min, p.max), std::max(p.min, p.max));
    if (p.source == ParamSource::Game) return p.hasInitial ? p.initial : p.min;
    return std::nullopt;
}

// Its value now, for the line in a curve. NAN: unknown (measured, and nothing plays)
float App::previewParam(const EventDef& e, const ParamDef& p) const {
    if (const ValueInfo* v = liveValue(e.name, p.name, ValueKind::Parameter)) return v->value;
    if (const std::optional<float> given = givenParam(p)) return *given;
    return p.source == ParamSource::Distance && e.spatial ? std::clamp(m_distance, std::min(p.min, p.max), std::max(p.min, p.max)) : NAN;
}

float App::modulatorNow(const ModulatorDef& m) const {
    const ValueInfo* v = eventSelected() && !presetShown() ? liveValue(m_file.events[static_cast<size_t>(m_selected)].name, m.name, ValueKind::Modulator) : nullptr;
    return v ? v->value : NAN;
}

const ValueInfo* App::liveValue(const std::string& event, const std::string& name, ValueKind kind) const {
    if (presetShown() || !m_sound.active || m_sound.kind != DeckKind::Event || m_sound.name != event) return nullptr;
    const auto at = std::find_if(m_values.begin(), m_values.end(), [&](const ValueInfo& v) { return v.kind == kind && v.name == name; });
    return at == m_values.end() ? nullptr : &*at;
}

// Asks the runtime once a frame
void App::updateValues() {
    m_values.clear();
    if (m_sound.active && m_sound.kind == DeckKind::Event) m_mixer.values(m_sound.handle, m_values);
    if (m_values.empty()) m_trails.clear();
    if (m_sound.paused) return;
    for (const ValueInfo& v : m_values) {
        if (v.kind != ValueKind::Modulator) continue;
        std::deque<std::pair<double, float>>& trail = m_trails[v.name];
        trail.emplace_back(m_time, v.value);
        while (m_time - trail.front().first > kTrailSeconds) trail.pop_front();
    }
}

// Plays with the values of the preview. They go in with the play itself, since a switch picks its clip then and a parameter with a speed starts there
void App::withParams(const EventDef& e, const std::function<void(std::initializer_list<Param>)>& play) const {
    const std::vector<ParamDef> all = previewParams(e);
    Param p[16]; // a list in code has a fixed length: an empty name is no parameter
    std::fill(std::begin(p), std::end(p), Param{"", 0.0f});
    size_t n = 0;
    for (const ParamDef& d : all)
        if (const std::optional<float> v = givenParam(d); v && n < std::size(p)) p[n++] = {d.name.c_str(), *v};
    play({p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]});
}

// A line for each parameter in the Preview panel
void App::drawPreviewParams(const EventDef& e) {
    const bool playing = m_sound.active && m_sound.kind == DeckKind::Event;
    ImGui::PushID("params");
    for (const ParamDef& p : previewParams(e)) {
        ImGui::PushID(p.name.c_str());
        const bool measured = p.source != ParamSource::Game;
        const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
        float width = form::label(p.name.c_str(), measured ? sourceText(p.source) : nullptr);
        bool set = !measured || m_params.contains(p.name);
        if (measured) {
            if (checkbox("##override", &set)) {
                const float now = previewParam(e, p);
                if (set) {
                    m_params[p.name] = std::isnan(now) ? lo : now;
                    if (playing) m_mixer.setParam(m_sound.handle, p.name, m_params[p.name]);
                } else {
                    m_params.erase(p.name);
                    if (playing) { // a sound keeps what it was told, so a new one goes on from here
                        const double start = m_sound.start;
                        m_mixer.stop(m_sound.handle);
                        playEvent(m_sound.at);
                        m_sound.start = start;
                    }
                }
            }
            ImGui::SetItemTooltip("%s", tr("Give it a value here instead of the measured one"));
            ImGui::SameLine();
            width -= ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        }
        const float shown = previewParam(e, p);
        float value = set ? *givenParam(p) : std::isnan(shown) ? lo : shown;
        bool changed = false;
        ImGui::BeginDisabled(!set);
        if (!p.states.empty()) {
            const float combo = std::floor(width * 0.45f);
            const auto state = std::find_if(p.states.begin(), p.states.end(), [&](const ParamState& s) { return s.value == value; });
            ImGui::SetNextItemWidth(combo);
            if (ImGui::BeginCombo("##state", state == p.states.end() ? "-" : state->name.c_str())) {
                for (const ParamState& s : p.states)
                    if (ImGui::Selectable(s.name.c_str(), s.value == value)) {
                        value = s.value;
                        changed = true;
                    }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            width -= combo + ImGui::GetStyle().ItemSpacing.x;
        }
        ImGui::SetNextItemWidth(width);
        if (form::slider("##value", &value, lo, hi, !set && std::isnan(shown) ? "-" : hi - lo >= 100.0f ? "%.0f" : hi - lo >= 10.0f ? "%.1f" : "%.2f")) changed = true;
        ImGui::EndDisabled();
        if (changed) {
            m_params[p.name] = value;
            if (playing) m_mixer.setParam(m_sound.handle, p.name, value);
        }
        ImGui::PopID();
    }
    ImGui::PopID();
}

} // namespace mkaudio::tool
