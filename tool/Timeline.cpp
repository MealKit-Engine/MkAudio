// The Timeline panel of App (App.h): tracks with their clips and groups at times, markers, the length and the loop of an event. The tree of the same
// parts is in EventStructure.cpp and shares the selection. All lanes are one item, so a drag goes on while the part under it changes.
#include "App.h"
#include "EffectEditor.h"
#include "AppShared.h"
#include "CurveEditor.h" // rounded
#include "Strings.h"
#include "Structure.h"
#include "SynthEdit.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

constexpr double kShortest = 0.005; // seconds a trimmed clip keeps

ImU32 faded(ImVec4 color, float alpha) {
    color.w *= alpha;
    return ImGui::GetColorU32(color);
}

std::string seconds3(double t) { return mkkit::format("%.3f s", t); }

// Seconds between two lines of the ruler, at least `room` px apart
double rulerStep(double scale, double room) {
    double step = 0.001;
    for (int i = 0; step * scale < room && i < 24; ++i) step *= i % 3 == 1 ? 2.5 : 2.0; // 1, 2, 5, 10
    return step;
}

} // namespace

// ---------------------------------------------------------------- What lies where

double App::clipSeconds(const std::string& clip) {
    const Wave* w = wave(clip);
    return w ? w->seconds : 0.0;
}

// How long a part sounds, as long as its pitch stays. 0: not known (yet). A looping clip: one round
double App::partSeconds(const EventDef& e, const NodeDef& n, double pitch, uint32_t depth) {
    pitch *= std::max(static_cast<double>(n.pitch), 0.01);
    if (n.kind == NodeKind::Clip) {
        const double file = clipSeconds(n.clip.name), to = n.to > 0.0f ? std::min(static_cast<double>(n.to), file > 0.0 ? file : 1e9) : file;
        return std::max(to - static_cast<double>(n.from), 0.0) / pitch;
    }
    if (isSynth(&n)) return synthSeconds(n.synth) / pitch; // an endless one that loops: a round of it
    double longest = 0.0;
    for (const ClipRef& c : n.clips) longest = std::max(longest, clipSeconds(c.name) / pitch);
    if (depth > kMaxNesting) return longest;
    for (const NodeDef& c : e.nodes)
        if (c.in == n.id && !n.id.empty()) longest = std::max(longest, (usesAt(e, c) ? static_cast<double>(c.at) : 0.0) + partSeconds(e, c, pitch, depth + 1));
    return longest;
}

std::vector<App::Lane> App::timelineLanes(const EventDef& e) {
    std::vector<Lane> lanes;
    const double pitch = std::max(static_cast<double>(e.pitch), 0.01);
    const auto block = [&](Lane& lane, const std::string& key) {
        const PartKey k = parseKey(key);
        Block b;
        b.key = key;
        if (k.id.empty()) {
            b.node.clip = (*plainClips(const_cast<EventDef&>(e), k.holder))[k.index];
            b.node.in = k.holder;
            b.seconds = clipSeconds(b.node.clip.name) / pitch;
            b.pitch = pitch;
        } else {
            b.node = *findNode(e, k.id);
            const NodeDef* track = findNode(e, b.node.in);
            const double around = pitch * (track ? std::max(static_cast<double>(track->pitch), 0.01) : 1.0);
            b.seconds = partSeconds(e, b.node, around);
            b.pitch = around * std::max(static_cast<double>(b.node.pitch), 0.01);
            b.start = lane.part == Part::Body ? startOf(e, b.node) : 0.0;
        }
        b.movable = lane.part == Part::Body && usesAt(e, b.node);
        lane.blocks.push_back(std::move(b));
    };
    const auto rows = [](Lane& lane) { // what overlaps goes below
        std::vector<double> ends;
        for (Block& b : lane.blocks) {
            size_t row = 0;
            while (row < ends.size() && ends[row] > b.start + 1e-6) ++row;
            if (row == ends.size()) ends.push_back(0.0);
            ends[row] = b.start + std::max(b.seconds, 0.02);
            b.row = static_cast<int>(row);
        }
        lane.rows = std::max(static_cast<int>(ends.size()), 1);
    };
    const std::vector<size_t> root = childNodes(e, {});
    const auto ofPart = [&](Part part) {
        Lane lane;
        lane.part = part;
        for (const size_t i : root)
            if (e.nodes[i].kind != NodeKind::Track && e.nodes[i].part == part) block(lane, e.nodes[i].id);
        rows(lane);
        if (!lane.blocks.empty()) lanes.push_back(std::move(lane));
    };
    ofPart(Part::Start);
    for (const size_t i : root) {
        if (e.nodes[i].kind != NodeKind::Track) continue;
        Lane lane;
        lane.track = e.nodes[i].id;
        for (const size_t c : childNodes(e, lane.track)) block(lane, e.nodes[c].id);
        rows(lane);
        lanes.push_back(std::move(lane));
    }
    // What plays beside the tracks: at times of its own in a layer, else one of them, from the start
    Lane own;
    std::vector<std::string> keys;
    for (size_t i = 0; i < e.clips.size(); ++i) keys.push_back(plainKey({}, i));
    for (const size_t i : root)
        if (e.nodes[i].kind != NodeKind::Track && e.nodes[i].part == Part::Body) keys.push_back(e.nodes[i].id);
    for (const std::string& key : keys) block(own, key);
    if (keys.size() > 1 && e.container != Container::Layer) {
        Block all;
        for (const Block& b : own.blocks) all.seconds = std::max(all.seconds, b.seconds);
        all.node.kind = NodeKind::Group;
        all.node.id = trf("%s of %d", containerText(e.container), static_cast<int>(keys.size()));
        own.blocks = {std::move(all)};
    }
    rows(own);
    if (!keys.empty()) lanes.push_back(std::move(own));
    ofPart(Part::End);
    return lanes;
}

// How long one round is: its own length, or until the last part ends
double App::timelineLength(const EventDef& e) {
    if (e.length > 0.0f) return static_cast<double>(e.length);
    double end = 0.0;
    for (const Lane& lane : timelineLanes(e))
        if (lane.part == Part::Body)
            for (const Block& b : lane.blocks) end = std::max(end, b.start + b.seconds);
    return end;
}

// The whole event on one line for the Preview panel. A press or drag gives the point under the mouse
App::WavePick App::timelineStrip(const EventDef& e, float height, double& seconds) {
    const float d = form::dpi(), pad = 6.0f * d;
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), std::floor(height * d)), max(min.x + size.x, min.y + size.y);
    ImGui::InvisibleButton("##strip", size);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, max, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), 4.0f * d);
    const double length = timelineLength(e);
    if (length <= 0.0) return WavePick::None;
    const float left = min.x + pad, width = std::max(size.x - pad * 2.0f, 1.0f);
    const auto xOf = [&](double t) { return left + static_cast<float>(std::clamp(t / length, 0.0, 1.0)) * width; };
    std::vector<Lane> lanes = timelineLanes(e);
    std::erase_if(lanes, [](const Lane& l) { return l.part != Part::Body; });
    int rows = 0;
    for (const Lane& lane : lanes) rows += lane.rows;
    const float row = (size.y - 8.0f * d) / static_cast<float>(std::max(rows, 1)), gap = row > 6.0f * d ? 2.0f * d : 0.0f;
    float y = min.y + 4.0f * d;
    for (const Lane& lane : lanes) {
        for (const Block& b : lane.blocks) {
            const float top = y + static_cast<float>(b.row) * row;
            const double end = b.node.loop || (e.loop && isSynth(&b.node) && synthEndless(b.node.synth.kind)) ? length : b.start + b.seconds;
            draw.AddRectFilled(ImVec2(xOf(b.start), top), ImVec2(std::max(xOf(end), xOf(b.start) + d), top + std::max(row - gap, d)),
                               ImGui::GetColorU32(blockPlays(e, b) ? mkkit::accent() : mkkit::gray(8)), 2.0f * d);
        }
        y += static_cast<float>(lane.rows) * row;
    }
    const auto line = [&](float x, ImU32 color) { draw.AddRectFilled(ImVec2(x - 0.5f * d, min.y), ImVec2(x + 0.5f * d, max.y), color); };
    if (m_sound.start > 0.0) line(xOf(m_sound.start), ImGui::GetColorU32(mkkit::gray(9)));
    if (m_sound.active && !m_sound.waiting && m_sound.part == Part::Body) line(xOf(m_sound.at), ImGui::GetColorU32(mkkit::textStrong()));
    const float mouse = std::clamp((ImGui::GetIO().MousePos.x - left) / width, 0.0f, 1.0f);
    seconds = mouse < 0.01f ? 0.0 : static_cast<double>(mouse) * length;
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        line(left + mouse * width, ImGui::GetColorU32(mkkit::gray(11)));
        ImGui::SetTooltip("%s", trf("Play from %s s", mkkit::format("%.2f", seconds).c_str()).c_str());
    }
    if (ImGui::IsItemActivated()) return WavePick::Pressed;
    if (ImGui::IsItemActive() && ImGui::GetIO().MouseDelta.x != 0.0f) return WavePick::Dragged;
    return WavePick::None;
}

bool App::blockPlays(const EventDef& e, const Block& b) const {
    if (b.key.empty()) return false;
    if (isSynth(&b.node)) return partNow(e, b.node.id, synthClip(b.node.id)) != nullptr;
    if (b.node.kind != NodeKind::Clip) return partPlays(e, b.node.id);
    return partNow(e, b.key.find('/') == std::string::npos ? b.node.id : b.node.in, b.node.clip.name) != nullptr;
}

// ---------------------------------------------------------------- The panel

void App::drawTimeline() {
    m_timelineShown = false;
    bool* open = m_shell.dock.panel("Timeline"); // nullptr: closed
    if (!open) return;
    // A layout saved before this panel was there: a tab at the bottom
    if (const ImGuiWindow* buses = ImGui::FindWindowByName("###Buses"); buses && buses->DockId) ImGui::SetNextWindowDockID(buses->DockId, ImGuiCond_FirstUseEver);
    m_timelineShown = ImGui::Begin(panelTitle(kIconTimeline, "Timeline").c_str(), open);
    if (!m_timelineShown) {
        ImGui::End();
        return;
    }
    if (presetShown()) {
        editPreset([this](EventDef& e) { drawTimelineOf(e); });
    } else if (showsA()) { // to look at; the edits are in B
        EventDef a = m_compare->a;
        a.name = m_compare->event;
        m_base = baseOf(a, false);
        ImGui::BeginDisabled();
        drawTimelineOf(a);
        ImGui::EndDisabled();
    } else if (eventSelected()) {
        EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
        m_base = baseOf(e, false);
        drawTimelineOf(e);
    } else {
        mkkit::emptyState(tr("Select or add an event."));
    }
    m_base = nullptr;
    ImGui::End();
}

void App::drawTimelineOf(EventDef& e) {
    checkParts(e);
    if (!hasTimeline(e)) {
        m_line.drag = LineDrag::None;
        mkkit::emptyState(tr("This event has no timeline: what it picks plays right away."), [this] {
            if (mkkit::actionButton(nullptr, tr("Use a timeline"))) m_partOp = [this](EventDef& event) {
                useTimeline(event);
                m_partPicks.clear();
                m_partOpen.clear();
            };
        });
        runPartOp(e);
        return;
    }
    if (m_line.drag == LineDrag::None) deletePartsKey();
    drawTimelineBar(e);

    // ---- Seconds to pixels
    const float d = form::dpi(), avail = ImGui::GetContentRegionAvail().x, text = ImGui::GetTextLineHeight();
    const float head = std::floor(avail < 420.0f * d ? std::max(avail * 0.25f, 56.0f * d) : 150.0f * d);
    const float bar = ImGui::GetStyle().ScrollbarSize; // the lanes may have one: the ruler keeps clear of it too
    const float width = std::max(avail - head - bar, 20.0f * d);
    std::vector<Lane> lanes = timelineLanes(e);
    const double length = timelineLength(e);
    if (m_line.drag == LineDrag::None) { // a drag keeps what it began with, else the lanes run away under the mouse
        double all = std::max(length * (e.length > 0.0f ? 1.1 : 1.0), 0.1);
        for (const Lane& lane : lanes)
            for (const Block& b : lane.blocks) all = std::max(all, b.start + (e.length > 0.0f && lane.part == Part::Body ? 0.0 : b.seconds)); // what an own length cuts off isn't looked for
        for (const MarkerDef& m : e.markers) all = std::max(all, static_cast<double>(m.at));
        m_line.all = all;
        m_line.rows.clear();
        m_line.laneRows.clear();
        for (const Lane& lane : lanes) {
            m_line.laneRows.push_back(lane.rows);
            for (const Block& b : lane.blocks) m_line.rows[b.key] = b.row;
        }
    } else {
        for (size_t i = 0; i < lanes.size(); ++i) {
            if (i < m_line.laneRows.size()) lanes[i].rows = m_line.laneRows[i];
            for (Block& b : lanes[i].blocks)
                if (const auto at = m_line.rows.find(b.key); at != m_line.rows.end()) b.row = at->second;
        }
    }
    if (std::exchange(m_line.shown, m_partsFor) != m_partsFor) m_line.scale = m_line.from = 0.0;
    const double fit = static_cast<double>(width) / (m_line.all * 1.06), scale = m_line.scale > 0.0 ? std::max(m_line.scale, fit) : fit;
    if (m_line.scale <= 0.0 || scale <= fit) m_line.from = 0.0;
    const ImVec2 top = ImGui::GetCursorScreenPos();
    const float x0 = top.x + head;
    const auto xOf = [&](double t) { return x0 + static_cast<float>((t - m_line.from) * scale); };
    const auto timeAt = [&](float x) { return std::max(m_line.from + static_cast<double>(x - x0) / scale, 0.0); };
    ImGuiIO& io = ImGui::GetIO();
    // The wheel zooms around the mouse, with Shift it goes along; the middle button pulls
    const auto navigate = [&] {
        if (ImGui::IsItemHovered()) {
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
            ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelX);
            const float along = io.MouseWheelH != 0.0f ? io.MouseWheelH : io.KeyShift ? io.MouseWheel : 0.0f;
            if (along != 0.0f) {
                m_line.from = std::clamp(m_line.from - static_cast<double>(along) * 60.0 / scale, 0.0, m_line.all);
            } else if (io.MouseWheel != 0.0f) {
                const double under = timeAt(io.MousePos.x), next = std::clamp(scale * std::pow(1.25, static_cast<double>(io.MouseWheel)), fit, 48000.0);
                m_line.scale = next <= fit * 1.001 ? 0.0 : next;
                m_line.from = std::max(under - static_cast<double>(io.MousePos.x - x0) / next, 0.0);
            }
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDragging(ImGuiMouseButton_Middle)) m_line.from = std::max(m_line.from - static_cast<double>(io.MouseDelta.x) / scale, 0.0);
    };

    // ---- Snapping: ends of the other parts, markers, the loop, the playhead. Alt lets go of it, for a marker Shift too
    std::vector<double> marks{0.0, length};
    if (e.loop) marks.push_back(static_cast<double>(e.loopStart));
    if (m_sound.start > 0.0) marks.push_back(m_sound.start);
    for (size_t i = 0; i < e.markers.size(); ++i)
        if (m_line.drag != LineDrag::Marker || static_cast<int>(i) != m_line.marker) marks.push_back(static_cast<double>(e.markers[i].at));
    for (const Lane& lane : lanes)
        if (lane.part == Part::Body)
            for (const Block& b : lane.blocks) {
                const bool dragged = m_line.drag != LineDrag::None && std::any_of(m_line.parts.begin(), m_line.parts.end(), [&](const DragPart& p) { return p.key == b.key; });
                if (!dragged) marks.push_back(b.start), marks.push_back(b.start + b.seconds);
            }
    if (m_line.drag == LineDrag::Length && e.length > 0.0f) std::erase(marks, length);
    const auto snap = [&](double t) {
        double best = t, near = 6.0 * static_cast<double>(d) / scale;
        if (!io.KeyAlt && !(io.KeyShift && m_line.drag == LineDrag::Marker))
            for (const double m : marks)
                if (std::abs(m - t) < near) near = std::abs(m - t), best = m;
        return std::max(best, 0.0);
    };
    const auto put = [](float& v, double t) { v = static_cast<float>(std::round(t * 1000.0) / 1000.0); };

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 quiet = ImGui::GetColorU32(mkkit::gray(11)), lineColor = ImGui::GetColorU32(mkkit::gray(6)), strong = ImGui::GetColorU32(mkkit::textStrong()),
                accent = ImGui::GetColorU32(mkkit::accent());
    const float ruler = std::floor(text + 14.0f * d), markerRow = std::floor(text + 6.0f * d);

    // ---- Ruler: a press plays from there. In its lower half the ends of the event and of its loop
    ImGui::SetCursorScreenPos(ImVec2(x0, top.y));
    ImGui::InvisibleButton("##ruler", ImVec2(width, ruler));
    navigate();
    {
        const ImVec2 max(x0 + width, top.y + ruler);
        const float loopX = xOf(static_cast<double>(e.loopStart)), endX = xOf(length), half = top.y + ruler * 0.5f;
        const bool lower = io.MousePos.y >= half, overEnd = lower && std::abs(io.MousePos.x - endX) < 7.0f * d, overLoop = lower && e.loop && std::abs(io.MousePos.x - loopX) < 7.0f * d;
        if (ImGui::IsItemActivated()) {
            m_line.drag = overEnd ? LineDrag::Length : overLoop ? LineDrag::Loop : LineDrag::Seek;
            m_line.moved = false;
        }
        const double at = timeAt(io.MousePos.x);
        if (ImGui::IsItemActive()) {
            m_line.moved |= ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f * d);
            if (m_line.drag == LineDrag::Length && m_line.moved) put(e.length, std::max(snap(at), 0.01)), e.loopStart = std::min(e.loopStart, e.length);
            else if (m_line.drag == LineDrag::Loop && m_line.moved) put(e.loopStart, std::min(snap(at), length));
            else if (m_line.drag == LineDrag::Seek && !presetShown() && (ImGui::IsItemActivated() || io.MouseDelta.x != 0.0f)) {
                const double t = std::min(at, length);
                if (m_sound.active && m_sound.kind == DeckKind::Event && m_sound.part == Part::Body) seekDeck(m_sound, t);
                else if (ImGui::IsItemActivated()) playEvent(t);
            }
        }
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            if (overEnd || overLoop || m_line.drag == LineDrag::Length || m_line.drag == LineDrag::Loop) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
                const bool end = m_line.drag == LineDrag::Length || (m_line.drag != LineDrag::Loop && overEnd);
                ImGui::SetTooltip("%s", (end ? trf("The end: %s", seconds3(length).c_str()) : trf("Each round goes on from here: %s", seconds3(static_cast<double>(e.loopStart)).c_str())).c_str());
            } else if (!presetShown()) {
                ImGui::SetTooltip("%s", trf("Play from %s s", mkkit::format("%.2f", std::min(at, length)).c_str()).c_str());
            }
        }
        if (ImGui::BeginPopupContextItem("##rulerMenu")) {
            if (ImGui::IsWindowAppearing()) m_line.menuAt = snap(at);
            if (ImGui::MenuItem(tr("Add a marker here"))) addMarker(e, m_line.menuAt);
            if (ImGui::MenuItem(tr("End the event here"), nullptr, false, m_line.menuAt > 0.0)) put(e.length, m_line.menuAt), e.loopStart = std::min(e.loopStart, e.length);
            if (ImGui::MenuItem(tr("End with the last clip"), nullptr, e.length <= 0.0f)) e.length = 0.0f;
            if (e.loop && ImGui::MenuItem(tr("Loop from here"))) put(e.loopStart, std::min(m_line.menuAt, length));
            ImGui::EndPopup();
        }
        draw->PushClipRect(ImVec2(x0, top.y), max, true);
        draw->AddRectFilled(ImVec2(x0, top.y), max, ImGui::GetColorU32(ImGuiCol_FrameBg));
        if (e.loop) draw->AddRectFilled(ImVec2(loopX, half), ImVec2(endX, max.y), faded(mkkit::accent(), 0.35f));
        const double step = rulerStep(scale, 64.0 * static_cast<double>(d));
        for (double t = std::floor(m_line.from / step) * step; xOf(t) < max.x; t += step) {
            draw->AddLine(ImVec2(xOf(t), top.y + text), ImVec2(xOf(t), max.y), lineColor);
            draw->AddText(ImVec2(xOf(t) + 3.0f * d, top.y), quiet, mkkit::format(step < 0.01 ? "%.3f" : step < 0.1 ? "%.2f" : step < 1.0 ? "%.1f" : "%.0f", t).c_str());
        }
        const auto handle = [&](float x, bool right, ImU32 color) { // a flag that points into the event
            draw->AddTriangleFilled(ImVec2(x, half), ImVec2(x + (right ? -7.0f : 7.0f) * d, half), ImVec2(x, max.y), color);
            draw->AddRectFilled(ImVec2(x - d, half), ImVec2(x + d, max.y), color);
        };
        handle(endX, true, e.length > 0.0f ? strong : quiet);
        if (m_sound.kind == DeckKind::Event && m_sound.start > 0.0 && !presetShown()) { // where play starts, as on the waveforms
            const float x = xOf(m_sound.start);
            draw->AddRectFilled(ImVec2(x - 0.5f * d, top.y), ImVec2(x + 0.5f * d, max.y), quiet);
            draw->AddTriangleFilled(ImVec2(x, top.y), ImVec2(x + 5.0f * d, top.y), ImVec2(x, top.y + 5.0f * d), quiet);
        }
        if (e.loop) handle(loopX, false, strong);
        draw->PopClipRect();
    }

    // ---- Markers
    const float markersY = top.y + ruler;
    ImGui::SetCursorScreenPos(ImVec2(top.x, markersY));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 3.0f * d));
    form::fitText(tr("Markers"), head - 6.0f * d, ImGuiCol_TextDisabled);
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(ImVec2(x0, markersY));
    ImGui::InvisibleButton("##markers", ImVec2(width, markerRow), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    navigate();
    {
        int under = -1;
        draw->PushClipRect(ImVec2(x0, markersY), ImVec2(x0 + width, markersY + markerRow), true);
        for (size_t i = 0; i < e.markers.size(); ++i) {
            const float x = xOf(static_cast<double>(e.markers[i].at)), right = x + ImGui::CalcTextSize(e.markers[i].name.c_str()).x + 8.0f * d;
            if (ImGui::IsItemHovered() && io.MousePos.x >= x - 4.0f * d && io.MousePos.x <= right) under = static_cast<int>(i);
        }
        for (size_t i = 0; i < e.markers.size(); ++i) {
            const float x = xOf(static_cast<double>(e.markers[i].at));
            const bool lit = static_cast<int>(i) == under || (m_line.drag == LineDrag::Marker && static_cast<int>(i) == m_line.marker);
            draw->AddRectFilled(ImVec2(x - d, markersY), ImVec2(x + d, markersY + markerRow), lit ? strong : quiet);
            draw->AddText(ImVec2(x + 5.0f * d, markersY + 3.0f * d), lit ? strong : quiet, e.markers[i].name.c_str());
        }
        draw->PopClipRect();
        if (ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && under >= 0) {
            m_line.drag = LineDrag::Marker;
            m_line.marker = under;
            m_line.grab = timeAt(io.MousePos.x) - static_cast<double>(e.markers[static_cast<size_t>(under)].at);
            m_line.moved = false;
        }
        if (m_line.drag == LineDrag::Marker && m_line.marker < static_cast<int>(e.markers.size())) {
            m_line.moved |= ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f * d);
            MarkerDef& m = e.markers[static_cast<size_t>(m_line.marker)];
            if (m_line.moved) put(m.at, snap(timeAt(io.MousePos.x) - m_line.grab));
            ImGui::SetTooltip("%s  %s", m.name.c_str(), seconds3(static_cast<double>(m.at)).c_str());
        } else if (under >= 0) {
            ImGui::SetTooltip("%s  %s", e.markers[static_cast<size_t>(under)].name.c_str(), seconds3(static_cast<double>(e.markers[static_cast<size_t>(under)].at)).c_str());
        } else if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) {
            ImGui::SetTooltip("%s", tr("A double-click adds a marker"));
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            m_line.drag = LineDrag::None;
            if (under < 0) addMarker(e, snap(timeAt(io.MousePos.x)));
            else openMarker(e, under);
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right) && under >= 0) openMarker(e, under);
        drawMarkerPopup(e);
    }

    // ---- Lanes
    ImGui::SetCursorScreenPos(ImVec2(top.x, markersY + markerRow));
    if (ImGui::BeginChild("##lanes", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None, ImGuiWindowFlags_NoMove)) {
        draw = ImGui::GetWindowDrawList();
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float rowHeight = std::floor(44.0f * d), laneGap = 2.0f * d;
        std::vector<float> tops;
        float y = origin.y;
        for (const Lane& lane : lanes) {
            tops.push_back(y);
            y += rowHeight * static_cast<float>(lane.rows) + laneGap;
        }
        const float bottom = std::max(y, origin.y + ImGui::GetContentRegionAvail().y);
        for (size_t i = 0; i < lanes.size(); ++i) {
            const float laneBottom = tops[i] + rowHeight * static_cast<float>(lanes[i].rows);
            draw->AddRectFilled(ImVec2(x0, tops[i]), ImVec2(x0 + width, laneBottom), ImGui::GetColorU32(ImGuiCol_FrameBg, 0.5f));
            ImGui::SetCursorScreenPos(ImVec2(origin.x, tops[i]));
            ImGui::PushID(static_cast<int>(i));
            drawLaneHead(e, lanes[i], head - 6.0f * d, laneBottom - tops[i]);
            ImGui::PopID();
        }
        ImGui::SetCursorScreenPos(ImVec2(x0, origin.y));
        ImGui::InvisibleButton("##blocks", ImVec2(width, std::max(bottom - origin.y, 1.0f)), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        navigate();
        const bool hovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActivated();
        const ImVec2 mouse = io.MousePos;
        draw->PushClipRect(ImVec2(x0, origin.y), ImVec2(x0 + width, bottom), true);

        // What is under the mouse: a handle of a fade in the upper corners, an edge, or the block
        const Block* under = nullptr;
        LineDrag zone = LineDrag::None;
        int laneUnder = -1;
        for (size_t i = 0; i < lanes.size(); ++i) {
            if (mouse.y >= tops[i] && mouse.y < tops[i] + rowHeight * static_cast<float>(lanes[i].rows) + laneGap) laneUnder = static_cast<int>(i);
            for (const Block& b : lanes[i].blocks) {
                const float a = xOf(b.start), z = std::max(xOf(b.start + b.seconds), a + 3.0f * d), t = tops[i] + static_cast<float>(b.row) * rowHeight;
                if (!hovered || mouse.y < t || mouse.y >= t + rowHeight || mouse.x < a - 3.0f * d || mouse.x > z + 3.0f * d) continue;
                under = &b;
                zone = LineDrag::Move;
                if (b.node.kind != NodeKind::Clip || b.seconds <= 0.0 || b.key.empty()) continue;
                const float in = a + static_cast<float>(static_cast<double>(b.node.fadeIn) / b.pitch * scale), out = z - static_cast<float>(static_cast<double>(b.node.fadeOut) / b.pitch * scale);
                const float edge = std::min(6.0f * d, (z - a) * 0.25f);
                if (mouse.y < t + rowHeight * 0.4f && std::abs(mouse.x - in) <= edge) zone = LineDrag::FadeIn;
                else if (mouse.y < t + rowHeight * 0.4f && std::abs(mouse.x - out) <= edge) zone = LineDrag::FadeOut;
                else if (mouse.x - a <= edge) zone = LineDrag::From;
                else if (z - mouse.x <= edge) zone = LineDrag::To;
            }
        }
        const std::string underKey = under ? under->key : std::string();

        // ---- Press
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            m_line.menuKey = underKey;
            m_line.menuAt = snap(timeAt(mouse.x));
            m_line.menuHolder = laneUnder >= 0 ? lanes[static_cast<size_t>(laneUnder)].track : std::string();
            if (!underKey.empty()) ImGui::OpenPopup("##partMenu");
            else if (!m_line.menuHolder.empty()) ImGui::OpenPopup("##laneMenu");
        }
        if (pressed && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            m_line.moved = false;
            if (underKey.empty()) {
                m_partPicks.clear();
            } else {
                if (io.KeyCtrl) pickPart(underKey, true);
                else if (!partPicked(underKey)) pickPart(underKey, false);
                m_line.drag = zone;
                m_line.grab = timeAt(mouse.x);
                m_line.key = underKey;
                m_line.lane = laneUnder;
                m_line.parts.clear();
                for (const Lane& lane : lanes)
                    for (const Block& b : lane.blocks)
                        if (!b.key.empty() && (b.key == underKey || (zone == LineDrag::Move && partPicked(b.key) && b.movable))) m_line.parts.push_back({b.key, b.node, b.pitch, b.start, b.seconds, b.movable});
            }
        }
        if (hovered && !underKey.empty() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            m_partOpen = underKey;
            m_line.drag = LineDrag::None;
            m_shell.dock.show("Event");
        }

        // ---- Drag
        const bool dragsPart = m_line.drag >= LineDrag::Move && !m_line.parts.empty();
        if (dragsPart) {
            m_line.moved |= ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * d);
            const size_t first = static_cast<size_t>(std::find_if(m_line.parts.begin(), m_line.parts.end(), [&](const DragPart& p) { return p.key == m_line.key; }) - m_line.parts.begin());
            if (m_line.moved && first < m_line.parts.size()) dragParts(e, first, timeAt(mouse.x) - m_line.grab, snap);
            if (first < m_line.parts.size()) {
                const std::string id = m_line.parts[first].key;
                const NodeDef* n = findNode(e, id);
                std::string say;
                if (n && m_line.drag == LineDrag::Move && m_line.parts[first].movable) say = seconds3(startOf(e, *n));
                else if (n && m_line.drag == LineDrag::From) say = trf("Trim: from %s", seconds3(static_cast<double>(n->from)).c_str());
                else if (n && m_line.drag == LineDrag::To) say = n->to > 0.0f ? trf("Trim: to %s", seconds3(static_cast<double>(n->to)).c_str()) : std::string(tr("Plays to the end of the file"));
                else if (n && m_line.drag == LineDrag::FadeIn) say = trf("fade in %.2f s", static_cast<double>(n->fadeIn));
                else if (n && m_line.drag == LineDrag::FadeOut) say = trf("fade out %.2f s", static_cast<double>(n->fadeOut));
                if (m_line.moved && !say.empty()) ImGui::SetTooltip("%s", say.c_str());
            }
        }
        // Another track takes it when it is let go
        const bool toLane = dragsPart && m_line.drag == LineDrag::Move && m_line.moved && laneUnder >= 0 && laneUnder != m_line.lane && !lanes[static_cast<size_t>(laneUnder)].track.empty();
        const LineDrag shownZone = dragsPart ? m_line.drag : zone;
        if (shownZone == LineDrag::From || shownZone == LineDrag::To) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        else if (shownZone == LineDrag::FadeIn || shownZone == LineDrag::FadeOut) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

        // ---- Draw
        const double step = rulerStep(scale, 64.0 * static_cast<double>(d));
        for (double t = std::floor(m_line.from / step) * step; xOf(t) < x0 + width; t += step) draw->AddLine(ImVec2(xOf(t), origin.y), ImVec2(xOf(t), bottom), faded(mkkit::gray(6), 0.4f));
        const std::vector<Lane> now = dragsPart ? timelineLanes(e) : lanes; // where the drag has put them
        for (size_t i = 0; i < now.size() && i < tops.size(); ++i)
            for (const Block& b : now[i].blocks) {
                const auto row = m_line.rows.find(b.key);
                const float t = tops[i] + static_cast<float>(row == m_line.rows.end() ? b.row : row->second) * rowHeight;
                const ImVec2 a(xOf(b.start), t + d), z(std::max(xOf(b.start + b.seconds), a.x + 3.0f * d), t + rowHeight - d);
                if (b.node.loop && b.key.size()) draw->AddRectFilled(ImVec2(z.x, a.y), ImVec2(std::max(xOf(length), z.x), z.y), faded(mkkit::gray(6), 0.5f), 4.0f * d); // its further rounds
                drawBlock(e, b, a, z, x0, x0 + width, !dragsPart && under && b.key == underKey);
                if (toLane && std::any_of(m_line.parts.begin(), m_line.parts.end(), [&](const DragPart& p) { return p.key == b.key; }))
                    draw->AddRect(ImVec2(a.x, tops[static_cast<size_t>(laneUnder)] + d), ImVec2(z.x, tops[static_cast<size_t>(laneUnder)] + rowHeight - d), accent, 4.0f * d, 0, 2.0f * d);
            }
        for (const MarkerDef& m : e.markers) draw->AddLine(ImVec2(xOf(static_cast<double>(m.at)), origin.y), ImVec2(xOf(static_cast<double>(m.at)), bottom), ImGui::GetColorU32(mkkit::gray(9)));
        if (xOf(length) < x0 + width) draw->AddRectFilled(ImVec2(std::max(xOf(length), x0), origin.y), ImVec2(x0 + width, bottom), ImGui::GetColorU32(ImGuiCol_WindowBg, 0.6f)); // past the end
        draw->AddLine(ImVec2(xOf(length), origin.y), ImVec2(xOf(length), bottom), ImGui::GetColorU32(mkkit::gray(9)));
        const bool ours = !presetShown() && m_sound.kind == DeckKind::Event;
        if (ours && m_sound.active && !m_sound.waiting && m_sound.part == Part::Body) {
            const float x = xOf(m_sound.at);
            draw->AddRectFilled(ImVec2(x - 0.75f * d, origin.y), ImVec2(x + 0.75f * d, bottom), strong);
        }
        draw->PopClipRect();
        if (lanes.empty()) {
            ImGui::SetCursorScreenPos(ImVec2(origin.x, origin.y));
            form::fitText(tr("Add a track or a clip"), ImGui::GetContentRegionAvail().x, ImGuiCol_TextDisabled);
        }

        // ---- Let go
        if (m_line.drag != LineDrag::None && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            if (toLane) {
                std::vector<std::string> keys;
                for (const DragPart& p : m_line.parts)
                    if (p.movable) keys.push_back(p.key);
                const std::string holder = lanes[static_cast<size_t>(laneUnder)].track;
                if (!keys.empty())
                    m_partOp = [this, keys, holder](EventDef& event) {
                        std::vector<double> starts;
                        for (const std::string& key : keys) starts.push_back(startOf(event, *findNode(event, key)));
                        moveParts(event, keys, holder, childNodes(event, holder).size(), Part::Body);
                        const double base = startOf(event, *findNode(event, holder));
                        for (size_t i = 0; i < keys.size(); ++i)
                            if (NodeDef* n = findNode(event, keys[i])) n->at = static_cast<float>(std::max(std::round((starts[i] - base) * 1000.0) / 1000.0, 0.0));
                    };
            } else if (dragsPart && !m_line.moved && !io.KeyCtrl) {
                pickPart(m_line.key, false); // a click on one of several picks that one
            }
            m_line.drag = LineDrag::None;
        }

        // ---- Menus
        if (ImGui::BeginPopup("##partMenu")) {
            if (hasPart(e, m_line.menuKey)) partMenuItems(e, m_line.menuKey);
            else ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        if (ImGui::BeginPopup("##laneMenu")) {
            ImGui::TextDisabled("%s", trf("Add a clip at %s", seconds3(m_line.menuAt).c_str()).c_str());
            if (const std::string file = clipList(); !file.empty()) {
                addClipAt(m_line.menuHolder, file, m_line.menuAt);
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();
    if (m_line.drag != LineDrag::None && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_line.drag = LineDrag::None;
    runPartOp(e);
}

// ---------------------------------------------------------------- Pieces

// Moves, trims or fades what the mouse holds. by: seconds since the press; the parts are as they were then
void App::dragParts(EventDef& e, size_t first, double by, const std::function<double(double)>& snap) {
    const DragPart& held = m_line.parts[first];
    if (m_line.drag == LineDrag::Move && !held.movable) return;
    const auto put = [](float& v, double t) { v = static_cast<float>(std::round(t * 1000.0) / 1000.0); };
    if (m_line.drag == LineDrag::Move) { // either end may snap
        const double start = held.start + by, end = start + held.seconds, atStart = snap(start) - start, atEnd = snap(end) - end;
        by += atStart != 0.0 && (atEnd == 0.0 || std::abs(atStart) <= std::abs(atEnd)) ? atStart : atEnd;
        for (const DragPart& p : m_line.parts)
            if (p.movable) by = std::max(by, -static_cast<double>(p.node.at));
    }
    // The first change of a plain clip makes it a part: the keys held here follow
    std::vector<std::string*> keep = heldParts();
    keep.push_back(&m_line.key);
    for (DragPart& p : m_line.parts) keep.push_back(&p.key);
    for (DragPart& p : m_line.parts) {
        const std::string old = p.key;
        const auto row = m_line.rows.find(old);
        const int shown = row == m_line.rows.end() ? 0 : row->second;
        p.key = nodeOf(e, old, keep);
        m_line.rows[p.key] = shown;
        NodeDef* n = findNode(e, p.key);
        if (!n) continue;
        const NodeDef& was = p.node;
        const double file = clipSeconds(n->clip.name), to = was.to > 0.0f ? static_cast<double>(was.to) : file;
        switch (m_line.drag) {
        case LineDrag::Move:
            if (p.movable) put(n->at, static_cast<double>(was.at) + by);
            break;
        case LineDrag::From: { // what stays keeps its time
            double cut = (snap(p.start + by) - p.start) * p.pitch;
            cut = std::clamp(cut, -static_cast<double>(was.from), std::max(to - static_cast<double>(was.from) - kShortest, 0.0));
            if (p.movable) cut = std::max(cut, -static_cast<double>(was.at) * p.pitch);
            put(n->from, static_cast<double>(was.from) + cut);
            if (p.movable) put(n->at, static_cast<double>(was.at) + cut / p.pitch);
            break;
        }
        case LineDrag::To: {
            const double end = to + (snap(p.start + p.seconds + by) - p.start - p.seconds) * p.pitch;
            put(n->to, end >= file - 0.0005 ? 0.0 : std::max(end, static_cast<double>(was.from) + kShortest));
            break;
        }
        case LineDrag::FadeIn: put(n->fadeIn, std::clamp(static_cast<double>(was.fadeIn) + by * p.pitch, 0.0, std::max(p.seconds * p.pitch - static_cast<double>(was.fadeOut), 0.0))); break;
        case LineDrag::FadeOut: put(n->fadeOut, std::clamp(static_cast<double>(was.fadeOut) - by * p.pitch, 0.0, std::max(p.seconds * p.pitch - static_cast<double>(was.fadeIn), 0.0))); break;
        default: break;
        }
    }
}

void App::addClipAt(const std::string& holder, const std::string& file, double at) {
    m_partOp = [this, holder, file, at](EventDef& e) {
        const bool timed = isTrack(e, holder) || containerOf(e, holder) == Container::Layer;
        const NodeDef* n = findNode(e, holder);
        const double base = n ? startOf(e, *n) : 0.0;
        m_partPicks = {addClip(e, holder, file, timed ? static_cast<float>(std::max(std::round((at - base) * 1000.0) / 1000.0, 0.0)) : 0.0f)};
    };
}

// Adding, the time, and what is seldom needed
void App::drawTimelineBar(EventDef& e) {
    const float d = form::dpi();
    const double from = m_sound.kind == DeckKind::Event && !presetShown() ? m_sound.active && m_sound.paused ? m_sound.at : m_sound.start : 0.0;
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x * 0.45f, 220.0f * d));
    if (const std::string file = clipCombo("##addToTrack", tr("+ Add clip")); !file.empty()) addClipAt(addHolder(e), file, from);
    ImGui::SetItemTooltip("%s", tr("On the selected track, where play starts"));
    ImGui::SameLine();
    if (iconButton(kIconAdd, tr("Add track"))) m_partOp = [this](EventDef& event) { m_partPicks = {addGroup(event, {}, NodeKind::Track, "track")}; };
    ImGui::SameLine();
    if (iconButton(kIconFlag, tr("Add marker"), false, tr("A named time, where play starts"))) addMarker(e, from);
    ImGui::SameLine();
    if (iconButton(kIconFit, tr("Show all of it"), false, tr("The wheel zooms, with Shift it moves along"))) m_line.scale = m_line.from = 0.0;
    ImGui::SameLine();
    if (iconButton(kIconMore, tr("More"))) ImGui::OpenPopup("##timelineMore");
    if (ImGui::BeginPopup("##timelineMore")) {
        if (ImGui::MenuItem(tr("Loop"), nullptr, e.loop)) e.loop = !e.loop;
        if (ImGui::MenuItem(tr("End with the last clip"), nullptr, e.length <= 0.0f)) e.length = 0.0f;
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Use no tracks"), nullptr, false, canDropTimeline(e))) m_partOp = [this](EventDef& event) {
            dropTimeline(event);
            m_partPicks.clear();
            m_partOpen.clear();
        };
        ImGui::SetItemTooltip("%s", tr("What is on them plays together, at the same times"));
        ImGui::EndPopup();
    }
}

// The name of a track and its volume, or what else the lane is
void App::drawLaneHead(EventDef& e, const Lane& lane, float width, float height) {
    const float d = form::dpi();
    if (lane.track.empty()) {
        const bool tracks = std::any_of(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) { return n.kind == NodeKind::Track; });
        form::fitText(lane.part == Part::Start ? tr("Start") : lane.part == Part::End ? tr("End") : tracks ? tr("No track") : tr("Sustain"), width, ImGuiCol_TextDisabled);
        ImGui::SetItemTooltip("%s", lane.part == Part::Start ? tr("Plays first, before the time 0 of the tracks") : lane.part == Part::End ? tr("Plays when the game stops the sound") : tracks ? tr("Plays beside the tracks") : tr("while it plays"));
        return;
    }
    NodeDef& n = *findNode(e, lane.track);
    const ImVec2 min = ImGui::GetCursorScreenPos(), max(min.x + width, min.y + height);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ImGui::InvisibleButton("##track", ImVec2(width, ImGui::GetTextLineHeight() + 3.0f * d))) pickPart(n.id, ImGui::GetIO().KeyCtrl);
    if (partPicked(n.id)) draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_Header), 4.0f * d);
    else if (ImGui::IsItemHovered()) draw->AddRectFilled(min, ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_HeaderHovered), 4.0f * d);
    ImGui::RenderTextEllipsis(draw, ImVec2(min.x + 5.0f * d, min.y + 1.5f * d), max, max.x, n.id.c_str(), nullptr, nullptr);
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        m_partOpen = n.id;
        m_shell.dock.show("Event");
    }
    drawPartMenu(e, n.id);
    ImGui::SetCursorScreenPos(ImVec2(min.x + 5.0f * d, ImGui::GetItemRectMax().y + d));
    ImGui::SetNextItemWidth(std::max(width - 9.0f * d, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * d, 1.0f * d));
    volumeSlider("##volume", n.volume);
    ImGui::PopStyleVar();
    ImGui::SetItemTooltip("%s", tr("Volume"));
}

// A clip as the part of its waveform that plays, a group as those of what is in it. a, z: its corners; left, right: what is seen of the lanes
void App::drawBlock(const EventDef& e, const Block& b, ImVec2 a, ImVec2 z, float left, float right, bool hovered) {
    if (z.x < left || a.x > right) return;
    const float d = form::dpi(), text = ImGui::GetTextLineHeight();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const bool picked = !b.key.empty() && partPicked(b.key), plays = !presetShown() && blockPlays(e, b);
    draw.AddRectFilled(a, z, ImGui::GetColorU32(mkkit::gray(hovered ? 7 : 6)), 4.0f * d);
    draw.PushClipRect(ImVec2(std::max(a.x, left), a.y), ImVec2(std::min(z.x, right), z.y), true);

    // from, seconds: of the file
    const auto stripOf = [&](const Wave* w, double from, double seconds, float x, float end, float top, float bottom, double at) {
        if (!w || w->peaks.empty() || w->seconds <= 0.0 || end - x < 2.0f || seconds <= 0.0) return;
        const float shownLeft = std::max(x, left), shownRight = std::min(end, right);
        if (shownRight <= shownLeft) return;
        const double perPixel = seconds / static_cast<double>(end - x), first = from + static_cast<double>(shownLeft - x) * perPixel, last = from + static_cast<double>(shownRight - x) * perPixel;
        const double n = static_cast<double>(w->peaks.size());
        const size_t i = std::min(static_cast<size_t>(std::max(first / w->seconds, 0.0) * n), w->peaks.size() - 1);
        const size_t j = std::clamp(static_cast<size_t>(std::ceil(std::max(last / w->seconds, 0.0) * n)), i + 1, w->peaks.size());
        drawWave(draw, ImVec2(shownLeft, top), ImVec2(shownRight, bottom), std::vector<float>(w->peaks.begin() + static_cast<std::ptrdiff_t>(i), w->peaks.begin() + static_cast<std::ptrdiff_t>(j)), 2.0f * d,
                 at >= first && last > first ? static_cast<float>((at - first) / (last - first)) : -1.0f);
    };
    const auto strip = [&](const std::string& clip, double from, double seconds, float x, float end, float low, float high, double at) { stripOf(wave(clip), from, seconds, x, end, low, high, at); };
    const auto playedTo = [&](const std::string& node, const std::string& clip) {
        const PartInfo* p = presetShown() ? nullptr : partNow(e, node, clip);
        return p ? p->seconds : -1.0;
    };
    const float top = a.y + text + d, bottom = z.y - 2.0f * d;
    std::string name = b.node.id, detail;
    if (b.node.kind == NodeKind::Clip) {
        name = b.node.clip.name.substr(b.node.clip.name.find_last_of('/') + 1); // npos + 1 is 0
        const std::string node = b.key.find('/') == std::string::npos ? b.node.id : b.node.in;
        strip(b.node.clip.name, static_cast<double>(b.node.from), b.seconds * b.pitch, a.x, z.x, top, bottom, playedTo(node, b.node.clip.name));
    } else if (isSynth(&b.node)) {
        detail = synthText(b.node.synth);
        const Wave* w = synthWave(e.name + "/" + b.node.id, b.node.synth);
        const double seconds = w ? std::min(b.seconds * b.pitch, w->seconds) : 0.0;
        stripOf(w, 0.0, seconds, a.x, b.seconds > 0.0 ? a.x + (z.x - a.x) * static_cast<float>(seconds / (b.seconds * b.pitch)) : z.x, top, bottom, playedTo(b.node.id, synthClip(b.node.id)));
    } else if (!b.key.empty()) { // up to four clips, one below the other
        struct Inside {
            const std::string* clip;
            const NodeDef* node; // of a clip that is a part
            std::string holder;
            double start;
        };
        std::vector<Inside> all;
        size_t synths = 0; // counted, but not drawn
        for (const ClipRef& c : b.node.clips) all.push_back({&c.name, nullptr, b.node.id, 0.0});
        for (const NodeDef& n : e.nodes) {
            if (n.id == b.node.id || !isInside(e, n.id, b.node.id)) continue;
            synths += isSynth(&n);
            if (n.kind == NodeKind::Clip) all.push_back({&n.clip.name, &n, {}, startOf(e, n) - b.start});
            for (const ClipRef& c : n.clips) all.push_back({&c.name, nullptr, n.id, startOf(e, n) - b.start});
        }
        detail = trf("%s of %d", containerText(b.node.container), static_cast<int>(all.size() + synths));
        const size_t shown = std::min<size_t>(all.size(), 4);
        const float each = (bottom - top) / static_cast<float>(std::max<size_t>(shown, 1)), pixels = b.seconds > 0.0 ? (z.x - a.x) / static_cast<float>(b.seconds) : 0.0f;
        for (size_t i = 0; i < shown; ++i) {
            const Inside& in = all[i];
            const double file = clipSeconds(*in.clip), from = in.node ? static_cast<double>(in.node->from) : 0.0, to = in.node && in.node->to > 0.0f ? static_cast<double>(in.node->to) : file;
            const float x = a.x + static_cast<float>(in.start) * pixels;
            strip(*in.clip, from, to - from, x, x + static_cast<float>((to - from) / b.pitch) * pixels, top + static_cast<float>(i) * each, top + static_cast<float>(i + 1) * each,
                  playedTo(in.node ? in.node->id : in.holder, *in.clip));
        }
    }
    if (b.node.kind == NodeKind::Clip && b.seconds > 0.0) { // what the fades take is darker
        const float pixels = (z.x - a.x) / static_cast<float>(b.seconds * b.pitch), in = a.x + b.node.fadeIn * pixels, out = z.x - b.node.fadeOut * pixels;
        const ImU32 dark = ImGui::GetColorU32(ImGuiCol_WindowBg, 0.65f), line = ImGui::GetColorU32(mkkit::gray(11));
        if (b.node.fadeIn > 0.0f) draw.AddTriangleFilled(a, ImVec2(in, a.y), ImVec2(a.x, z.y), dark), draw.AddLine(ImVec2(a.x, z.y), ImVec2(in, a.y), line);
        if (b.node.fadeOut > 0.0f) draw.AddTriangleFilled(ImVec2(out, a.y), ImVec2(z.x, a.y), z, dark), draw.AddLine(ImVec2(out, a.y), z, line);
        if ((hovered || picked) && z.x - a.x > 24.0f * d) {
            const float r = 3.5f * d;
            for (const float x : {std::max(in, a.x + r + d), std::min(out, z.x - r - d)}) draw.AddCircleFilled(ImVec2(x, a.y + r + d), r, ImGui::GetColorU32(mkkit::textStrong()));
        }
    }
    const float nameX = std::max(a.x, left) + 5.0f * d;
    draw.AddText(ImVec2(nameX, a.y + d), ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
    if (!detail.empty()) draw.AddText(ImVec2(nameX + ImGui::CalcTextSize(name.c_str()).x + 8.0f * d, a.y + d), ImGui::GetColorU32(ImGuiCol_TextDisabled), detail.c_str());
    draw.PopClipRect();
    if (picked || plays) draw.AddRect(a, z, ImGui::GetColorU32(picked ? mkkit::textStrong() : mkkit::accent()), 4.0f * d, 0, picked ? 2.0f * d : 1.5f * d);
}

// ---------------------------------------------------------------- Markers

void App::addMarker(EventDef& e, double at) {
    const std::string name = freeId(e, "marker");
    e.markers.push_back({name, static_cast<float>(std::round(at * 1000.0) / 1000.0)});
    openMarker(e, static_cast<int>(e.markers.size()) - 1);
}

void App::openMarker(const EventDef& e, int index) {
    std::snprintf(m_line.name, sizeof(m_line.name), "%s", e.markers[static_cast<size_t>(index)].name.c_str());
    m_line.marker = index;
    m_line.askMarker = true;
}

void App::drawMarkerPopup(EventDef& e) {
    if (std::exchange(m_line.askMarker, false)) ImGui::OpenPopup("##marker");
    if (!ImGui::BeginPopup("##marker")) return;
    if (m_line.marker < 0 || m_line.marker >= static_cast<int>(e.markers.size())) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    MarkerDef& m = e.markers[static_cast<size_t>(m_line.marker)];
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(180.0f * form::dpi());
    const bool enter = ImGui::InputText("##name", m_line.name, sizeof(m_line.name), ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    if ((enter || ImGui::IsItemDeactivatedAfterEdit()) && m.name != m_line.name) {
        const std::string next = m_line.name;
        if (!validId(next)) notify(tr("Names of parts use letters, digits, _ and - only"), true);
        else if (freeId(e, next) != next) notify(trf("Name already used: %s", next.c_str()), true);
        else m.name = next;
        std::snprintf(m_line.name, sizeof(m_line.name), "%s", m.name.c_str());
    }
    if (enter) ImGui::CloseCurrentPopup();
    ImGui::SetNextItemWidth(180.0f * form::dpi());
    if (ImGui::DragFloat("##at", &m.at, 0.005f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp)) dragged(m.at, 1.0f);
    if (ImGui::MenuItem(iconFont ? (std::string(kIconRemove) + "  " + tr("Remove")).c_str() : tr("Remove"))) e.markers.erase(e.markers.begin() + m_line.marker);
    ImGui::EndPopup();
}

} // namespace mkaudio::tool
