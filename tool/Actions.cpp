// "When it plays, also ...": the actions of an event (ActionDef, "do" lines in the file)
#include "App.h"
#include "AppShared.h"

#include "Strings.h"
#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <imgui.h>
#include <algorithm>
#include <cstdio>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

// A combo of names; false until one is picked
bool nameList(const char* id, std::string& value, const std::vector<std::string>& names) {
    bool picked = false;
    if (ImGui::BeginCombo(id, value.empty() ? "-" : value.c_str())) {
        for (const std::string& n : names)
            if (ImGui::Selectable(n.c_str(), n == value)) value = n, picked = true;
        ImGui::EndCombo();
    }
    return picked;
}

bool choice(const char* id, int& index, std::initializer_list<const char*> names) {
    bool picked = false;
    if (ImGui::BeginCombo(id, names.begin()[index])) {
        for (int i = 0; i < static_cast<int>(names.size()); ++i)
            if (ImGui::Selectable(names.begin()[i], i == index)) index = i, picked = true;
        ImGui::EndCombo();
    }
    return picked;
}

} // namespace

void App::drawEventActions(EventDef& e) {
    std::string summary;
    if (!e.actions.empty()) summary = trf("%d action(s)", static_cast<int>(e.actions.size()));
    const bool own = m_base ? e.actions != m_base->actions : !e.actions.empty();
    {
        const OwnFont font(m_base && own);
        if (!form::foldSection(tr("Actions"), summary.empty() ? tr("none") : summary.c_str())) return;
    }
    if (std::any_of(m_others.begin(), m_others.end(), [&](const EventDef* o) { return o->actions != e.actions; })) {
        ImGui::TextDisabled("%s", tr("(mixed)"));
        ImGui::SetItemTooltip("%s", trf("Shown as in %s. A change goes to each of them that has the same one.", e.name.c_str()).c_str());
    }
    if (e.actions.empty()) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("Start or stop other sounds, the mix or the music when this event plays, without game code."));
        ImGui::PopTextWrapPos();
    }

    std::vector<std::string> events, snapshots, tracks{"none"};
    for (const EventDef& o : m_file.events) events.push_back(o.name);
    for (const SnapshotDef& s : m_file.snapshots)
        if (!s.output) snapshots.push_back(s.name);
    for (const MusicDef& m : m_file.music) tracks.push_back(m.name);

    const float d = form::dpi();
    int removed = -1;
    for (int i = 0; i < static_cast<int>(e.actions.size()); ++i) {
        ActionDef& a = e.actions[static_cast<size_t>(i)];
        ImGui::PushID(i);
        const float width = std::min(ImGui::GetContentRegionAvail().x, 420.0f * d), half = (width - ImGui::GetStyle().ItemSpacing.x) * 0.5f;

        int when = static_cast<int>(a.when), kind = static_cast<int>(a.kind);
        ImGui::SetNextItemWidth(half - ImGui::GetFrameHeight());
        if (choice("##when", when, {tr("When it starts"), tr("When it ends")})) {
            a.when = static_cast<ActionWhen>(when);
            if (a.when == ActionWhen::End) a.with = false;
        }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(half);
        if (choice("##kind", kind, {tr("Play event"), tr("Stop event"), tr("Snapshot"), tr("Set parameter"), tr("Music")})) {
            const ActionWhen was = a.when;
            a = {};
            a.when = was;
            a.kind = static_cast<ActionKind>(kind);
            if (a.kind == ActionKind::Snapshot) a.value = "on";
            if (a.kind == ActionKind::Set) a.value = "1";
            if (a.kind == ActionKind::Music) a.target = "none";
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removed = i;

        ImGui::SetNextItemWidth(half);
        if (a.kind == ActionKind::Play || a.kind == ActionKind::Stop) nameList("##target", a.target, events);
        else if (a.kind == ActionKind::Snapshot) nameList("##target", a.target, snapshots);
        else if (a.kind == ActionKind::Music) nameList("##target", a.target, tracks);
        else {
            char name[64];
            std::snprintf(name, sizeof(name), "%s", a.target.c_str());
            if (ImGui::InputTextWithHint("##param", tr("parameter"), name, sizeof(name)) && (name[0] == 0 || validName(name))) a.target = name;
        }
        if (a.kind == ActionKind::Snapshot) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            int on = a.value == "off" ? 1 : 0;
            if (choice("##on", on, {tr("On"), tr("Off")})) a.value = on ? "off" : "on";
        } else if (a.kind == ActionKind::Set) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            char value[64];
            std::snprintf(value, sizeof(value), "%s", a.value.c_str());
            if (ImGui::InputTextWithHint("##value", tr("number or state"), value, sizeof(value)) && validName(value)) a.value = value;
        }

        ImGui::SetNextItemWidth(half);
        ImGui::DragFloat("##after", &a.after, 0.01f, 0.0f, 600.0f, trf("after %s", "%.2f s").c_str(), ImGuiSliderFlags_AlwaysClamp);
        if (a.kind == ActionKind::Stop || (a.kind == ActionKind::Music && a.target == "none")) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            ImGui::DragFloat("##fade", &a.fade, 0.01f, 0.0f, 30.0f, trf("fade %s", "%.2f s").c_str(), ImGuiSliderFlags_AlwaysClamp);
        } else if (a.kind == ActionKind::Play && a.when == ActionWhen::Start) {
            ImGui::SameLine();
            checkbox(tr("Stays with it"), &a.with);
            ImGui::SetItemTooltip("%s", tr("It follows this sound's position and stops when this sound is over."));
        }
        ImGui::Spacing();
        ImGui::PopID();
    }
    if (removed >= 0) e.actions.erase(e.actions.begin() + removed);
    if (ImGui::Button(tr("Add action"))) e.actions.emplace_back(); // without a target it isn't written
}

} // namespace mkaudio::tool
