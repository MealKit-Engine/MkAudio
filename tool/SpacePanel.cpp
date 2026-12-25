// Space in App (App.h): the Space section of the Event panel (distance, size, cone, curves by distance, walls), what the preview does with them, the
// Materials panel, and where sounds are in the Profiler. Edits without drawing are in Space.h.
#include "App.h"
#include "AppShared.h"
#include "CurveEditor.h"
#include "Space.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr float kDegrees = 180.0f / IM_PI;

ImU32 faded(ImVec4 color, float alpha) {
    color.w *= alpha;
    return ImGui::GetColorU32(color);
}

// Hz of a low-pass, 0: off
bool lowpassSlider(const char* id, float* hz) { return form::slider(id, hz, 0.0f, 20000.0f, *hz > 0.0f ? tr("%.0f Hz") : tr("off"), ImGuiSliderFlags_Logarithmic); }

float wrapped(float radians) { return std::remainder(radians, 2.0f * IM_PI); }

} // namespace

// ---------------------------------------------------------------- The Space section of the Event panel

void App::drawSpace(EventDef& e) {
    const bool ownAny = own(e, &EventDef::spatial, &EventDef::minDistance, &EventDef::maxDistance, &EventDef::falloff, &EventDef::doppler, &EventDef::occlusionVolume, &EventDef::occlusionLowpass,
                            &EventDef::scatterMin, &EventDef::scatterMax, &EventDef::scatterHeight, &EventDef::size, &EventDef::coneInner, &EventDef::coneOuter, &EventDef::coneVolume,
                            &EventDef::coneLowpass);
    bool shown = false;
    {
        const OwnFont font(ownAny);
        const std::string about = e.spatial ? trf("%.0f to %.0f m", static_cast<double>(e.minDistance), static_cast<double>(e.maxDistance)) : std::string(tr("2D"));
        shown = form::foldSection(tr("Space"), about.c_str(), true);
    }
    if (!shown) return;
    ImGui::PushID("space");
    setting(e, tr("Plays"), tr("2D: the same wherever the listener is. 3D: from a place in the world"), &EventDef::spatial);
    form::beginSegments();
    if (form::segment("2D", !e.spatial)) e.spatial = false;
    if (form::segment("3D", e.spatial)) e.spatial = true;
    form::endSegments();
    if (!e.spatial) {
        ImGui::PopID();
        return;
    }
    setting(e, tr("Distance (full, silent)"), nullptr, &EventDef::minDistance, &EventDef::maxDistance);
    ImGui::DragFloatRange2("##distance", &e.minDistance, &e.maxDistance, 0.1f, 0.0f, 1000.0f, "%.1f m", "%.1f m");
    setting(e, tr("Falloff"), nullptr, &EventDef::falloff);
    int falloff = static_cast<int>(e.falloff);
    const char* falloffs[] = {tr("even"), tr("natural"), tr("steep")};
    if (ImGui::Combo("##falloff", &falloff, falloffs, 3)) e.falloff = static_cast<Falloff>(falloff);
    ImGui::SetItemTooltip("%s", e.falloff == Falloff::Linear    ? tr("quieter by the same amount every meter")
                                : e.falloff == Falloff::Inverse ? tr("like in the open air: fast near the sound, then a long quiet tail")
                                                                : tr("faster than even at first, and a soft end"));
    attenuationPlot(e.falloff, e.minDistance, e.maxDistance, m_distance);
    drawDistanceCurves(e);
    setting(e, tr("Size"), tr("Radius. Near a large sound it comes from all around: a river, an engine, a crowd. The volume stays as the distance says."), &EventDef::size);
    if (ImGui::DragFloat("##size", &e.size, 0.05f, 0.0f, 100.0f, e.size > 0.0f ? "%.1f m" : tr("a point"), ImGuiSliderFlags_AlwaysClamp)) dragged(e.size, 10.0f);
    drawCone(e);
    setting(e, tr("Doppler"), tr("The pitch rises as the sound and the listener come closer and falls as they part (1 = real)"), &EventDef::doppler);
    form::slider("##doppler", &e.doppler, 0.0f, 4.0f, e.doppler > 0.0f ? "%.2f" : tr("off"));
    const float width = setting(e, tr("Behind a wall"), tr("Fully blocked. A wall of a material (Materials panel) uses its values instead."), &EventDef::occlusionVolume, &EventDef::occlusionLowpass);
    const float half = (width - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    ImGui::SetNextItemWidth(half);
    form::slider("##occlusionVolume", &e.occlusionVolume, 0.0f, 1.0f, "%.2f");
    ImGui::SetItemTooltip("%s", tr("Behind a wall: volume"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(half);
    lowpassSlider("##occlusionLowpass", &e.occlusionLowpass);
    ImGui::SetItemTooltip("%s", tr("Behind a wall: low-pass"));
    setting(e, tr("Scatter around"), tr("Each time it plays from a random place around where the game put it, this far away: leaves, birds, creaks. A repeating event moves each time."),
            &EventDef::scatterMin, &EventDef::scatterMax);
    if (ImGui::DragFloatRange2("##scatter", &e.scatterMin, &e.scatterMax, 0.05f, 0.0f, 1000.0f, "%.1f m", "%.1f m", ImGuiSliderFlags_AlwaysClamp)) {
        dragged(e.scatterMin, 10.0f);
        dragged(e.scatterMax, 10.0f);
    }
    if (e.scatterMax > 0.0f || e.scatterHeight > 0.0f) {
        setting(e, tr("Up and down"), tr("Up to this much higher or lower"), &EventDef::scatterHeight);
        if (ImGui::DragFloat("##scatterHeight", &e.scatterHeight, 0.05f, 0.0f, 1000.0f, "\xC2\xB1 %.1f m", ImGuiSliderFlags_AlwaysClamp)) dragged(e.scatterHeight, 10.0f);
    }
    ImGui::PopID();
}

// Ready curves of a parameter that measures the distance. They are edited in the Parameters section
void App::drawDistanceCurves(EventDef& e) {
    form::label("");
    if (ImGui::Button(tr("Distance curves"))) ImGui::OpenPopup("##distanceCurves");
    ImGui::SetItemTooltip("%s", tr("Adds a curve by distance to the Parameters section below"));
    if (!ImGui::BeginPopup("##distanceCurves")) return;
    const auto item = [&](const char* text, const char* about, const std::string& target) {
        const bool there = hasDistanceCurve(e, target);
        if (ImGui::MenuItem((std::string(text) + "##" + target).c_str(), nullptr, false, !there)) addDistanceCurve(e, target);
        ImGui::SetItemTooltip("%s", there ? tr("It is there already") : about);
    };
    item(tr("Duller far away"), tr("Low-pass: air takes the highs"), "lowpass");
    item(tr("No direction up close"), tr("From 2D right beside it to 3D a few meters away"), "flat");
    item(tr("Wide up close"), tr("Spread: from all around to a point"), "spread");
    for (const SendDef& s : e.sends) item(trf("More in %s far away", s.bus.c_str()).c_str(), tr("Times the amount of the send"), "send." + s.bus);
    if (e.sends.empty()) {
        ImGui::MenuItem(tr("More reverb far away"), nullptr, false, false);
        ImGui::SetItemTooltip("%s", tr("Give the event a send to a bus with a reverb first (Effects)"));
    }
    ImGui::EndPopup();
}

// Where it is loud: all of it inside the inner angle, the values below outside the outer one. The dial is seen from above, the front is up
void App::drawCone(EventDef& e) {
    setting(e, tr("Cone"), tr("Louder in front of it: a voice, a loudspeaker. It needs setDirection in game code, without it the sound has no front."), &EventDef::coneInner, &EventDef::coneOuter,
            &EventDef::coneVolume, &EventDef::coneLowpass);
    bool cone = hasCone(e);
    if (checkbox("##cone", &cone)) {
        e.coneInner = cone ? 90.0f : 360.0f, e.coneOuter = cone ? 200.0f : 360.0f;
        if (cone && e.coneVolume == 1.0f && e.coneLowpass == 0.0f) e.coneVolume = 0.3f; // else nothing would be heard of it
        if (!cone) e.coneVolume = 1.0f, e.coneLowpass = 0.0f;
    }
    if (!cone) return;

    // ---- The dial
    const float d = form::dpi(), side = std::min(ImGui::GetContentRegionAvail().x, 132.0f * d), radius = side * 0.5f - 8.0f * d;
    form::label("");
    const ImVec2 min = ImGui::GetCursorScreenPos(), middle(min.x + side * 0.5f, min.y + side * 0.5f), mouse = ImGui::GetIO().MousePos;
    ImGui::InvisibleButton("##dial", ImVec2(side, side));
    const float away = std::fabs(std::atan2(mouse.x - middle.x, middle.y - mouse.y)) * kDegrees * 2.0f; // the whole angle under the mouse
    const bool outer = ImGui::IsItemActive() ? m_coneOuter : std::fabs(away - e.coneOuter) < std::fabs(away - e.coneInner) || (e.coneInner == e.coneOuter && away > e.coneOuter);
    if (ImGui::IsItemActivated()) m_coneOuter = outer;
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f)) setConeAngle(e, m_coneOuter, ImGui::GetIO().KeyShift ? std::round(away / 15.0f) * 15.0f : away);
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("%s", outer ? trf("Outer angle: %.0f\xC2\xB0", static_cast<double>(e.coneOuter)).c_str() : trf("Inner angle: %.0f\xC2\xB0", static_cast<double>(e.coneInner)).c_str());
    }
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddCircleFilled(middle, radius, ImGui::GetColorU32(ImGuiCol_FrameBg));
    const auto wedge = [&](float degrees, ImU32 color) {
        const float half = degrees * 0.5f / kDegrees;
        if (degrees >= 360.0f) return draw.AddCircleFilled(middle, radius, color);
        for (int part = 0; part < 2; ++part) { // two halves: one over 180 degrees isn't convex
            const float from = -IM_PI * 0.5f + (part ? 0.0f : -half);
            draw.PathLineTo(middle);
            draw.PathArcTo(middle, radius, from, from + half);
            draw.PathFillConvex(color);
        }
    };
    wedge(e.coneOuter, faded(mkkit::accent(), 0.25f));
    wedge(e.coneInner, faded(mkkit::accent(), 0.55f));
    const auto edge = [&](float degrees, bool lit) {
        for (const float sign : {-1.0f, 1.0f}) {
            const float a = sign * degrees * 0.5f / kDegrees;
            const ImVec2 end(middle.x + std::sin(a) * radius, middle.y - std::cos(a) * radius);
            draw.AddLine(middle, end, ImGui::GetColorU32(mkkit::textStrong()), (lit ? 2.0f : 1.0f) * d);
            draw.AddCircleFilled(end, (lit ? 5.0f : 3.5f) * d, ImGui::GetColorU32(mkkit::textStrong()));
        }
    };
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemActive();
    edge(e.coneOuter, hot && outer);
    edge(e.coneInner, hot && !outer);
    if (!presetShown()) { // where the listener of the preview is
        const float a = wrapped(std::atan2(m_listener.x - m_place.x, m_listener.z - m_place.z) - m_placeFacing);
        draw.AddCircle(ImVec2(middle.x + std::sin(a) * radius * 0.7f, middle.y - std::cos(a) * radius * 0.7f), 4.0f * d, ImGui::GetColorU32(mkkit::warning()), 0, 2.0f * d);
    }

    const auto angle = [&](const char* name, const char* about, const char* id, bool isOuter) {
        float v = isOuter ? e.coneOuter : e.coneInner;
        setting(e, name, about, isOuter ? &EventDef::coneOuter : &EventDef::coneInner);
        if (form::slider(id, &v, 0.0f, 360.0f, "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp)) setConeAngle(e, isOuter, v);
    };
    angle(tr("Inner angle"), tr("All of it is heard in here"), "##coneInner", false);
    angle(tr("Outer angle"), tr("From here on it sounds as below"), "##coneOuter", true);
    setting(e, tr("Volume outside"), nullptr, &EventDef::coneVolume);
    form::slider("##coneVolume", &e.coneVolume, 0.0f, 1.0f, "%.2f");
    setting(e, tr("Low-pass outside"), nullptr, &EventDef::coneLowpass);
    lowpassSlider("##coneLowpass", &e.coneLowpass);
}

// ---------------------------------------------------------------- Preview

// What stands between the listener and the sound on the deck
void App::sendOcclusion() {
    if (const MaterialDef* m = materialIn(m_file, m_wall)) m_mixer.setOcclusion(m_sound.handle, wallOf(*m, m_occlusion));
    else m_mixer.setOcclusion(m_sound.handle, m_occlusion);
}

// The way the sound on the deck faces. Without a cone it isn't told, as in a game that never says it
void App::sendDirection() {
    if (!m_audio || !m_sound.active || m_sound.kind != DeckKind::Event) return;
    const int at = indexOf(m_file.events, m_sound.name);
    if (at >= 0 && m_file.events[static_cast<size_t>(at)].spatial && hasCone(m_file.events[static_cast<size_t>(at)]))
        m_mixer.setDirection(m_sound.handle, {std::sin(m_placeFacing), 0.0f, std::cos(m_placeFacing)});
}

void App::drawSpacePreview(const EventDef& e, bool playing) {
    form::label(tr("Distance"));
    if (float distance = m_distance; form::slider("##distance", &distance, 0.0f, std::max(100.0f, e.maxDistance), "%.1f m", ImGuiSliderFlags_Logarithmic)) {
        placeAt(distance);
        if (playing) m_mixer.setPosition(m_sound.handle, m_place);
    }
    if (hasCone(e)) {
        const float toListener = std::atan2(m_listener.x - m_place.x, m_listener.z - m_place.z);
        float turned = wrapped(m_placeFacing - toListener) * kDegrees;
        form::label(tr("Turned away"), tr("0: it faces the listener. The Top view has an arrow to turn it"));
        if (form::slider("##turned", &turned, -180.0f, 180.0f, "%.0f\xC2\xB0", ImGuiSliderFlags_AlwaysClamp)) m_placeFacing = wrapped(toListener + turned / kDegrees);
    }
    // ---- A wall: how much of the way it blocks, and what it is made of
    const float width = form::label(tr("Wall"), tr("How much of the sound a wall blocks, and its material")), half = (width - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
    ImGui::SetNextItemWidth(m_file.materials.empty() ? width : half);
    bool changed = form::slider("##occlusion", &m_occlusion, 0.0f, 1.0f, m_occlusion > 0.0f ? "%.2f" : tr("none"));
    if (!m_wall.empty() && !materialIn(m_file, m_wall)) m_wall.clear(), changed = true; // it is gone, or has a new name
    if (!m_file.materials.empty()) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(half);
        if (ImGui::BeginCombo("##wall", m_wall.empty() ? tr("as the event says") : m_wall.c_str())) {
            const auto pick = [&](const char* text, const std::string& name) {
                if (!ImGui::Selectable(text, name == m_wall) || name == m_wall) return;
                m_wall = name;
                if (m_occlusion <= 0.0f) m_occlusion = 1.0f;
                changed = true;
            };
            pick(tr("as the event says"), {});
            for (const MaterialDef& m : m_file.materials) pick(m.name.c_str(), m.name);
            ImGui::EndCombo();
        }
    }
    const std::string sent = m_wall.empty() ? std::string() : mkkit::format("%g %g", static_cast<double>(materialIn(m_file, m_wall)->volume), static_cast<double>(materialIn(m_file, m_wall)->lowpass));
    if (std::exchange(m_wallSent, sent) != sent) changed = true; // its values were edited in the Materials panel
    if (changed && playing) sendOcclusion();

    form::label("");
    ImGui::BeginDisabled(!m_canHeadphones);
    if (checkbox(tr("Headphones"), &m_headphones)) m_headphones = m_mixer.setHeadphones(m_headphones) && m_headphones;
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", m_canHeadphones ? tr("Directions as ears hear them (HRTF), also behind and above. The game has its own switch for the player.")
                                                : tr("This build of MkAudio has no HRTF: it needs Steam Audio (MKAUDIO_STEAMAUDIO_DIR). Panning plays instead."));
}

// ---------------------------------------------------------------- Materials

void App::drawMaterials() {
    bool* open = m_shell.dock.panel("Materials"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    if (!ImGui::Begin(panelTitle(kIconLayers, "Materials").c_str(), open)) {
        ImGui::End();
        return;
    }
    std::vector<MaterialDef>& all = m_file.materials;
    const auto known = [&](const std::string& name) { return materialIn(m_file, name) != nullptr; };
    const auto add = [&](const std::string& name) {
        MaterialDef m;
        m.name = name;
        m.volume = 0.2f, m.lowpass = 1000.0f; // a door or so: something to start from
        all.push_back(std::move(m));
    };
    const auto addMenu = [&] {
        if (iconButton(kIconAdd, tr("Add material"))) ImGui::OpenPopup("##addMaterial");
        if (!ImGui::BeginPopup("##addMaterial")) return;
        if (ImGui::MenuItem(tr("New material"))) {
            std::string name = "material";
            for (int n = 2; known(name); ++n) name = "material_" + std::to_string(n);
            add(name);
        }
        if (ImGui::MenuItem("default", nullptr, false, !known("default"))) add("default");
        ImGui::SetItemTooltip("%s", tr("For walls that have no material, or one that isn't in the list"));
        bool title = false;
        for (const std::string& s : m_surfaces) {
            if (known(s) || s == "default") continue;
            if (!std::exchange(title, true)) ImGui::SeparatorText(tr("In the scenes"));
            if (ImGui::MenuItem((s + "##scene").c_str())) add(s);
        }
        ImGui::EndPopup();
    };
    if (all.empty()) {
        mkkit::emptyState(tr("What walls let through, by the surface of the object in the scene. Without materials each event says it itself."), addMenu);
        ImGui::End();
        return;
    }
    addMenu();
    const bool event = m_audio && eventSelected() && m_file.events[static_cast<size_t>(m_selected)].spatial;
    int removed = -1;
    if (ImGui::BeginTable("##materials", 5, ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
        const float d = form::dpi();
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* title : {tr("Name"), tr("Volume"), tr("Low-pass"), tr("Through one wall"), "##remove"}) ImGui::TableSetupColumn(title, ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < all.size(); ++i) {
            MaterialDef& m = all[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(150.0f * d);
            std::string error;
            const std::string was = m.name;
            if (idField(m.name, [&](const std::string& n) { return !known(n); }, error) && m_wall == was) m_wall = m.name;
            if (!error.empty()) notify(error, true);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(130.0f * d);
            form::slider("##volume", &m.volume, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SetItemTooltip("%s", tr("Of what is heard behind one wall. Two walls multiply."));
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(130.0f * d);
            form::slider("##lowpass", &m.lowpass, 20.0f, 20000.0f, m.lowpass < 20000.0f ? tr("%.0f Hz") : tr("off"), ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
            ImGui::TableNextColumn();
            const bool through = m_wall == m.name && m_occlusion >= 1.0f && m_sound.active && m_sound.kind == DeckKind::Event;
            ImGui::BeginDisabled(!event);
            if (iconButton(through ? kIconStop : kIconPlay, through ? tr("Stop") : tr("Hear the selected event through one wall"), false, event ? nullptr : tr("Select a 3D event"))) {
                if (through) {
                    stopAll();
                } else {
                    m_wall = m.name, m_occlusion = 1.0f;
                    playEvent(0.0);
                }
            }
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            if (iconButton(kIconRemove, tr("Remove"))) removed = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (removed >= 0) all.erase(all.begin() + removed);
    ImGui::End();
}

// ---------------------------------------------------------------- Profiler

// Where the sounds are heard from: of the preview, or what the running game says
void App::drawProfilerSpace() {
    struct Row {
        std::string event, room;
        float distance = 0.0f, blocked = 0.0f;
        uint32_t listener = 0;
        bool portal = false, virtualVoice = false;
    };
    std::vector<Row> rows;
    bool rooms = false;
    const Json& spatial = m_liveJson["spatial"];
    if (m_profileGame) {
        if (spatial["rooms"].type != Json::Type::Array) return; // an older game doesn't say
        rooms = !spatial["rooms"].array.empty();
        for (const Json& v : m_liveJson["voices"].array)
            if (v["distance"].num() > 0.0 || v["blocked"].num() > 0.0)
                rows.push_back({v["event"].str(), v["room"].str(), static_cast<float>(v["distance"].num()), static_cast<float>(v["blocked"].num()), static_cast<uint32_t>(v["listener"].num()),
                                v["path"].str() == "portal", v["virtual"].flag()});
    } else {
        std::vector<VoiceInfo> voices;
        m_mixer.voices(voices);
        for (const VoiceInfo& v : voices)
            if (!v.waiting && v.event[0] != '\x01' && (v.distance > 0.0f || v.blocked > 0.0f)) rows.push_back({v.event.substr(0, v.event.find(kCopyMark)), v.room, v.distance, v.blocked, v.listener, v.viaPortal, v.virtualVoice});
    }
    form::section(tr("In space"));
    if (m_profileGame) {
        const int channels = static_cast<int>(spatial["channels"].num());
        form::labelText(tr("Speakers"), channels == 6 ? "5.1" : channels == 8 ? "7.1" : tr("stereo"));
        const std::string headphones = spatial["spatializer"].str();
        form::labelText(tr("Headphones"), headphones.empty() ? tr("off") : headphones.c_str());
    }
    if (rows.empty()) ImGui::TextDisabled("%s", tr("No 3D sound plays."));
    const ImGuiStyle& style = ImGui::GetStyle();
    const float height = (ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f) * static_cast<float>(std::min<size_t>(rows.size(), 12) + 1) + style.ScrollbarSize + 2.0f;
    if (!rows.empty() && ImGui::BeginTable("##space", rooms ? 6 : 5, ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_NoSavedSettings, ImVec2(0.0f, height))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* title : {tr("Event"), tr("Distance"), tr("Listener"), tr("Blocked"), tr("Path")}) ImGui::TableSetupColumn(title, ImGuiTableColumnFlags_WidthFixed);
        if (rooms) ImGui::TableSetupColumn(tr("Room"), ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (const Row& r : rows) {
            ImGui::TableNextRow();
            const auto cell = [&](const std::string& text) {
                ImGui::TableNextColumn();
                if (r.virtualVoice) ImGui::TextDisabled("%s", text.c_str());
                else ImGui::TextUnformatted(text.c_str());
            };
            cell(r.event);
            cell(mkkit::format("%.1f m", static_cast<double>(r.distance)));
            cell(std::to_string(r.listener + 1));
            cell(mkkit::format("%.0f %%", static_cast<double>(r.blocked) * 100.0));
            cell(r.portal ? tr("portal") : tr("direct"));
            if (rooms) cell(r.room.empty() ? tr("outside") : r.room);
        }
        ImGui::EndTable();
    }
    if (!m_profileGame || !rooms) return;

    // ---- The rooms and what joins them. The game tells names, not places: this is who is next to whom, not a map
    std::vector<std::string> names;
    const auto placeOf = [&](const std::string& name) {
        const auto at = std::find(names.begin(), names.end(), name);
        if (at != names.end()) return static_cast<size_t>(at - names.begin());
        names.push_back(name);
        return names.size() - 1;
    };
    for (const Json& r : spatial["rooms"].array) placeOf(r.str());
    for (const Json& p : spatial["portals"].array) placeOf(p["a"].str()), placeOf(p["b"].str());
    std::map<std::string, std::string> inside;
    for (const Row& r : rows) {
        placeOf(r.room);
        std::string& text = inside[r.room];
        if (std::count(text.begin(), text.end(), '\n') < 3) text += (text.empty() ? "" : "\n") + r.event;
    }
    const float d = form::dpi(), line = ImGui::GetTextLineHeight();
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), 220.0f * d), middle(min.x + size.x * 0.5f, min.y + size.y * 0.5f);
    ImGui::Dummy(size);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, ImVec2(min.x + size.x, min.y + size.y), ImGui::GetColorU32(mkkit::gray(2)), 4.0f * d);
    draw.PushClipRect(min, ImVec2(min.x + size.x, min.y + size.y), true);
    const ImVec2 half(std::min(60.0f * d, size.x * 0.2f), 32.0f * d);
    const auto at = [&](size_t i) {
        if (names.size() == 1) return middle;
        const float a = 2.0f * IM_PI * static_cast<float>(i) / static_cast<float>(names.size()) - IM_PI * 0.5f;
        return ImVec2(middle.x + std::cos(a) * std::max(size.x * 0.5f - half.x - 10.0f * d, 0.0f), middle.y + std::sin(a) * std::max(size.y * 0.5f - half.y - 8.0f * d, 0.0f));
    };
    std::map<std::pair<size_t, size_t>, int> between; // several doors of the same two rooms
    for (const Json& p : spatial["portals"].array) {
        size_t a = placeOf(p["a"].str()), b = placeOf(p["b"].str());
        if (a > b) std::swap(a, b);
        const float open = std::clamp(static_cast<float>(p["open"].num()), 0.0f, 1.0f);
        if (a == b) continue; // it joins nothing: the table of the scene editor says so
        const ImVec2 from = at(a), to = at(b);
        const float shift = static_cast<float>(between[{a, b}]++) * (line + 4.0f * d);
        const ImVec2 label((from.x + to.x) * 0.5f, (from.y + to.y) * 0.5f + shift);
        const ImU32 color = open > 0.0f ? faded(mkkit::accent(), 0.4f + 0.6f * open) : ImGui::GetColorU32(mkkit::gray(7));
        draw.AddLine(from, label, color, (1.0f + 3.0f * open) * d);
        draw.AddLine(label, to, color, (1.0f + 3.0f * open) * d);
        const std::string text = p["name"].str() + (open < 1.0f ? mkkit::format(" %.0f%%", static_cast<double>(open) * 100.0) : std::string());
        const ImVec2 wide = ImGui::CalcTextSize(text.c_str());
        draw.AddRectFilled(ImVec2(label.x - wide.x * 0.5f - 3.0f * d, label.y - wide.y * 0.5f), ImVec2(label.x + wide.x * 0.5f + 3.0f * d, label.y + wide.y * 0.5f), ImGui::GetColorU32(mkkit::gray(2)));
        draw.AddText(ImVec2(label.x - wide.x * 0.5f, label.y - wide.y * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), text.c_str());
    }
    for (size_t i = 0; i < names.size(); ++i) {
        const ImVec2 p = at(i), a(p.x - half.x, p.y - half.y), b(p.x + half.x, p.y + half.y);
        draw.AddRectFilled(a, b, ImGui::GetColorU32(mkkit::gray(5)), 4.0f * d);
        draw.PushClipRect(a, b, true);
        draw.AddText(ImVec2(a.x + 5.0f * d, a.y + 2.0f * d), ImGui::GetColorU32(mkkit::textStrong()), names[i].empty() ? tr("outside") : names[i].c_str());
        draw.AddText(ImVec2(a.x + 5.0f * d, a.y + 2.0f * d + line), ImGui::GetColorU32(ImGuiCol_Text), inside[names[i]].c_str());
        draw.PopClipRect();
    }
    draw.PopClipRect();
}

} // namespace mkaudio::tool
