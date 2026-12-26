// The Top view panel of App (App.h): where the listener and the sounds are, in meters, seen from above. +z is up on the screen, +x to the right.
#include "App.h"
#include "AppShared.h"
#include "Space.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

float distanceOf(Vec3 a, Vec3 b) { return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y) + (a.z - b.z) * (a.z - b.z)); }

ImU32 faded(ImVec4 color, float alpha) {
    color.w *= alpha;
    return ImGui::GetColorU32(color);
}

} // namespace

// The sound of the Preview panel stands at m_place; its distance is the slider there
void App::placeAt(float distance) {
    const float now = distanceOf(m_place, m_listener);
    if (now > 0.001f) {
        const float k = distance / now;
        m_place = {m_listener.x + (m_place.x - m_listener.x) * k, m_listener.y + (m_place.y - m_listener.y) * k, m_listener.z + (m_place.z - m_listener.z) * k};
    } else {
        m_place = {m_listener.x + std::sin(m_facing) * distance, m_listener.y, m_listener.z + std::cos(m_facing) * distance};
    }
    m_distance = distance;
}

void App::updatePlaces() {
    if (m_audio) m_mixer.setListener(m_listener, {std::sin(m_facing), 0.0f, std::cos(m_facing)});
    m_distance = distanceOf(m_place, m_listener);
    sendDirection();
}

void App::drawTopView() {
    bool* open = m_shell.dock.panel("Top view"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    if (!ImGui::Begin(panelTitle(kIconTopView, "Top view").c_str(), open)) {
        ImGui::End();
        return;
    }
    // ---- What is in it: the sound of the Preview panel, and the rows of the board
    struct Item {
        std::string name;
        Vec3* at;
        const EventDef* event;
        std::vector<Handle> sounds;
        int row; // -1: the previewed event
    };
    std::vector<Item> items;
    const auto eventOf = [this](const std::string& name) {
        const auto e = std::find_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == name; });
        return e == m_file.events.end() ? nullptr : &*e;
    };
    if (Board* b = board(); b && m_shell.dock.isOpen("Soundboard"))
        for (size_t i = 0; i < b->rows.size(); ++i)
            if (const EventDef* e = eventOf(b->rows[i].event); e && b->rows[i].placed) items.push_back({b->rows[i].event, &b->rows[i].at, e, b->rows[i].sounds, static_cast<int>(i)});
    if (eventSelected() && m_file.events[static_cast<size_t>(m_selected)].spatial) {
        const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
        items.push_back({e.name, &m_place, &e, m_sound.active && m_sound.kind == DeckKind::Event ? std::vector<Handle>{m_sound.handle} : std::vector<Handle>{}, -1});
    }
    const float d = form::dpi();
    const auto chosen = std::find_if(items.begin(), items.end(), [this](const Item& i) { return i.row == m_topPick; });

    // ---- Height of the chosen one, all of it in view
    const auto move = [this](const Item& i) {
        for (const Handle h : i.sounds) m_mixer.setPosition(h, *i.at);
    };
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", tr("Height"));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110.0f * d);
    float height = chosen != items.end() ? chosen->at->y : m_listener.y;
    if (ImGui::DragFloat("##height", &height, 0.05f, -1000.0f, 1000.0f, "%.1f m")) {
        if (chosen != items.end()) {
            chosen->at->y = height;
            move(*chosen);
        } else {
            m_listener.y = height;
        }
    }
    ImGui::SetItemTooltip("%s", chosen != items.end() ? chosen->name.c_str() : tr("Of the listener. Click a sound for its own."));
    ImGui::SameLine();
    if (iconButton(kIconFit, tr("Show all of it"), false, tr("The wheel zooms, the middle button moves the view, Shift snaps to 1 m"))) m_topScale = 0.0f;
    ImGui::SameLine();
    if (iconButton(kIconRefresh, tr("Listener back to the middle"))) m_listener = {}, m_facing = 0.0f;

    // ---- The view
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 40.0f), std::max(ImGui::GetContentRegionAvail().y, 40.0f)), max(min.x + size.x, min.y + size.y);
    const ImVec2 middle((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    if (m_topScale <= 0.0f) { // everything, with some room
        float x0 = m_listener.x, x1 = x0, z0 = m_listener.z, z1 = z0;
        for (const Item& i : items) x0 = std::min(x0, i.at->x), x1 = std::max(x1, i.at->x), z0 = std::min(z0, i.at->z), z1 = std::max(z1, i.at->z);
        m_topAt = ImVec2((x0 + x1) * 0.5f, (z0 + z1) * 0.5f);
        m_topScale = std::min(size.x / std::max(x1 - x0 + 8.0f, 12.0f), size.y / std::max(z1 - z0 + 8.0f, 12.0f));
    }
    const auto toScreen = [&](float x, float z) { return ImVec2(middle.x + (x - m_topAt.x) * m_topScale, middle.y - (z - m_topAt.y) * m_topScale); };
    const auto toWorld = [&](ImVec2 p) { return ImVec2(m_topAt.x + (p.x - middle.x) / m_topScale, m_topAt.y - (p.y - middle.y) / m_topScale); };
    ImGui::InvisibleButton("##top", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
    const bool hovered = ImGui::IsItemHovered();
    const ImGuiIO& io = ImGui::GetIO();
    if (hovered) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        if (io.MouseWheel != 0.0f) {
            const ImVec2 under = toWorld(io.MousePos);
            m_topScale = std::clamp(m_topScale * std::pow(1.2f, io.MouseWheel), 0.2f, 400.0f);
            m_topAt = ImVec2(under.x - (io.MousePos.x - middle.x) / m_topScale, under.y + (io.MousePos.y - middle.y) / m_topScale);
        }
    }
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.0f)) m_topAt.x -= io.MouseDelta.x / m_topScale, m_topAt.y += io.MouseDelta.y / m_topScale;

    // ---- Drag: a sound, the listener, or the tip of its arrow
    const float arrow = 26.0f * d;
    const ImVec2 ear = toScreen(m_listener.x, m_listener.z), tip(ear.x + std::sin(m_facing) * arrow, ear.y - std::cos(m_facing) * arrow);
    const auto near = [&](ImVec2 p, float reach) { return std::hypot(p.x - io.MousePos.x, p.y - io.MousePos.y) <= reach * d; };
    constexpr int kEar = -2, kTip = -3, kNothing = -4, kFront = -5; // kFront: the arrow of the previewed sound
    const auto coned = std::find_if(items.begin(), items.end(), [](const Item& i) { return i.row == -1 && hasCone(*i.event); });
    const bool turns = coned != items.end();
    const ImVec2 source = toScreen(m_place.x, m_place.z), front(source.x + std::sin(m_placeFacing) * arrow, source.y - std::cos(m_placeFacing) * arrow);
    int hot = kNothing;
    if (hovered || ImGui::IsItemActive()) {
        if (near(ear, 9.0f)) hot = kEar;
        for (const Item& i : items)
            if (near(toScreen(i.at->x, i.at->z), 9.0f)) hot = i.row;
        if (hot == kNothing && near(ImVec2(tip.x + std::sin(m_facing) * 2.0f * d, tip.y - std::cos(m_facing) * 2.0f * d), 10.0f)) hot = kTip;
        if (hot == kNothing && turns && near(front, 10.0f)) hot = kFront;
    }
    if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        m_topDrag = hot;
        if (hot != kTip) m_topPick = hot == kFront ? -1 : hot;
        if (hot >= 0) m_boardRow = hot;
    }
    if (!ImGui::IsItemActive() || !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_topDrag = kNothing;
    if (m_topDrag != kNothing && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        ImVec2 at = toWorld(io.MousePos);
        if (m_topDrag == kFront) {
            const float x = at.x - m_place.x, z = at.y - m_place.z;
            if (std::hypot(x, z) > 0.01f) m_placeFacing = std::atan2(x, z);
            if (io.KeyShift) m_placeFacing = std::round(m_placeFacing / (IM_PI / 12.0f)) * (IM_PI / 12.0f);
        } else if (m_topDrag == kTip) {
            const float x = at.x - m_listener.x, z = at.y - m_listener.z;
            if (std::hypot(x, z) > 0.01f) m_facing = std::atan2(x, z);
            if (io.KeyShift) m_facing = std::round(m_facing / (IM_PI / 12.0f)) * (IM_PI / 12.0f);
        } else {
            if (io.KeyShift) at = ImVec2(std::round(at.x), std::round(at.y));
            if (m_topDrag == kEar) m_listener.x = at.x, m_listener.z = at.y;
            for (const Item& i : items)
                if (i.row == m_topDrag) {
                    i.at->x = at.x, i.at->z = at.y;
                    move(i);
                }
        }
    }
    if (hot != kNothing || m_topDrag != kNothing) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    // ---- Picture
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, max, ImGui::GetColorU32(mkkit::gray(2)), 4.0f * d);
    draw.PushClipRect(min, max, true);
    float step = 1.0f; // meters between the lines
    for (const float next : {2.0f, 5.0f, 10.0f, 20.0f, 50.0f, 100.0f, 200.0f, 500.0f})
        if (step * m_topScale < 28.0f * d) step = next;
    const ImVec2 a = toWorld(ImVec2(min.x, max.y)), z = toWorld(ImVec2(max.x, min.y));
    const auto meters = [&](float v) { return mkkit::format("%.0f", static_cast<double>(v)); };
    for (float x = std::ceil(a.x / step) * step; x <= z.x; x += step) {
        const float s = toScreen(x, 0.0f).x;
        draw.AddLine(ImVec2(s, min.y), ImVec2(s, max.y), ImGui::GetColorU32(mkkit::gray(std::fabs(x) < step * 0.5f ? 6 : 4)));
        if (s > min.x + 30.0f * d) draw.AddText(ImVec2(s + 3.0f * d, max.y - ImGui::GetTextLineHeight() - 2.0f * d), ImGui::GetColorU32(mkkit::gray(8)), meters(x).c_str());
    }
    for (float y = std::ceil(a.y / step) * step; y <= z.y; y += step) {
        const float s = toScreen(0.0f, y).y;
        draw.AddLine(ImVec2(min.x, s), ImVec2(max.x, s), ImGui::GetColorU32(mkkit::gray(std::fabs(y) < step * 0.5f ? 6 : 4)));
        if (s < max.y - ImGui::GetTextLineHeight() * 2.0f) draw.AddText(ImVec2(min.x + 4.0f * d, s + 1.0f * d), ImGui::GetColorU32(mkkit::gray(8)), meters(y).c_str());
    }
    std::vector<VoiceInfo> voices;
    if (m_audio) m_mixer.voices(voices);
    for (const Item& i : items) {
        const ImVec2 p = toScreen(i.at->x, i.at->z);
        const ImVec4 color = i.event->hasColor ? mkkit::rgb(i.event->color) : mkkit::accentHover();
        const bool picked = i.row == m_topPick;
        draw.AddCircle(p, i.event->minDistance * m_topScale, faded(color, picked ? 0.9f : 0.45f), 0, d);
        draw.AddCircle(p, i.event->maxDistance * m_topScale, faded(color, picked ? 0.6f : 0.25f), 0, d);
        const VoiceInfo* voice = nullptr; // the loudest of its sounds
        for (const VoiceInfo& v : voices)
            if (std::any_of(i.sounds.begin(), i.sounds.end(), [&](Handle h) { return h.index == v.handle.index && h.generation == v.handle.generation; }) && (!voice || v.audibility > voice->audibility)) voice = &v;
        if (voice && !voice->virtualVoice && !voice->paused) draw.AddCircleFilled(p, (7.0f + 12.0f * std::min(voice->audibility, 1.0f)) * d, faded(color, 0.3f));
        draw.AddCircleFilled(p, 6.0f * d, ImGui::GetColorU32(color));
        if (picked) draw.AddCircle(p, 9.0f * d, ImGui::GetColorU32(mkkit::textStrong()), 0, 1.5f * d);
        std::string text = mkkit::format("%.1f m", static_cast<double>(distanceOf(*i.at, m_listener)));
        if (voice) text += voice->virtualVoice ? std::string(tr(" (virtual)")) : mkkit::format("  %.2f", static_cast<double>(voice->audibility));
        draw.AddText(ImVec2(p.x + 11.0f * d, p.y - ImGui::GetTextLineHeight()), ImGui::GetColorU32(ImGuiCol_Text), i.name.c_str());
        draw.AddText(ImVec2(p.x + 11.0f * d, p.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), text.c_str());
    }
    if (turns) { // which way the previewed sound faces, and where it is loud
        const ImVec4 color = coned->event->hasColor ? mkkit::rgb(coned->event->color) : mkkit::accentHover();
        const float reach = std::max(coned->event->maxDistance * m_topScale, arrow);
        for (const float angle : {coned->event->coneInner, coned->event->coneOuter})
            for (const float sign : {-1.0f, 1.0f}) {
                const float side = m_placeFacing + sign * angle * IM_PI / 360.0f; // half of it on each side
                draw.AddLine(source, ImVec2(source.x + std::sin(side) * reach, source.y - std::cos(side) * reach), faded(color, angle == coned->event->coneInner ? 0.7f : 0.35f), d);
            }
        draw.AddLine(source, front, ImGui::GetColorU32(color), 2.0f * d);
        draw.AddCircleFilled(front, (hot == kFront || m_topDrag == kFront ? 5.0f : 3.5f) * d, ImGui::GetColorU32(color));
    }
    const ImU32 white = ImGui::GetColorU32(mkkit::textStrong());
    const float sx = std::sin(m_facing), cx = std::cos(m_facing);
    draw.AddCircleFilled(ear, 7.0f * d, white);
    draw.AddLine(ear, tip, white, 2.0f * d);
    draw.AddTriangleFilled(ImVec2(tip.x + sx * 6.0f * d, tip.y - cx * 6.0f * d), ImVec2(tip.x + cx * 5.0f * d, tip.y + sx * 5.0f * d), ImVec2(tip.x - cx * 5.0f * d, tip.y - sx * 5.0f * d), white);
    draw.PopClipRect();
    if (hovered && m_topDrag == kNothing) {
        if (hot == kEar) ImGui::SetTooltip("%s", tr("The listener. Drag it, or the tip of the arrow to turn it."));
        else if (hot == kFront) ImGui::SetTooltip("%s", tr("The way it faces. Drag to turn it"));
        else if (hot == -1) ImGui::SetTooltip("%s", tr("The event of the Preview panel"));
    }
    ImGui::End();
}

} // namespace mkaudio::tool
