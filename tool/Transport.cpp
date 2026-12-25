// Playing things in App (App.h): the transport (play, pause, stop, loop, from a point), the waveforms that move it, and the Preview panel.
// Two decks: a sound (the selected event, or one clip alone) and a music track, so an event can be heard over the music.
#include "App.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/List.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

// "0.39", and "1:02.4" from a minute on
std::string timeText(double seconds) {
    if (seconds < 60.0) return mkkit::format("%.2f", seconds);
    return mkkit::format("%d:%04.1f", static_cast<int>(seconds / 60.0), std::fmod(seconds, 60.0));
}

} // namespace

// ---------------------------------------------------------------- Decks

void App::playEvent(double from) {
    if (!m_audio || !eventSelected()) return;
    const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    if (m_previewFor != m_selected) {
        m_previewFor = m_selected;
        m_params.clear();
    }
    // Plays of a short event overlap like in the game. A clip alone, a paused or an endless one makes room for the new one
    if (m_sound.active && (m_sound.kind == DeckKind::Clip || m_sound.paused || endless(m_sound.name))) m_mixer.stop(m_sound.handle);
    Handle sound;
    withParams(e, [&](std::initializer_list<Param> params) { sound = m_mixer.play(e.name, m_place, params); });
    m_sound = {.kind = DeckKind::Event, .name = e.name, .handle = sound,
               .start = from, .at = from, .began = m_time, .active = true};
    m_soundFor = m_selected;
    m_mixer.setOcclusion(m_sound.handle, m_occlusion);
    if (from > 0.0) m_mixer.seek(m_sound.handle, from);
}

void App::playClip(const std::string& path, double from) {
    if (!m_audio || path.empty()) return;
    if (m_sound.active && m_sound.kind == DeckKind::Event) m_mixer.stop(m_sound.handle);
    m_sound = {.kind = DeckKind::Clip, .name = path, .handle = m_mixer.playFile(path, 1.0f, from, m_loop), .start = from, .at = from, .began = m_time, .active = true};
    m_soundFor = m_selected;
}

void App::playMusic(const std::string& name, double from) {
    if (!m_audio || name.empty()) return;
    m_musicTry = {};
    // Another track goes over to this one at its transition point, as in the game; else it starts right there
    if (m_music.active && !m_music.paused && m_music.name != name && from <= 0.0) m_mixer.playMusic(name);
    else m_mixer.playMusicFrom(name, from);
    m_music = {.kind = DeckKind::Music, .name = name, .handle = {}, .start = from, .at = from, .began = m_time, .active = true};
}

bool App::endless(const std::string& event) const {
    if (m_trial && m_trial->name == event && m_trialSeam) return true;
    return std::any_of(m_file.events.begin(), m_file.events.end(),
                       [&](const EventDef& e) {
                           return e.name == event && (e.loop || e.repeatMin > 0.0f || e.repeatMax > 0.0f || std::any_of(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) { return n.loop; }));
                       });
}

void App::toggleSound() {
    if (m_sound.active) {
        m_sound.paused = !m_sound.paused;
        m_mixer.pause(m_sound.handle, m_sound.paused);
    } else if (m_sound.kind == DeckKind::Clip) {
        playClip(std::string(m_sound.name), m_sound.start);
    } else {
        playEvent(m_sound.start);
    }
}

void App::toggleMusic(const std::string& name) {
    if (!m_music.active || m_music.name != name) {
        playMusic(name, m_music.name == name ? m_music.start : 0.0);
    } else if (m_music.paused) {
        const double start = m_music.start;
        playMusic(name, m_music.at);
        m_music.start = start;
    } else { // the runtime has no pause for music: it stops here and goes on from here
        m_mixer.stopMusic(0.02f);
        m_music.paused = true;
    }
}

void App::togglePlay() {
    if (m_musicFocused && m_musicSelected >= 0 && m_musicSelected < static_cast<int>(m_file.music.size()))
        toggleMusic(std::string(m_file.music[static_cast<size_t>(m_musicSelected)].name));
    else toggleSound();
}

void App::playFromStart() {
    if (m_musicFocused && m_musicSelected >= 0 && m_musicSelected < static_cast<int>(m_file.music.size()))
        playMusic(std::string(m_file.music[static_cast<size_t>(m_musicSelected)].name), 0.0);
    else if (m_sound.kind == DeckKind::Clip) playClip(std::string(m_sound.name), 0.0);
    else playEvent(0.0);
}

// The way the game's say("name") does: lines wait for each other
void App::sayLine() {
    if (!m_audio || !eventSelected()) return;
    const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    withParams(e, [&](std::initializer_list<Param> params) { m_mixer.say2D(e.name, params); });
}

// An event with an end part goes on with that, as in the game; the rest stops. A second stop cuts it
bool App::stopToEnd() {
    if (!m_sound.active || m_sound.paused || m_sound.ending || m_sound.part == Part::End || m_sound.kind != DeckKind::Event) return false;
    const auto e = std::find_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == m_sound.name; });
    if (e == m_file.events.end() || std::none_of(e->nodes.begin(), e->nodes.end(), [](const NodeDef& n) { return n.in.empty() && n.part == Part::End; })) return false;
    std::vector<VoiceInfo> voices;
    m_mixer.voices(voices);
    for (const VoiceInfo& v : voices)
        if (v.event != m_sound.name) m_mixer.stop(v.handle); // overlapping plays of the same event end the way this one does
    m_mixer.stopMusic(0.1f);
    m_music.active = m_music.paused = m_music.waiting = false;
    m_music.at = m_music.start;
    m_mixer.stop(m_sound.handle);
    m_sound.ending = true;
    return true;
}

// Everything that sounds. When nothing does, the decks go back to the beginning
void App::stopAll() {
    m_musicTry = {};
    if (m_boardFrom < 0.0 && stopToEnd()) return;
    stopRows();
    const bool idle = !m_sound.active && !m_music.active && m_mixer.stats().realVoices + m_mixer.stats().virtualVoices == 0;
    m_mixer.stopAll();
    m_mixer.stopMusic(0.1f);
    for (Deck* d : {&m_sound, &m_music}) {
        if (idle) d->start = 0.0;
        d->active = d->paused = d->waiting = d->ending = false;
        d->at = d->start;
    }
}

void App::seekDeck(Deck& deck, double seconds) {
    deck.start = deck.at = seconds;
    if (deck.kind == DeckKind::Music) {
        if (deck.active && !deck.paused) playMusic(std::string(deck.name), seconds);
    } else if (deck.active) {
        m_mixer.seek(deck.handle, seconds);
    }
}

void App::setLoop(bool on) {
    m_loop = on;
    if (!m_sound.active || m_sound.kind != DeckKind::Clip) return; // an event starts again when it has ended (updateDecks)
    const Deck was = m_sound;
    playClip(was.name, was.at);
    m_sound.start = was.start;
    if (was.paused) toggleSound();
}

void App::updateDecks() {
    if (m_soundFor != m_selected) { // the transport is about the selected event: a short sound rings out, the rest ends
        m_soundFor = m_selected;
        if (m_sound.active && (m_sound.paused || (m_sound.kind == DeckKind::Clip ? m_loop : endless(m_sound.name)))) m_mixer.stop(m_sound.handle, 0.1f);
        m_sound = {};
    }
    if (m_sound.active) {
        const Playhead p = m_mixer.playhead(m_sound.handle);
        if (p.valid) {
            m_sound.at = p.seconds;
            m_sound.clip = p.clip;
            m_sound.waiting = p.waiting;
            m_sound.part = p.part;
            m_sound.length = p.timeline ? p.length : 0.0;
        } else {
            const bool heard = m_time - m_sound.began > 0.05; // else it was dropped at once (no clip, cooldown): don't try forever
            const bool ended = std::exchange(m_sound.ending, false); // by the user
            m_sound.active = m_sound.paused = m_sound.waiting = false;
            m_sound.part = Part::Body;
            m_sound.at = m_sound.start;
            if (m_loop && heard && !ended && m_sound.kind == DeckKind::Event) playEvent(m_sound.start);
        }
    }
    m_parts.clear();
    if (m_sound.active) m_mixer.parts(m_sound.handle, m_parts);
    updateValues();
    if (!m_musicTry.to.empty() && m_time >= m_musicTry.when) playMusic(std::string(m_musicTry.to), 0.0); // goes over as in the game
    if (m_music.active && !m_music.paused) {
        const MusicInfo info = m_mixer.music();
        m_music.waiting = info.track != m_music.name && info.playlist != m_music.name; // of a playlist, `track` is the one it is at
        if (!m_music.waiting && info.length > 0.0) m_music.at = info.seconds;
        if (m_music.waiting && info.next != m_music.name && m_time - m_music.began > 0.3) { // ended, or never started
            m_music.active = m_music.waiting = false;
            m_music.at = m_music.start;
        }
    }
}

// ---------------------------------------------------------------- Waveforms

// A full width waveform. A press or drag on it gives the point under the mouse. at: the playhead, below 0: none. start: where play begins
App::WavePick App::waveStrip(const Wave* w, float height, double at, double start, double& seconds) {
    const float dpi = ImGui::GetStyle().FontScaleDpi, pad = 6.0f * dpi;
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), std::floor(height * dpi));
    const ImVec2 max(min.x + size.x, min.y + size.y);
    ImGui::InvisibleButton("##wave", size);
    const bool usable = w && !w->failed && w->seconds > 0.0;
    const std::string length = !w ? std::string() : w->failed ? std::string(tr("This file can't be read")) : w->peaks.empty() ? std::string() : timeText(w->seconds) + " s";
    const ImVec2 text = ImGui::CalcTextSize(length.c_str());
    const float left = min.x + pad, right = std::max(max.x - text.x - pad * 2.0f, left + 1.0f);
    const float mouse = std::clamp((ImGui::GetIO().MousePos.x - left) / (right - left), 0.0f, 1.0f);
    const auto xOf = [&](double t) { return left + static_cast<float>(std::clamp(t / w->seconds, 0.0, 1.0)) * (right - left); };
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, max, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), 4.0f * dpi);
    if (w) drawWave(draw, ImVec2(left, min.y + 3.0f * dpi), ImVec2(right, max.y - 3.0f * dpi), w->peaks, 3.0f * dpi, usable && at >= 0.0 ? static_cast<float>(at / w->seconds) : -1.0f);
    draw.AddText(ImVec2(max.x - text.x - pad, min.y + (size.y - text.y) * 0.5f), ImGui::GetColorU32(w && w->failed ? mkkit::danger() : mkkit::gray(11)), length.c_str());
    if (!usable) return WavePick::None;
    const auto line = [&](float x, ImU32 color) { draw.AddRectFilled(ImVec2(x - 0.5f * dpi, min.y), ImVec2(x + 0.5f * dpi, max.y), color); };
    if (start > 0.0) { // a small flag where play starts
        const float x = xOf(start);
        line(x, ImGui::GetColorU32(mkkit::gray(9)));
        draw.AddTriangleFilled(ImVec2(x, min.y), ImVec2(x + 5.0f * dpi, min.y), ImVec2(x, min.y + 5.0f * dpi), ImGui::GetColorU32(mkkit::gray(9)));
    }
    if (at >= 0.0) line(xOf(at), ImGui::GetColorU32(mkkit::textStrong()));
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        line(left + mouse * (right - left), ImGui::GetColorU32(mkkit::gray(11)));
        ImGui::SetTooltip("%s", trf("Play from %s s", timeText(static_cast<double>(mouse) * w->seconds).c_str()).c_str());
    }
    // A press at the very left is the beginning, not two milliseconds into it
    seconds = mouse < 0.01f ? 0.0 : static_cast<double>(mouse) * w->seconds;
    if (ImGui::IsItemActivated()) return WavePick::Pressed;
    if (ImGui::IsItemActive() && ImGui::GetIO().MouseDelta.x != 0.0f) return WavePick::Dragged;
    if (ImGui::IsItemDeactivated()) return WavePick::Released;
    return WavePick::None;
}

void App::waveMenu(const std::function<void()>& fromStart, bool loop, const std::function<void()>& more) {
    if (!ImGui::BeginPopupContextItem("##waveMenu")) return;
    if (ImGui::MenuItem(iconFont ? (std::string(kIconPlay) + "  " + tr("Play from the start")).c_str() : tr("Play from the start"))) fromStart();
    m_shell.commands.menuItem("Stop", false, kIconStop);
    if (loop) m_shell.commands.menuItem("Loop the preview", m_loop, kIconLoop);
    if (more) more();
    ImGui::EndPopup();
}

// One clip file alone, without the event's volume, pitch or bus. The playhead also moves while the event plays this clip
void App::clipWave(const std::string& clip, float height, const PartInfo* now) {
    const Wave* w = wave(clip);
    if (!w) return;
    const std::string path = resolveClip(clip);
    const bool alone = m_sound.kind == DeckKind::Clip && m_sound.name == path;
    double seconds = 0.0;
    switch (waveStrip(w, height, alone && m_sound.active ? m_sound.at : now ? now->seconds : -1.0, alone ? m_sound.start : 0.0, seconds)) {
    case WavePick::Pressed: playClip(path, seconds); break;
    case WavePick::Dragged:
        if (alone && m_sound.active) seekDeck(m_sound, seconds);
        else playClip(path, seconds);
        break;
    default: break;
    }
    waveMenu([&] { playClip(path, 0.0); });
}

// The button of a clip's row: hears it alone, stops it
bool App::clipButton(const std::string& clip) {
    const std::string path = resolveClip(clip);
    const bool playing = m_sound.active && m_sound.kind == DeckKind::Clip && m_sound.name == path;
    bool started = false;
    ImGui::BeginDisabled(!m_audio || path.empty());
    if (iconButton(playing ? kIconStop : kIconPlay, playing ? tr("Stop") : tr("Hear this clip alone"))) {
        if (playing) {
            stopAll();
        } else {
            playClip(path, 0.0);
            started = true;
        }
    }
    ImGui::EndDisabled();
    return started;
}

// ---------------------------------------------------------------- Transport

// Play or pause, stop, where it is. True when play or pause was pressed
bool App::transport(const Deck& deck, bool enabled, double length) {
    mkkit::Commands& c = m_shell.commands;
    const bool playing = deck.active && !deck.paused;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = mkkit::iconButton(playing ? kIconPause : kIconPlay, playing ? tr("Pause") : deck.paused ? tr("Resume") : tr("Play"),
                                           {.iconFont = iconFont, .shortcut = c.shortcutOf("Play or pause").c_str()});
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (mkkit::iconButton(kIconStop, tr("Stop"), {.iconFont = iconFont, .detail = tr("Everything that plays. Once more: back to the beginning")})) stopAll();
    ImGui::SameLine();
    if (deck.kind != DeckKind::Music) {
        if (mkkit::iconButton(kIconLoop, tr("Loop the preview"), {.iconFont = iconFont, .active = m_loop})) setLoop(!m_loop);
        ImGui::SameLine();
    }
    ImGui::AlignTextToFramePadding();
    if (deck.waiting) ImGui::TextDisabled("%s", tr("waiting"));
    else if (deck.active || deck.start > 0.0) ImGui::Text("%s / %s s", timeText(deck.at).c_str(), timeText(length).c_str());
    else if (length > 0.0) ImGui::TextDisabled("%s s", timeText(length).c_str());
    else ImGui::NewLine();
    return pressed;
}

void App::drawPreview() {
    bool* open = m_shell.dock.panel("Preview"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconPreview, "Preview").c_str(), open);
    if (!m_audio) {
        mkkit::emptyState(tr("No audio output device."));
        ImGui::End();
        return;
    }
    const EventDef* e = eventSelected() ? &m_file.events[static_cast<size_t>(m_selected)] : nullptr;
    if (!e && m_sound.kind == DeckKind::None) {
        mkkit::emptyState(tr("Select or add an event."));
        ImGui::End();
        return;
    }
    if (e && m_previewFor != m_selected) {
        m_previewFor = m_selected;
        m_params.clear();
    }
    // What is on the deck: the event and the clip it plays, or one clip alone
    const bool alone = m_sound.kind == DeckKind::Clip;
    const bool timeline = !alone && e && hasTimeline(*e);
    const auto heard = std::find_if(m_parts.begin(), m_parts.end(), [](const PartInfo& p) { return !p.waiting; });
    const bool playsPart = !alone && e && !e->nodes.empty() && heard != m_parts.end(); // which clip of a group is up to the mixer
    const ClipRef* clip = !alone && e ? clipAt(*e, m_sound.clip) : nullptr;
    std::string detail = alone ? tr("clip alone") : playsPart ? "" : clip ? clip->name.c_str() : tr("no clip");
    if (playsPart)
        for (const PartInfo& p : m_parts)
            if (!p.waiting && detail.find(p.clip) == std::string::npos) detail += (detail.empty() ? "" : ", ") + p.clip;
    if (timeline && !playsPart) detail = trf("%d clips on a timeline", clipCount(*e));
    if (timeline && m_sound.active && m_sound.part != Part::Body) detail = (m_sound.part == Part::Start ? tr("Start") : tr("End")) + (": " + detail);
    const Wave* w = alone ? waveOf(m_sound.name) : playsPart ? wave(heard->clip) : clip ? wave(clip->name) : nullptr;
    {
        const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), 40.0f * form::dpi());
        ImGui::Dummy(size);
        mkkit::rowText(*ImGui::GetWindowDrawList(), min, ImVec2(min.x + size.x, min.y + size.y),
                       {.name = alone ? utf8Of(pathOf(m_sound.name).filename()) : e ? e->name : std::string(), .detail = detail});
    }
    double seconds = 0.0;
    switch (timeline ? timelineStrip(*e, 48.0f, seconds) : waveStrip(w, 48.0f, m_sound.active && !m_sound.waiting ? m_sound.at : -1.0, m_sound.start, seconds)) {
    case WavePick::Pressed:
        if (m_sound.active && !m_sound.waiting && !m_sound.ending) seekDeck(m_sound, seconds);
        else if (alone) playClip(std::string(m_sound.name), seconds);
        else playEvent(seconds);
        break;
    case WavePick::Dragged:
        if (m_sound.active) seekDeck(m_sound, seconds);
        break;
    default: break;
    }
    waveMenu([&] { alone ? playClip(std::string(m_sound.name), 0.0) : playEvent(0.0); });
    if (transport(m_sound, alone || e, timeline ? (m_sound.active && m_sound.length > 0.0 ? m_sound.length : timelineLength(*e)) : w ? w->seconds : 0.0)) toggleSound();
    if (e) {
        ImGui::SameLine();
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
        if (mkkit::iconButton(kIconMore, tr("More"), {.iconFont = iconFont})) ImGui::OpenPopup("##more");
        if (ImGui::BeginPopup("##more")) {
            m_shell.commands.menuItem("Say as a line");
            ImGui::SetItemTooltip("%s", tr("Plays it the way say(\"name\") does: lines wait for each other"));
            m_shell.commands.menuItem("Play in game", false, kIconLaunch);
            m_shell.commands.menuItem("Export Event to WAV...");
            ImGui::EndPopup();
        }
    }
    // Why nothing is heard
    const auto& culls = m_mixer.culls();
    if (e && !culls.empty() && culls.back().event == e->name && m_time - culls.back().time < 2.0 && !m_sound.active) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(mkkit::warning(), "%s", trf("dropped: %s", tr(culls.back().reason)).c_str());
        ImGui::PopTextWrapPos();
    }

    // What the game would tell the event: only what changes this one
    if (e && !alone) {
        const bool event = m_sound.active && m_sound.kind == DeckKind::Event;
        drawPreviewParams(*e);
        if (e->spatial) {
            form::label(tr("Distance"));
            if (float distance = m_distance; form::slider("##distance", &distance, 0.0f, std::max(100.0f, e->maxDistance), "%.1f m", ImGuiSliderFlags_Logarithmic)) {
                placeAt(distance);
                if (event) m_mixer.setPosition(m_sound.handle, m_place);
            }
            form::label(tr("Occlusion"));
            if (form::slider("##occlusion", &m_occlusion, 0.0f, 1.0f, "%.2f") && event) m_mixer.setOcclusion(m_sound.handle, m_occlusion);
        }
    }

    // More than the one on the deck: loops left on, overlapping plays, lines
    std::vector<VoiceInfo> voices;
    m_mixer.voices(voices);
    if (voices.size() > 1) {
        form::section(tr("Voices"));
        for (const VoiceInfo& v : voices) {
            const std::string name = v.event[0] == '\x01' ? std::string(tr("clip alone")) : v.event.substr(0, v.event.find(kCopyMark)); // the mixer's own event for playFile
            form::fitText((name + (v.paused || v.waiting ? tr(" (pause)") : v.virtualVoice ? tr(" (virtual)") : v.loop ? tr(" (loop)") : "") +
                           mkkit::format("  %.2f  %.1f m", static_cast<double>(v.audibility), static_cast<double>(v.distance))).c_str(),
                          ImGui::GetContentRegionAvail().x);
        }
    }
    std::vector<LineInfo> lines;
    m_mixer.lines(lines);
    drawLines(lines);
    drawCallbacks();
    ImGui::End();
}

void drawLines(const std::vector<LineInfo>& lines) {
    if (lines.empty()) return;
    form::section(tr("Dialogue lines"));
    for (const LineInfo& l : lines) {
        if (l.playing) ImGui::TextUnformatted(l.event.c_str());
        else ImGui::TextDisabled("%s", trf("%s waits, %.1f s", l.event.c_str(), static_cast<double>(l.waited)).c_str());
    }
}

} // namespace mkaudio::tool
