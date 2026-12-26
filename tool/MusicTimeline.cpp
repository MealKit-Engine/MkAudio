// The timeline of a music track in App (App.h): a ruler of bars with the tempo changes, a ribbon of sections, and the waveform of the first stem with
// the loop and the markers. All three share the zoom of the waveform (WaveView). What the edits mean is in MusicEdit.h.
#include "App.h"
#include "AppShared.h"
#include "Markers.h"
#include "MusicEdit.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <tuple>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

float rounded(double seconds) { return static_cast<float>(std::round(seconds * 100000.0) / 100000.0); }
bool close(double a, double b) { return std::fabs(a - b) < 0.0005; }

ImU32 faded(ImVec4 color, float alpha) {
    color.w *= alpha;
    return ImGui::GetColorU32(color);
}

} // namespace

// The ruler and the ribbon above the waveform, one item so a drag goes on while what is under it changes
void App::drawMusicRibbon(MusicDef& d, bool onDeck, WaveView& view, double length) {
    using Drag = MusicRibbon::Drag;
    MusicRibbon& r = m_ribbon;
    const float dpi = form::dpi(), pad = 6.0f * dpi, line = ImGui::GetTextLineHeight();
    const float ruler = line + 6.0f * dpi, ribbon = d.sections.empty() ? 0.0f : line + 8.0f * dpi;
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), std::floor(ruler + ribbon)), max(min.x + size.x, min.y + size.y);
    ImGui::InvisibleButton("##ribbon", size);
    const bool hovered = ImGui::IsItemHovered(), pressed = ImGui::IsItemActivated(), held = ImGui::IsItemActive(), released = ImGui::IsItemDeactivated();
    if (length <= 0.0) return;
    if (view.end <= view.begin || view.end > length + 1e-9) view.begin = 0.0, view.end = length;
    const float left = min.x + pad, right = std::max(max.x - pad, left + 1.0f), split = min.y + ruler;
    const double scale = static_cast<double>(right - left) / (view.end - view.begin); // pixels a second
    const auto xOf = [&](double t) { return left + static_cast<float>((t - view.begin) * scale); };
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const double under = std::clamp(view.begin + static_cast<double>(mouse.x - left) / scale, 0.0, length);
    const bool free = ImGui::GetIO().KeyShift || ImGui::GetIO().KeyAlt;
    const auto snapped = [&](double t) { return free ? t : nearestBar(d, t); };

    // ---- What is under the mouse
    if (r.track != d.name) r = {.track = d.name}; // another track, or it has a new name
    const float grip = 5.0f * dpi;
    const auto near = [&](double t) { return std::fabs(mouse.x - xOf(t)) <= grip; };
    const auto tempoText = [](const TempoDef& t) { return t.beats ? mkkit::format("%.6g, %u", static_cast<double>(t.bpm), t.beats) : mkkit::format("%.6g", static_cast<double>(t.bpm)); };
    const auto what = [&]() -> std::pair<Drag, int> {
        if (mouse.y < split) {
            for (size_t i = d.tempos.size(); i-- > 0;) {
                const float x = xOf(static_cast<double>(d.tempos[i].at));
                if (mouse.x >= x - 2.0f * dpi && mouse.x <= x + 8.0f * dpi + ImGui::CalcTextSize(tempoText(d.tempos[i]).c_str()).x) return {Drag::Tempo, static_cast<int>(i)};
            }
            return {Drag::Seek, -1};
        }
        for (size_t i = 0; i < d.sections.size(); ++i) // a start before the end of the one that touches it: the same border
            if (d.sections[i].from > 0.0f && near(static_cast<double>(d.sections[i].from))) return {Drag::Start, static_cast<int>(i)};
        for (size_t i = 0; i < d.sections.size(); ++i)
            if (near(sectionEnd(d, i, length))) return {Drag::End, static_cast<int>(i)};
        const int in = sectionAt(d, under, length);
        return {in < 0 ? Drag::None : Drag::Whole, in};
    };
    const auto count = [&](Drag k) { return static_cast<int>(k == Drag::Tempo ? d.tempos.size() : d.sections.size()); };
    if (r.drag != Drag::None && r.drag != Drag::Seek && (r.index < 0 || r.index >= count(r.drag))) r.drag = Drag::None; // it was removed meanwhile
    if (pressed) {
        std::tie(r.drag, r.index) = what();
        r.moved = false;
        const double at = r.drag == Drag::Tempo ? static_cast<double>(d.tempos[static_cast<size_t>(r.index)].at)
                          : r.drag == Drag::End ? sectionEnd(d, static_cast<size_t>(r.index), length)
                          : r.index >= 0        ? static_cast<double>(d.sections[static_cast<size_t>(r.index)].from)
                                                : under;
        r.grab = under - at;
        if (r.drag == Drag::Whole || r.drag == Drag::Start || r.drag == Drag::End) m_sectionShown = d.sections[static_cast<size_t>(r.index)].name;
    }
    const auto [hot, hotIndex] = held ? std::pair(r.drag, r.index) : hovered ? what() : std::pair(Drag::None, -1);
    if (hot == Drag::Start || hot == Drag::End || (hot == Drag::Tempo && r.moved)) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);

    // ---- Drags
    if (held && !pressed && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 3.0f * dpi)) r.moved = true;
    if (held && r.moved && r.drag != Drag::None && r.drag != Drag::Seek) {
        if (m_music.active) m_holdApply = true; // it hears the end of the drag
        const double t = snapped(view.begin + static_cast<double>(mouse.x - left) / scale - r.grab);
        const auto i = static_cast<size_t>(r.index);
        switch (r.drag) {
        case Drag::Start: moveSectionStart(d, i, t, length); break;
        case Drag::End: moveSectionEnd(d, i, t, length); break;
        case Drag::Whole: moveSection(d, i, t, length); break;
        case Drag::Tempo: { // between its neighbors: the lines stay in order. The bars before it are what it snaps to
            MusicDef before = d;
            before.tempos.resize(i);
            const double wish = view.begin + static_cast<double>(mouse.x - left) / scale - r.grab;
            const double least = (i > 0 ? static_cast<double>(d.tempos[i - 1].at) : static_cast<double>(d.offset)) + 0.01, most = i + 1 < d.tempos.size() ? static_cast<double>(d.tempos[i + 1].at) - 0.01 : length;
            d.tempos[i].at = rounded(std::clamp(free ? wish : nearestBar(before, wish), least, std::max(least, most)));
            break;
        }
        default: break;
        }
        for (SectionDef& s : d.sections) s.from = rounded(static_cast<double>(s.from)), s.to = rounded(static_cast<double>(s.to));
    }
    if (released) {
        if (r.drag == Drag::Seek) {
            if (onDeck && m_music.active) seekDeck(m_music, under);
            else playMusic(std::string(d.name), under);
        }
        r.drag = Drag::None;
    }
    if (hovered && hot == Drag::Whole && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) playMusic(std::string(d.name), static_cast<double>(d.sections[static_cast<size_t>(hotIndex)].from));
    if (hovered && !held) {
        if (hot == Drag::Seek) ImGui::SetTooltip("%s", trf("Play from %s s", mkkit::format("%.2f", under).c_str()).c_str());
        else if (hot == Drag::Tempo) ImGui::SetTooltip("%s", tr("Drag: another time. Right-click: tempo and beats"));
        else if (hot == Drag::Whole) ImGui::SetTooltip("%s", tr("Drag it or its edges, from bar to bar (Shift: anywhere). Double-click plays it"));
    }

    // ---- Menu
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        r.menuAt = under;
        std::tie(r.menu, r.menuIndex) = what();
        if (r.menu != Drag::Tempo && r.menu != Drag::Seek && r.menuIndex >= 0) m_sectionShown = d.sections[static_cast<size_t>(r.menuIndex)].name;
    }
    if (ImGui::BeginPopupContextItem("##ribbonMenu")) {
        if (r.menu == Drag::Tempo && r.menuIndex >= 0 && r.menuIndex < static_cast<int>(d.tempos.size())) {
            TempoDef& t = d.tempos[static_cast<size_t>(r.menuIndex)];
            ImGui::SetNextItemWidth(130.0f * dpi);
            ImGui::DragFloat("##bpm", &t.bpm, 0.5f, 20.0f, 400.0f, "%.6g BPM", ImGuiSliderFlags_AlwaysClamp);
            int beats = static_cast<int>(t.beats);
            ImGui::SetNextItemWidth(130.0f * dpi);
            if (ImGui::SliderInt("##beats", &beats, 0, 12, beats ? tr("%d beats per bar") : tr("beats as before"), ImGuiSliderFlags_AlwaysClamp)) t.beats = static_cast<uint32_t>(beats);
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Remove the tempo change"))) d.tempos.erase(d.tempos.begin() + r.menuIndex), r.menuIndex = -1;
        } else {
            const double at = snapped(r.menuAt);
            const bool inside = std::none_of(d.sections.begin(), d.sections.end(), [&](const SectionDef& s) { return std::fabs(static_cast<double>(s.from) - at) < kLeastSection; });
            if (ImGui::MenuItem(sectionAt(d, at, length) >= 0 ? tr("Split the section here") : tr("Add a section here"), nullptr, false, inside)) {
                if (const std::string made = splitSection(d, at, length); !made.empty()) m_sectionShown = made;
            }
            const bool fits = at > static_cast<double>(d.offset) && std::none_of(d.tempos.begin(), d.tempos.end(), [&](const TempoDef& t) { return close(static_cast<double>(t.at), at); });
            if (ImGui::MenuItem(tr("Change the tempo here"), nullptr, false, fits)) {
                const auto next = std::find_if(d.tempos.begin(), d.tempos.end(), [&](const TempoDef& t) { return static_cast<double>(t.at) > at; });
                TempoDef t;
                t.at = rounded(at), t.bpm = next == d.tempos.begin() ? d.bpm : std::prev(next)->bpm;
                d.tempos.insert(next, t);
            }
        }
        ImGui::EndPopup();
    }

    // ---- Picture
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.PushClipRect(min, max, true);
    draw.AddRectFilled(min, ImVec2(max.x, split), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    const ImU32 dim = ImGui::GetColorU32(mkkit::gray(11));
    eachBar(d, view, length, scale, 34.0 * static_cast<double>(dpi), [&](double t, uint32_t bar) {
        const float x = xOf(t);
        draw.AddLine(ImVec2(x, split - 5.0f * dpi), ImVec2(x, split), dim);
        const std::string number = std::to_string(bar + 1);
        const bool covered = std::any_of(d.tempos.begin(), d.tempos.end(), [&](const TempoDef& tempo) { // the flag is there
            const float f = xOf(static_cast<double>(tempo.at));
            return x + ImGui::CalcTextSize(number.c_str()).x + 4.0f * dpi > f && x < f + 10.0f * dpi + ImGui::CalcTextSize(tempoText(tempo).c_str()).x;
        });
        if (!covered) draw.AddText(ImVec2(x + 3.0f * dpi, min.y + 1.0f * dpi), dim, number.c_str());
    });
    for (size_t i = 0; i < d.tempos.size(); ++i) {
        const float x = xOf(static_cast<double>(d.tempos[i].at));
        const bool lit = hot == Drag::Tempo && hotIndex == static_cast<int>(i);
        const std::string text = tempoText(d.tempos[i]);
        draw.AddRectFilled(ImVec2(x, min.y + 1.0f * dpi), ImVec2(x + ImGui::CalcTextSize(text.c_str()).x + 8.0f * dpi, min.y + line + 3.0f * dpi), ImGui::GetColorU32(mkkit::gray(lit ? 7 : 6)), 3.0f * dpi);
        draw.AddLine(ImVec2(x, min.y), ImVec2(x, split), ImGui::GetColorU32(mkkit::textStrong()), 1.5f * dpi);
        draw.AddText(ImVec2(x + 4.0f * dpi, min.y + 2.0f * dpi), ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
    }
    const MusicInfo info = m_audio ? m_mixer.music() : MusicInfo{};
    for (const int k : sectionsByTime(d)) {
        const SectionDef& s = d.sections[static_cast<size_t>(k)];
        const ImVec2 a(xOf(static_cast<double>(s.from)) + 0.5f * dpi, split + 2.0f * dpi), b(xOf(sectionEnd(d, static_cast<size_t>(k), length)) - 0.5f * dpi, max.y - 1.0f * dpi);
        if (b.x < min.x || a.x > max.x) continue;
        const bool shown = s.name == m_sectionShown, plays = onDeck && m_music.active && !m_music.waiting && info.section == s.name;
        const bool lit = hotIndex == k && (hot == Drag::Whole || hot == Drag::Start || hot == Drag::End);
        draw.AddRectFilled(a, b, plays ? faded(mkkit::accent(), 0.55f) : ImGui::GetColorU32(mkkit::gray(lit ? 7 : 6)), 3.0f * dpi);
        if (shown) draw.AddRect(a, b, ImGui::GetColorU32(mkkit::accent()), 3.0f * dpi, 0, 1.5f * dpi);
        draw.PushClipRect(a, b, true);
        draw.AddText(ImVec2(std::max(a.x, min.x) + 5.0f * dpi, a.y + 2.0f * dpi), ImGui::GetColorU32(mkkit::textStrong()), s.name.c_str());
        draw.PopClipRect();
    }
    if (onDeck && m_music.active && !m_music.waiting) draw.AddLine(ImVec2(xOf(m_music.at), min.y), ImVec2(xOf(m_music.at), max.y), ImGui::GetColorU32(mkkit::textStrong()), dpi);
    draw.PopClipRect();
}

// The bar lines in sight, as many as leave `room` pixels between two of them
void App::eachBar(const MusicDef& d, const WaveView& view, double length, double scale, double room, const std::function<void(double, uint32_t)>& visit) {
    const std::vector<TempoPart> map = tempoMap(d);
    for (size_t i = 0; i < map.size(); ++i) {
        const TempoPart& p = map[i];
        const double bar = p.beat * p.beats, end = std::min(i + 1 < map.size() ? map[i + 1].at : length, view.end);
        if (bar <= 0.0 || end <= view.begin) continue;
        uint32_t step = 1;
        while (static_cast<double>(step) * bar * scale < room && step < 1u << 20) step *= 2;
        const double first = std::max(std::floor((view.begin - p.at) / (bar * step)), 0.0);
        for (double k = first * step; p.at + k * bar < end - 1e-6; k += step) visit(p.at + k * bar, p.bar + static_cast<uint32_t>(k));
    }
}

// The first stem of a track: its bars and sections, where the music loops, its markers
void App::drawMusicTimeline(MusicDef& d, bool onDeck) {
    const ClipRef* const stem = firstStem(d);
    const std::string path = stem ? resolveClip(stem->name) : std::string();
    const Wave* w = path.empty() ? nullptr : waveOf(path);
    if (!w) return;
    const FineWave* fine = fineWave(path);
    WaveShape shape;
    shape.trims = false;
    shape.loop = d.loop;
    shape.loopFrom = static_cast<double>(d.loopStart), shape.loopTo = static_cast<double>(d.loopEnd);
    const double length = fine ? fine->seconds : w->seconds;
    WaveView& view = waveView("music " + path);
    drawMusicRibbon(d, onDeck, view, length);

    WaveMarks marked;
    for (const MarkerDef& m : d.markers) marked.items.push_back({m.name, static_cast<double>(m.at), 0.0, length});
    marked.snap = [&](double at, double) { return nearestBeat(d, at); };
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, 1.0f), dpi = form::dpi(), left = min.x + 6.0f * dpi, right = std::max(min.x + width - 6.0f * dpi, left + 1.0f);
    const WaveEdit edit = waveEditor(view, fine, w->peaks, length, shape, onDeck && m_music.active && !m_music.waiting ? m_music.at : -1.0, 84.0f, &marked);
    if (length > 0.0) {
        const double scale = static_cast<double>(right - left) / std::max(view.end - view.begin, 1e-6);
        const ImU32 color = faded(mkkit::textStrong(), 0.12f), border = faded(mkkit::textStrong(), 0.35f);
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        const float bottom = min.y + std::floor(84.0f * dpi);
        const auto line = [&](double t, ImU32 c) {
            if (const float x = left + static_cast<float>((t - view.begin) * scale); x >= left && x <= right) draw.AddLine(ImVec2(x, min.y), ImVec2(x, bottom), c, dpi);
        };
        eachBar(d, view, length, scale, 10.0 * static_cast<double>(dpi), [&](double t, uint32_t) { line(t, color); });
        for (const SectionDef& s : d.sections) line(static_cast<double>(s.from), border);
    }
    if (edit.marker >= 0) d.markers[static_cast<size_t>(edit.marker)].at = rounded(marked.items[static_cast<size_t>(edit.marker)].at);
    if (edit.changed) d.loopStart = rounded(shape.loopFrom), d.loopEnd = rounded(shape.loopTo);
    if (edit.holding && m_music.active) m_holdApply = true;
    // Every move would open the files again: it goes there once, on release
    if (edit.released) {
        if (onDeck && m_music.active) seekDeck(m_music, edit.at);
        else playMusic(std::string(d.name), edit.at);
    }
    waveMenu([&] { playMusic(std::string(d.name), 0.0); }, false, [&] {
        if (!ImGui::MenuItem(tr("Add a marker here"))) return;
        const std::string name = freeMarker(d, "marker");
        d.markers.push_back({name, rounded(nearestBeat(d, view.menuAt))});
        showMarker("music", d.name, name, false);
    });

    // ---- Below it: the seam, sections, and what an audio editor wrote into the file
    bool row = false;
    const float around = ImGui::GetStyle().FramePadding.x * 2.0f;
    if (d.loop) {
        const double end = d.loopEnd > 0.0f ? static_cast<double>(d.loopEnd) : w->seconds;
        ImGui::BeginDisabled(!m_audio);
        if (ImGui::Button(tr("Play the seam"))) playMusic(std::string(d.name), std::max(end - 1.0, 0.0));
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("From a second before the loop goes back"));
        row = true;
    }
    if (d.sections.empty()) {
        if (row) form::sameLineIfFits(ImGui::CalcTextSize(tr("Use sections")).x + around);
        if (ImGui::Button(tr("Use sections"))) {
            useSections(d);
            m_sectionShown = d.sections.back().name;
        }
        ImGui::SetItemTooltip("%s", tr("Named parts of the file, and rules for where the music goes after each. It sounds the same until you change them."));
        row = true;
    }
    if (!fine) return;
    const WavMarks& marks = fine->marks;
    const bool loop = marks.loop && !(d.loop && close(static_cast<double>(d.loopStart), marks.loopFrom) &&
                                      (close(static_cast<double>(d.loopEnd), marks.loopTo) || (d.loopEnd == 0.0f && close(marks.loopTo, fine->seconds))));
    const auto known = [&](const WavMarks::Mark& m) { return holds(d.markers, m.name); };
    const bool markers = !std::all_of(marks.marks.begin(), marks.marks.end(), known);
    if (!loop && !markers) return;
    const char* text = loop && markers ? tr("Markers and loop in the file") : loop ? tr("Loop in the file") : tr("Markers in the file");
    if (row) form::sameLineIfFits(ImGui::CalcTextSize(text).x + ImGui::CalcTextSize(tr("Copy into the track")).x + around);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", text);
    ImGui::SameLine();
    if (ImGui::Button(tr("Copy into the track"))) {
        if (loop) {
            d.loop = true;
            d.loopStart = rounded(marks.loopFrom);
            d.loopEnd = close(marks.loopTo, fine->seconds) ? 0.0f : rounded(marks.loopTo);
        }
        for (const WavMarks::Mark& m : marks.marks)
            if (!known(m)) d.markers.push_back({freeMarker(d, m.name), rounded(m.at)});
    }
}

} // namespace mkaudio::tool
