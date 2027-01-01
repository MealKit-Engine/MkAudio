// The Mix panel of App (App.h): snapshots with the values they set, output presets (snapshots only the player's settings turn on), reverb to try.
#include "App.h"
#include "AppShared.h"
#include "CurveEditor.h"
#include "EffectEditor.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

const char* outputText(OutputTemplate t) { return t == OutputTemplate::Headphones ? tr("Add headphones") : t == OutputTemplate::Tv ? tr("Add TV") : tr("Add night"); }
const char* outputAbout(OutputTemplate t) {
    return t == OutputTemplate::Headphones ? tr("A little of each side on the other, as with speakers")
           : t == OutputTemplate::Tv       ? tr("Small speakers across a room: quieter and louder closer together, clear voices")
                                           : tr("Quiet sounds up, loud ones down, less bass: nobody wakes up");
}

// All a snapshot can set of a bus, inside a menu or combo. What it sets already is off, except `now`
bool whatItems(SnapshotDef& s, const BusDef& bus, const std::string& now, std::string& picked) {
    bool any = false;
    const auto item = [&](const std::string& what) {
        const bool taken = what != now && setIn(s, bus.name, what);
        if (ImGui::Selectable((whatText(bus, what) + "##" + what).c_str(), what == now, taken ? ImGuiSelectableFlags_Disabled : 0)) picked = what, any = true;
    };
    for (const EffectDef& d : bus.effects) {
        item(d.id + ".on");
        for (const EffectKey& k : effectKeys(d.kind)) item(d.id + "." + k.name);
        ImGui::Separator();
    }
    for (const SendDef& d : bus.sends) item("send." + d.bus);
    if (!bus.sends.empty()) ImGui::Separator();
    for (const BusKey& k : busKeys())
        if (bus.echoTime > 0.0f || std::string_view(k.key.name).rfind("echo", 0) != 0) item(k.key.name); // a snapshot can't turn the echo on
    return any;
}

// What a curve of a bus can move; of a snapshot there is only its intensity
std::vector<std::string> valueTargets(const BusDef* bus) {
    if (!bus) return {"intensity"};
    std::vector<std::string> out{"volume", "lowpass"};
    for (const SendDef& d : bus->sends) out.push_back("send." + d.bus);
    for (const EffectDef& d : bus->effects) {
        out.push_back(d.id + ".on");
        for (const EffectKey& k : effectKeys(d.kind)) out.push_back(d.id + "." + k.name);
    }
    for (const BusKey& k : busKeys())
        if (bus->echoTime > 0.0f || std::string_view(k.key.name).rfind("echo", 0) != 0) out.push_back(k.key.name);
    return out;
}

std::string valueText(const BusDef* bus, const std::string& target) {
    if (target == "intensity") return tr("Intensity");
    if (target == "volume") return tr("volume");
    if (target == "lowpass") return tr("low-pass");
    return bus ? whatText(*bus, target) : target;
}

// The graph of a curve to `target`, and `now`: what a new one lies at
CurveView valueView(const BusDef* bus, const std::string& target, const ParamDef& p, float at, float& now) {
    CurveView v{.xMin = p.min, .xMax = p.max > p.min ? p.max : p.min + 1.0f, .at = at};
    now = 1.0f;
    v.yMax = target == "volume" || target.starts_with("send.") ? 1.5f : 1.0f;
    if (target.starts_with("send.")) v.yFormat = "x %.2f";
    if (!bus || target == "volume" || target.starts_with("send.")) return v;
    if (target == "lowpass") {
        v.yMax = now = 20000.0f;
        v.logFrom = 20.0f;
        v.offAtZero = true;
        v.yFormat = "%.0f Hz";
        return v;
    }
    BusDef copy = *bus;
    const SetTarget t = setTarget(copy, target);
    if (!t.known()) return v;
    now = t.now();
    if (t.on) return v;
    v.yMin = v.yLeast = t.key.min;
    v.yMax = t.key.max;
    if (t.key.log) v.logFrom = std::max(t.key.min, std::string_view(t.key.unit) == "Hz" && t.key.min <= 0.0f ? 20.0f : t.key.max * 1e-3f);
    v.offAtZero = t.key.min <= 0.0f && std::string_view(t.key.unit) == "Hz";
    v.yFormat = unitFormat(t.key);
    return v;
}

// A curve that changes nothing yet; of a snapshot: from none of it to all
CurveDef newCurve(const BusDef* bus, const ParamDef& p, const std::string& target) {
    float now = 1.0f;
    const CurveView v = valueView(bus, target, p, NAN, now);
    return {p.name, target, {{v.xMin, bus ? now : 0.0f, CurveShape::Linear}, {v.xMax, now, CurveShape::Linear}}};
}

std::string freeValueName(const std::vector<ParamDef>& params) {
    std::string name = "value";
    for (int n = 2; std::any_of(params.begin(), params.end(), [&](const ParamDef& p) { return p.name == name; }); ++n) name = "value" + std::to_string(n);
    return name;
}

} // namespace

void App::renameSnapshot(const std::string& from, const std::string& to) {
    renameActionTargets(m_file, ActionKind::Snapshot, from, to);
    for (std::string* name : {&m_recording, &m_output})
        if (*name == from) *name = to;
    // The mixer keeps by name what is on, and how much of it. An output preset follows m_output
    const bool output = std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& s) { return s.name == to && s.output; });
    if (!m_audio || output) return;
    std::vector<SnapshotInfo> live;
    m_mixer.snapshots(live);
    for (const SnapshotInfo& l : live) {
        if (l.name != from) continue;
        m_mixer.setSnapshotIntensity(to, l.intensity);
        m_mixer.setSnapshot(to, l.on);
        m_mixer.setSnapshotIntensity(from, 1.0f);
        m_mixer.setSnapshot(from, false);
    }
}

// Once a frame, after the mixer has the file. Loudness is measured without it: that is what the file sounds like
void App::applyOutput() {
    const bool there = std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [this](const SnapshotDef& s) { return s.output && s.name == m_output; });
    if (!there) m_output.clear();
    recording(); // ends when its output preset isn't the one that is heard
    const std::string want = m_loudnessShown ? std::string() : m_output;
    if (m_audio && m_mixer.output() != want) m_mixer.setOutput(want);
}

// The values it sets: bus, what, and to what
void App::drawSets(SnapshotDef& s) {
    const float d = form::dpi(), gap = ImGui::GetStyle().ItemSpacing.x, square = ImGui::GetFrameHeight();
    const float room = std::min(ImGui::GetContentRegionAvail().x, 560.0f * d);
    const bool wide = room >= 380.0f * d; // else each in two lines
    int removeAt = -1;
    for (size_t i = 0; i < s.sets.size(); ++i) {
        SnapshotSet& x = s.sets[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(wide ? room * 0.22f : room * 0.4f);
        BusDef bus = busOf(m_file, x.bus);
        if (ImGui::BeginCombo("##bus", x.bus.c_str())) {
            for (const std::string& n : busNames(m_file)) {
                const bool same = n != x.bus && setIn(s, n, x.what);
                if (ImGui::Selectable(n.c_str(), n == x.bus, same ? ImGuiSelectableFlags_Disabled : 0)) x.bus = n;
            }
            ImGui::EndCombo();
            bus = busOf(m_file, x.bus);
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(wide ? room * 0.36f : room * 0.6f - gap);
        const bool known = setTarget(bus, x.what).known() && knownBus(m_file, x.bus);
        if (ImGui::BeginCombo("##what", known ? whatText(bus, x.what).c_str() : trf("%s (missing)", x.what.c_str()).c_str(), ImGuiComboFlags_HeightLarge)) {
            std::string picked;
            if (whatItems(s, bus, x.what, picked) && picked != x.what) {
                x.what = picked;
                x.value = setTarget(bus, picked).now();
            }
            ImGui::EndCombo();
        }
        const SetTarget target = setTarget(bus, x.what);
        if (wide) ImGui::SameLine();
        const float value = wide ? room * 0.42f - gap * 3.0f - square : room - square - gap;
        ImGui::SetNextItemWidth(value);
        if (target.on) {
            bool on = x.value >= 0.5f;
            const float x0 = ImGui::GetCursorPosX();
            if (checkbox(on ? tr("on") : tr("off"), &on)) x.value = on ? 1.0f : 0.0f;
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetCursorPosX(x0 + value + gap);
        } else {
            if (target.send) gainSlider("##value", x.value);
            else if (target.known()) {
                EffectKey key = target.key;
                key.initial = target.now(); // a double-click: what the bus has
                keySlider("##value", key, x.value);
            } else ImGui::DragFloat("##value", &x.value, 0.01f, 0.0f, 0.0f, "%.4g");
            ImGui::SameLine();
        }
        if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (removeAt >= 0) s.sets.erase(s.sets.begin() + removeAt);
}

void App::drawSnapshot(size_t index, const SnapshotInfo* now) {
    SnapshotDef& s = m_file.snapshots[index];
    const ImGuiStyle& style = ImGui::GetStyle();
    const float d = form::dpi();
    const bool open = ImGui::TreeNodeEx("##snap", m_file.snapshots.size() <= 4 ? ImGuiTreeNodeFlags_DefaultOpen : 0, "%s", s.name.c_str());
    if (ImGui::BeginPopupContextItem("##snapMenu")) {
        if (ImGui::MenuItem(tr("Where it is used..."))) showUses(UseKind::Snapshot, s.name);
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    {   // On or off, how far its fade is, and delete at the right end
        const float bar = 80.0f * d, square = ImGui::GetFrameHeight();
        const char* const word = s.output ? tr("listen") : tr("preview");
        const float check = square + style.ItemInnerSpacing.x + ImGui::CalcTextSize(word).x;
        const float room = ImGui::GetContentRegionAvail().x, needed = square + (m_audio ? check + bar + style.ItemSpacing.x * 2.0f : 0.0f);
        const bool showBar = m_audio && room >= needed;
        const float width = needed - (m_audio && !showBar ? bar + style.ItemSpacing.x : 0.0f);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(room - width, 0.0f));
        if (m_audio) {
            bool on = s.output ? m_output == s.name : m_mixer.snapshot(s.name);
            const bool moved = !s.output && std::any_of(s.curves.begin(), s.curves.end(), [](const CurveDef& c) { return c.target == "intensity"; });
            ImGui::BeginDisabled(moved); // the game value has it
            const bool clicked = checkbox(word, &on);
            ImGui::EndDisabled();
            if (clicked) {
                if (s.output) m_output = on ? s.name : std::string();
                else m_mixer.setSnapshot(s.name, on);
                if (!on && m_recording == s.name) m_recording.clear(); // unheard edits would surprise
            }
            ImGui::SameLine();
            if (showBar) {
                ImGui::ProgressBar(now ? now->weight : 0.0f, ImVec2(bar, 0), "");
                ImGui::SameLine();
            }
        }
        if (iconButton(kIconRemove, s.output ? tr("Delete output preset") : tr("Delete snapshot"), false, s.output ? tr("With the effects on master that only it turns on") : nullptr))
            m_busOp = [this, name = s.name] { dropSnapshot(m_file, name); };
    }
    if (!open) return;
    if (std::any_of(s.curves.begin(), s.curves.end(), [](const CurveDef& c) { return c.target == "intensity"; }) && !s.output) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("A game value moves its intensity (below, under Game values): it is on by itself."));
        ImGui::PopTextWrapPos();
    }
    std::string error;
    const std::string was = s.name;
    if (nameField((std::string(tr("Name")) + "##snap").c_str(), s.name, m_snapRename, sizeof(m_snapRename), m_snapRenaming, static_cast<int>(index),
                  [&](const std::string& n) {
                      return std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& o) { return &o != &s && o.name == n; });
                  },
                  error)) {
        const std::string name = std::exchange(s.name, was);
        if (askRename(UseKind::Snapshot, was, name)) {
            s.name = name;
            renameSnapshot(was, name);
        }
    }
    if (!error.empty()) notify(error, true);
    form::label(tr("Fade"));
    ImGui::DragFloat("##fade", &s.fade, 0.01f, 0.0f, 10.0f, "%.2f s");
    if (!s.output) {
        form::label(tr("Priority"), tr("Where two that are on set the same, only the higher one is heard. Equal ones: the volumes multiply."));
        ImGui::DragInt("##priority", &s.priority, 0.1f, -100, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
        if (m_audio && now) {
            form::label(tr("Intensity"), tr("How much of it is heard. Only to listen here, the game sets its own (setSnapshotIntensity)."));
            float amount = now->intensity;
            if (form::slider("##intensity", &amount, 0.0f, 1.0f, "%.2f")) m_mixer.setSnapshotIntensity(s.name, amount);
        }
    }
    int removeBus = -1;
    for (size_t k = 0; k < s.buses.size(); ++k) {
        SnapshotBus& sb = s.buses[k];
        ImGui::PushID(static_cast<int>(k));
        // One bus value per row: the bus in the name column, its volume and low-pass side by side, remove at the end
        const float column = form::labelWidth();
        ImGui::SetNextItemWidth(column > 0.0f ? column - style.ItemSpacing.x : -FLT_MIN);
        busCombo("##bus", sb.bus, m_file, false, true);
        if (column > 0.0f) ImGui::SameLine();
        const float rest = std::min(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - style.ItemSpacing.x * 2.0f, form::kValueWidth * 1.3f * d);
        ImGui::SetNextItemWidth(rest * 0.5f);
        volumeSlider("##volume", sb.volume, 1.5f, tr("volume"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(rest * 0.5f);
        form::slider("##lowpass", &sb.lowpass, 0.0f, 20000.0f, sb.lowpass > 0.0f ? tr("low-pass %.0f Hz") : tr("low-pass off"), ImGuiSliderFlags_Logarithmic);
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove bus value"))) removeBus = static_cast<int>(k);
        ImGui::PopID();
    }
    if (removeBus >= 0) s.buses.erase(s.buses.begin() + removeBus);
    ImGui::PushID("sets");
    drawSets(s);
    ImGui::PopID();
    if (ImGui::Button(tr("Add a value"))) ImGui::OpenPopup("addValue");
    if (ImGui::BeginPopup("addValue")) {
        std::vector<std::string> without = busNames(m_file); // one row for each bus, music first
        std::erase_if(without, [&](const std::string& n) { return std::any_of(s.buses.begin(), s.buses.end(), [&](const SnapshotBus& b) { return b.bus == n; }); });
        const bool music = std::find(without.begin(), without.end(), "music") != without.end();
        if (ImGui::MenuItem(tr("Volume and low-pass of a bus"), nullptr, false, !without.empty())) s.buses.push_back({music ? std::string("music") : without.front(), 1.0f, 0.0f});
        ImGui::Separator();
        for (const std::string& n : busNames(m_file)) {
            if (!ImGui::BeginMenu(n.c_str())) continue;
            BusDef bus = busOf(m_file, n);
            std::string what;
            if (whatItems(s, bus, {}, what)) {
                const SetTarget target = setTarget(bus, what);
                putSet(s, n, what, target.on ? 1.0f - target.now() : target.now());
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool recordingThis = m_recording == s.name;
    if (recordingThis) ImGui::PushStyleColor(ImGuiCol_Button, mkkit::warning()), ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mkkit::warning()), ImGui::PushStyleColor(ImGuiCol_Text, mkkit::gray(2));
    if (ImGui::Button(recordingThis ? tr("Done") : tr("Set from here"))) {
        if (recordingThis) m_recording.clear();
        else record(s.name);
    }
    if (recordingThis) ImGui::PopStyleColor(3);
    ImGui::SetItemTooltip("%s", tr("While it is on, what you move in the Buses panel (faders, sends, effect values) goes into this snapshot instead of the bus."));
    ImGui::TreePop();
}

void App::drawValuesOf(std::vector<ParamDef>& params, std::vector<CurveDef>& curves, const BusDef* bus) {
    int removeParam = -1, removeCurve = -1;
    for (size_t i = 0; i < params.size(); ++i) {
        ParamDef& p = params[i];
        ImGui::PushID(static_cast<int>(i));
        form::label(tr("Name"), tr("What the game calls it: setGlobalParam, or a reaction of the Feedback table with this global parameter."));
        std::string name = p.name, error;
        if (idField(name, [&](const std::string& n) { return std::none_of(params.begin(), params.end(), [&](const ParamDef& o) { return o.name == n; }); }, error)) {
            for (CurveDef& c : curves)
                if (c.from == p.name) c.from = name;
            p.name = name;
        }
        if (!error.empty()) notify(error, true);
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeParam = static_cast<int>(i);
        form::label(tr("Range"));
        ImGui::DragFloatRange2("##range", &p.min, &p.max, 0.05f);
        const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
        form::label(tr("Default"), tr("What it is until the game says something."));
        float initial = p.hasInitial ? p.initial : lo;
        if (ImGui::DragFloat("##default", &initial, (hi - lo) * 0.005f + 0.001f, lo, hi, "%.2f")) p.initial = initial, p.hasInitial = true;
        form::label(tr("Speed"), tr("How far it moves a second toward what the game says. 0: at once."));
        ImGui::DragFloat("##speed", &p.speed, 0.05f, 0.0f, 1000.0f, p.speed > 0.0f ? "%.2f" : tr("at once"));
        if (m_audio) {
            form::label(tr("Try it"), tr("Only to listen here, the game sets its own."));
            const auto at = m_gameValues.find(p.name);
            float value = at != m_gameValues.end() ? at->second : initial;
            if (form::slider("##try", &value, lo, hi, "%.2f")) {
                m_gameValues[p.name] = value;
                m_mixer.setGlobalParam(p.name, value);
            }
        }
        ImGui::PopID();
    }
    const std::vector<std::string> targets = valueTargets(bus);
    for (size_t i = 0; i < curves.size(); ++i) {
        CurveDef& c = curves[i];
        ImGui::PushID(static_cast<int>(1000 + i));
        const auto taken = [&](const std::string& from, const std::string& target) {
            for (size_t k = 0; k < curves.size(); ++k)
                if (k != i && curves[k].from == from && curves[k].target == target) return true;
            return false;
        };
        const auto p = std::find_if(params.begin(), params.end(), [&](const ParamDef& d) { return d.name == c.from; });
        const float room = std::min(ImGui::GetContentRegionAvail().x, 560.0f * form::dpi()) - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x * 2.0f;
        ImGui::SetNextItemWidth(room * 0.4f);
        if (ImGui::BeginCombo("##from", c.from.c_str())) {
            for (const ParamDef& d : params)
                if (ImGui::Selectable(d.name.c_str(), d.name == c.from, taken(d.name, c.target) ? ImGuiSelectableFlags_Disabled : 0)) c.from = d.name;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(room * 0.6f);
        const bool known = std::find(targets.begin(), targets.end(), c.target) != targets.end();
        if (ImGui::BeginCombo("##target", known ? valueText(bus, c.target).c_str() : trf("%s (missing)", c.target.c_str()).c_str(), ImGuiComboFlags_HeightLarge)) {
            for (const std::string& t : targets)
                if (ImGui::Selectable((valueText(bus, t) + "##" + t).c_str(), t == c.target, taken(c.from, t) ? ImGuiSelectableFlags_Disabled : 0) && t != c.target && p != params.end())
                    c = newCurve(bus, *p, t);
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeCurve = static_cast<int>(i);
        if (p != params.end()) {
            float now = 1.0f;
            const auto tried = m_gameValues.find(p->name);
            const CurveView view = valueView(bus, c.target, *p, tried != m_gameValues.end() ? tried->second : p->hasInitial ? p->initial : p->min, now);
            curveEditor("curve", c.points, view);
        }
        ImGui::PopID();
    }
    if (removeCurve >= 0) curves.erase(curves.begin() + removeCurve);
    if (removeParam >= 0) {
        const std::string gone = params[static_cast<size_t>(removeParam)].name;
        std::erase_if(curves, [&](const CurveDef& c) { return c.from == gone; });
        params.erase(params.begin() + removeParam);
    }
    if (ImGui::Button(tr("Add parameter"))) {
        ParamDef p;
        p.name = freeValueName(params);
        params.push_back(std::move(p));
    }
    // The first parameter and target that have no curve yet
    const ParamDef* from = nullptr;
    std::string target;
    for (const ParamDef& p : params)
        for (const std::string& t : targets)
            if (!from && std::none_of(curves.begin(), curves.end(), [&](const CurveDef& c) { return c.from == p.name && c.target == t; })) from = &p, target = t;
    ImGui::SameLine();
    ImGui::BeginDisabled(!from);
    if (ImGui::Button(tr("Add curve")) && from) curves.push_back(newCurve(bus, *from, target));
    ImGui::EndDisabled();
}

// Buses and snapshots that game values move, without code of the game
void App::drawValues() {
    form::section(tr("Game values"));
    const auto moved = [](const auto& d) { return !d.params.empty() || !d.curves.empty(); };
    for (size_t i = 0; i < m_file.buses.size(); ++i) {
        BusDef& b = m_file.buses[i];
        if (!moved(b)) continue;
        ImGui::PushID(static_cast<int>(i));
        if (ImGui::TreeNodeEx("##bus", ImGuiTreeNodeFlags_DefaultOpen, "%s", trf("Bus %s", b.name.c_str()).c_str())) {
            drawValuesOf(b.params, b.curves, &b);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    for (size_t i = 0; i < m_file.snapshots.size(); ++i) {
        SnapshotDef& s = m_file.snapshots[i];
        if (!moved(s) || s.output) continue;
        ImGui::PushID(static_cast<int>(10000 + i));
        if (ImGui::TreeNodeEx("##snapshot", ImGuiTreeNodeFlags_DefaultOpen, "%s", trf("Snapshot %s", s.name.c_str()).c_str())) {
            drawValuesOf(s.params, s.curves, nullptr);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (ImGui::Button(tr("Move by a game value..."))) ImGui::OpenPopup("addGameValue");
    ImGui::SetItemTooltip("%s", tr("A value of the game moves the volume, an effect or a send of a bus, or how much of a snapshot is heard: no code of the game's for the sound."));
    if (!ImGui::BeginPopup("addGameValue")) return;
    const auto first = [](std::vector<ParamDef>& params, std::vector<CurveDef>& curves, const BusDef* bus, const std::string& target) {
        ParamDef p;
        p.name = freeValueName(params);
        params.push_back(p);
        curves.push_back(newCurve(bus, p, target));
    };
    if (ImGui::BeginMenu(tr("A bus"))) {
        for (const std::string& n : busNames(m_file))
            if (const BusDef* b = busIn(std::as_const(m_file), n); ImGui::MenuItem(n.c_str(), nullptr, false, !b || !moved(*b))) {
                BusDef& made = makeBus(m_file, n);
                first(made.params, made.curves, &made, "volume");
            }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("A snapshot"), std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [](const SnapshotDef& s) { return !s.output; }))) {
        for (SnapshotDef& s : m_file.snapshots)
            if (!s.output && ImGui::MenuItem(s.name.c_str(), nullptr, false, !moved(s))) first(s.params, s.curves, nullptr, "intensity");
        ImGui::EndMenu();
    }
    ImGui::EndPopup();
}

// Presets of the player's settings: headphones, TV, night
void App::drawOutput() {
    form::section(tr("Output"));
    if (m_audio) {
        form::label(tr("Listen through"), tr("One at a time, after all snapshots. In the game the player picks it (setOutput)."));
        if (ImGui::BeginCombo("##output", m_output.empty() ? tr("(none)") : m_output.c_str())) {
            if (ImGui::Selectable(tr("(none)"), m_output.empty())) m_output.clear();
            for (const SnapshotDef& s : m_file.snapshots)
                if (s.output && ImGui::Selectable(s.name.c_str(), s.name == m_output)) m_output = s.name;
            ImGui::EndCombo();
        }
        if (m_loudnessShown && !m_output.empty()) {
            form::label("");
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(mkkit::warning(), "%s", tr("Off while the Loudness panel shows."));
            ImGui::PopTextWrapPos();
        }
    }
    bool first = true;
    for (const OutputTemplate t : {OutputTemplate::Headphones, OutputTemplate::Tv, OutputTemplate::Night}) {
        const char* text = outputText(t);
        if (!std::exchange(first, false)) form::sameLineIfFits(ImGui::CalcTextSize(text).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        const bool there = std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& s) { return s.output && s.name == kOutputNames[static_cast<size_t>(t)]; });
        ImGui::BeginDisabled(there);
        if (ImGui::Button(text)) {
            bool limiter = false;
            const std::string name = addOutput(m_file, t, limiter);
            if (name.empty()) {
                notify(trf("%s has no room: at most %d effects", "master", static_cast<int>(kMaxBusEffects)), true);
            } else {
                m_output = name;
                notify(trf("Added the output preset %s. Its effects are on master and off until it is chosen.", name.c_str()) +
                       (limiter ? std::string("\n") + tr("The limiter of master is on now: the preset can make it louder than 0 dB.") : std::string()));
            }
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", there ? tr("It is there already") : outputAbout(t));
    }
}

void App::drawMix() {
    bool* open = m_shell.dock.panel("Mix"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    ImGui::Begin(panelTitle(kIconVolume, "Mix").c_str(), open);
    std::vector<SnapshotInfo> live;
    if (m_audio) m_mixer.snapshots(live);
    const auto list = [&](bool output) {
        for (size_t i = 0; i < m_file.snapshots.size(); ++i) {
            if (m_file.snapshots[i].output != output) continue;
            const auto now = std::find_if(live.begin(), live.end(), [&](const SnapshotInfo& l) { return l.name == m_file.snapshots[i].name; });
            ImGui::PushID(static_cast<int>(i));
            drawSnapshot(i, now == live.end() ? nullptr : &*now);
            ImGui::PopID();
        }
    };
    form::section(tr("Snapshots"));
    list(false);
    if (iconButton(kIconAdd, tr("New snapshot"))) {
        SnapshotDef s;
        int n = 1;
        do s.name = "snapshot" + std::to_string(n++);
        while (std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& o) { return o.name == s.name; }));
        m_file.snapshots.push_back(s);
    }
    ImGui::SetItemTooltip("%s\n%s", tr("New snapshot"), tr("Bus values applied while a snapshot is on (game code: ctx.audio.setSnapshot(\"pause\", true))."));

    drawOutput();
    list(true);
    drawValues();

    if (m_audio) {
        form::section(tr("Reverb preview"));
        bool changed = false;
        form::label(tr("Room size"));
        changed |= form::slider("##room", &m_reverb.roomSize, 0.0f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("%s", tr("Reverb values come from reverb zones in the scene. Try them here on buses with reverb on (Buses window)."));
        form::label(tr("Damping"));
        changed |= form::slider("##damping", &m_reverb.damping, 0.0f, 1.0f, "%.2f");
        form::label(tr("Wet"));
        changed |= form::slider("##wet", &m_reverb.wet, 0.0f, 1.0f, "%.2f");
        form::label(tr("Width"));
        changed |= form::slider("##width", &m_reverb.width, 0.0f, 1.0f, "%.2f");
        if (changed) m_mixer.setReverb(m_reverb, 0.05f);
    }
    ImGui::End();
}

} // namespace mkaudio::tool
