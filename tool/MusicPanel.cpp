// The Music panel of App (App.h): the list of tracks and playlists, then one column for the selected one: transport, timeline (MusicTimeline.cpp),
// sections with their jumps, stems, transitions, what happens under stingers. Edits without drawing are in MusicEdit.h.
#include "App.h"
#include "AppShared.h"
#include "CurveEditor.h"
#include "Markers.h"
#include "MusicEdit.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/List.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr const char* kJumpPayload = "music jump";
constexpr const char* kTrackPayload = "playlist track";

float buttonWidth(const char* text) { return ImGui::CalcTextSize(text).x + ImGui::GetStyle().FramePadding.x * 2.0f; }

const char* quantizeText(Quantize q) { return q == Quantize::Immediate ? tr("once (right away)") : q == Quantize::Beat ? tr("next beat") : tr("next bar"); }

// `at` of a jump or transition. A marker is its own name
std::string pointText(const std::string& at) {
    if (at == "end") return tr("at the end");
    if (at == "bar") return tr("next bar");
    if (at == "beat") return tr("next beat");
    if (at == "immediate") return tr("once (right away)");
    return trf("marker %s", at.c_str());
}
// markers: of the track that is left. asBelow: also "as the last row"
bool pointCombo(const char* id, std::string& at, const std::vector<MarkerDef>* markers, bool asBelow) {
    bool changed = false;
    if (!ImGui::BeginCombo(id, at.empty() ? tr("(as below)") : pointText(at).c_str())) return false;
    const auto item = [&](const std::string& value, const char* text) {
        if (ImGui::Selectable(text, at == value) && at != value) at = value, changed = true;
    };
    if (asBelow) item({}, tr("(as below)"));
    for (const char* p : {"end", "bar", "beat", "immediate"}) item(p, pointText(p).c_str());
    if (markers)
        for (const int i : byTime(*markers)) {
            const std::string& name = (*markers)[static_cast<size_t>(i)].name;
            item(name, pointText(name).c_str());
        }
    ImGui::EndCombo();
    return changed;
}

// A table that scrolls sideways inside itself, as high as its rows
bool beginRows(const char* id, int columns, size_t rows) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float row = ImGui::GetFrameHeight() + style.CellPadding.y * 2.0f;
    return ImGui::BeginTable(id, columns, ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_RowBg | ImGuiTableFlags_NoSavedSettings,
                             ImVec2(0.0f, row * static_cast<float>(rows) + ImGui::GetTextLineHeight() + style.CellPadding.y * 2.0f + style.ScrollbarSize + 2.0f));
}
void columns(std::initializer_list<const char*> names) {
    for (const char* n : names) ImGui::TableSetupColumn(n, ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableHeadersRow();
}

} // namespace

// ---------------------------------------------------------------- The panel

void App::drawMusic() {
    const bool focused = std::exchange(m_musicFocused, false);
    bool* open = m_shell.dock.panel("Music"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    ImGui::Begin(panelTitle(kIconMusic, "Music").c_str(), open);
    // An open menu has the focus itself: its commands are still about the panel that had it before
    m_musicFocused = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) ? focused : ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (iconButton(kIconAdd, tr("New music track or playlist"))) ImGui::OpenPopup("##newMusic");
    if (ImGui::BeginPopup("##newMusic")) {
        const auto add = [&](const char* wish, std::vector<std::string> tracks) {
            MusicDef d;
            int n = 1;
            do d.name = wish + std::to_string(n++);
            while (holds(m_file.music, d.name));
            d.tracks = std::move(tracks);
            m_file.music.push_back(std::move(d));
            m_musicSelected = static_cast<int>(m_file.music.size()) - 1;
        };
        if (ImGui::MenuItem(tr("Track"))) add("track", {});
        const auto first = std::find_if(m_file.music.begin(), m_file.music.end(), [](const MusicDef& d) { return !isPlaylist(d); });
        if (ImGui::MenuItem(tr("Playlist"), nullptr, false, first != m_file.music.end())) add("playlist", {first->name});
        ImGui::SetItemTooltip("%s", first == m_file.music.end() ? tr("Add a track first") : tr("Plays tracks one after the other"));
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    const bool has = m_musicSelected >= 0 && m_musicSelected < static_cast<int>(m_file.music.size());
    ImGui::BeginDisabled(!has);
    if (iconButton(kIconRemove, tr("Delete music track"))) {
        m_file.music.erase(m_file.music.begin() + m_musicSelected);
        m_musicSelected = std::min(m_musicSelected, static_cast<int>(m_file.music.size()) - 1);
    }
    ImGui::EndDisabled();
    if (!has) {
        mkkit::emptyState(tr("Add a track. Game code: ctx.audio.playMusic(\"name\")."));
        ImGui::End();
        return;
    }
    // Track list on the left, the selected track on the right; a narrow panel has the list in the button row
    const float dpi = form::dpi();
    m_musicSelected = std::clamp(m_musicSelected, 0, std::max(static_cast<int>(m_file.music.size()) - 1, 0)); // one may have been deleted just now
    if (m_file.music.empty()) {
        ImGui::End();
        return;
    }
    if (ImGui::GetContentRegionAvail().x < 560.0f * dpi) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 220.0f * dpi));
        if (ImGui::BeginCombo("##pick", m_file.music[static_cast<size_t>(m_musicSelected)].name.c_str())) {
            for (int i = 0; i < static_cast<int>(m_file.music.size()); ++i)
                if (ImGui::Selectable(m_file.music[static_cast<size_t>(i)].name.c_str(), i == m_musicSelected)) m_musicSelected = i;
            ImGui::EndCombo();
        }
    } else {
        ImGui::BeginChild("##tracks", ImVec2(180.0f * dpi, 0), ImGuiChildFlags_ResizeX);
        for (int i = 0; i < static_cast<int>(m_file.music.size()); ++i) {
            const MusicDef& track = m_file.music[static_cast<size_t>(i)];
            ImGui::PushID(i);
            const mkkit::ListRowResult row = mkkit::listRow({.id = "track",
                                                             .name = track.name,
                                                             .detail = isPlaylist(track) ? trf("playlist, %d track(s)", static_cast<int>(track.tracks.size()))
                                                                                         : trf("%d stem(s), %.0f BPM", static_cast<int>(stemCount(track)), static_cast<double>(track.bpm)),
                                                             .state = {},
                                                             .picture = {},
                                                             .selected = i == m_musicSelected});
            if (row.clicked) m_musicSelected = i;
            if (ImGui::BeginPopupContextItem("##trackMenu")) {
                if (ImGui::MenuItem(tr("Where it is used..."))) showUses(UseKind::Music, track.name);
                ImGui::EndPopup();
            }
            if (row.opened) playMusic(std::string(track.name), 0.0);
            ImGui::PopID();
        }
        ImGui::EndChild();
        ImGui::SameLine();
    }
    ImGui::BeginChild("##track");
    const size_t index = static_cast<size_t>(m_musicSelected);
    MusicDef& d = m_file.music[index];
    ImGui::PushID(static_cast<int>(index));
    const bool onDeck = m_music.name == d.name;
    if (isPlaylist(d)) m_playlistShown = d.name; // it stays one until another is shown, also with its last track gone
    const bool playlist = isPlaylist(d) || m_playlistShown == d.name;
    if (!playlist) m_playlistShown.clear();
    drawMusicTransport(d, onDeck);
    if (playlist) {
        drawPlaylist(d);
    } else {
        drawMusicTimeline(d, onDeck);
        if (!d.sections.empty()) drawSections(index);
        drawStems(d, onDeck);
        drawMusicParams(d);
        drawEnters(d);
        if (form::foldSection(tr("Under stingers"), d.stingerDuck < 1.0f ? trf("volume %.2f", static_cast<double>(d.stingerDuck)).c_str() : tr("off"))) {
            form::label(tr("Volume"), tr("Of this track while a stinger plays. 1: nothing changes"));
            form::slider("##stingerDuck", &d.stingerDuck, 0.0f, 1.0f, "%.2f");
            ImGui::BeginDisabled(d.stingerDuck >= 1.0f);
            form::label(tr("Down in"));
            ImGui::DragFloat("##stingerAttack", &d.stingerAttack, 0.005f, 0.0f, 10.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
            form::label(tr("Back in"), tr("After the last stinger has ended"));
            ImGui::DragFloat("##stingerRelease", &d.stingerRelease, 0.01f, 0.0f, 10.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
            ImGui::EndDisabled();
        }
    }
    drawTrackFields(index, playlist);
    ImGui::PopID();
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------- Transport

// The same buttons as the event's, where it is in the music, the sections to go to, and what the game says for its parameters
void App::drawMusicTransport(MusicDef& d, bool onDeck) {
    if (!m_audio) return;
    const float around = ImGui::GetStyle().FramePadding.x * 2.0f;
    const ClipRef* const stem = firstStem(d);
    const Wave* const first = stem ? wave(stem->name) : nullptr;
    const Deck deck = onDeck ? m_music : Deck{.kind = DeckKind::Music, .name = d.name, .handle = {}};
    if (transport(deck, stem || isPlaylist(d), first ? first->seconds : 0.0)) toggleMusic(std::string(d.name));
    const MusicInfo info = m_mixer.music();
    const bool plays = onDeck && m_music.active && !m_music.paused && !m_music.waiting;
    if (plays) {
        const std::string bar = trf("bar %u  beat %.1f", info.bar + 1, static_cast<double>(info.beat + 1.0f)) + (isPlaylist(d) ? "  " + info.track : std::string());
        form::sameLineIfFits(ImGui::CalcTextSize(bar.c_str()).x);
        ImGui::TextDisabled("%s", bar.c_str());
    } else if (!onDeck && !info.track.empty()) {
        const std::string other = trf("%s plays; this one takes over at its next beat or bar", info.track.c_str());
        form::sameLineIfFits(ImGui::CalcTextSize(other.c_str()).x);
        form::fitText(other.c_str(), ImGui::GetContentRegionAvail().x, ImGuiCol_TextDisabled);
    }
    drawMusicInGame(d);

    if (!d.sections.empty()) { // always as many rows: one that comes with the music would move the waveform from under the mouse
        form::label(tr("Go to"), tr("At the next bar, or from the start of it while the music is stopped (musicGoTo)"), form::kWide);
        bool begun = false;
        for (const int i : sectionsByTime(d)) {
            const SectionDef& s = d.sections[static_cast<size_t>(i)];
            if (std::exchange(begun, true)) form::sameLineIfFits(buttonWidth(s.name.c_str()));
            ImGui::PushID(i);
            const bool now = plays && info.section == s.name;
            if (now) ImGui::PushStyleColor(ImGuiCol_Button, mkkit::accent()), ImGui::PushStyleColor(ImGuiCol_Text, mkkit::onAccent());
            if (ImGui::Button(s.name.c_str())) {
                if (plays) m_mixer.musicGoTo(s.name, Quantize::Bar);
                else playMusic(std::string(d.name), static_cast<double>(s.from));
                m_sectionShown = s.name;
            }
            if (now) ImGui::PopStyleColor(2);
            if (musicInGames() && ImGui::BeginPopupContextItem("##section")) {
                if (ImGui::MenuItem(tr("Go there in the game"))) musicInGame("section=" + urlEncode(s.name) + "&at=bar");
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        const std::string next = plays && !info.nextSection.empty() ? trf("%s in %.1f s", info.nextSection.c_str(), std::max(info.nextIn, 0.0)) : std::string("-");
        form::label(tr("Next"));
        form::fitText(next.c_str(), ImGui::GetContentRegionAvail().x, ImGuiCol_TextDisabled);
    }
    if (isPlaylist(d)) {
        ImGui::BeginDisabled(!plays);
        if (ImGui::Button(tr("Next track"))) m_mixer.musicNext(Quantize::Bar);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("At the next bar (musicNext)"));
    }

    for (const ParamDef& p : musicParams(d)) {
        const float lo = std::min(p.min, p.max), hi = std::max(p.min, p.max);
        const auto given = m_musicParams.find(p.name);
        float value = std::clamp(given != m_musicParams.end() ? given->second : p.hasInitial ? p.initial : p.min, lo, hi);
        form::label(p.name.c_str(), tr("What the game says (setParam). Only to listen here"));
        bool changed = false;
        if (p.states.empty()) {
            changed = form::slider(("##param " + p.name).c_str(), &value, lo, hi);
        } else {
            const auto state = std::find_if(p.states.begin(), p.states.end(), [&](const ParamState& s) { return s.value == value; });
            if (ImGui::BeginCombo(("##param " + p.name).c_str(), state != p.states.end() ? state->name.c_str() : mkkit::format("%.6g", static_cast<double>(value)).c_str())) {
                for (const ParamState& s : p.states)
                    if (ImGui::Selectable(s.name.c_str(), s.value == value)) value = s.value, changed = true;
                ImGui::EndCombo();
            }
        }
        if (!changed) continue;
        m_musicParams[p.name] = value;
        m_mixer.setGlobalParam(p.name, value);
    }
    if (eventSelected()) { // always there, for the same reason
        const std::string event = m_file.events[static_cast<size_t>(m_selected)].name;
        ImGui::BeginDisabled(!onDeck || !m_music.active || m_music.paused);
        form::label(tr("Stinger"), trf("Plays %s, the event selected in the list, in time with the music", event.c_str()).c_str());
        if (ImGui::Button(tr("next beat"))) m_mixer.stinger(event, Quantize::Beat);
        form::sameLineIfFits(ImGui::CalcTextSize(tr("next bar")).x + around);
        if (ImGui::Button(tr("next bar"))) m_mixer.stinger(event, Quantize::Bar);
        ImGui::EndDisabled();
    }
}

// ---------------------------------------------------------------- In the running game

// Whether a game is there that takes orders about music. One with an older engine said so when it was asked
bool App::musicInGames() const {
    for (size_t i = 0; i < m_live.size(); ++i)
        if (m_liveOn[i] && std::find(m_noMusicOrders.begin(), m_noMusicOrders.end(), m_live[i].pid) == m_noMusicOrders.end()) return true;
    return false;
}

void App::musicInGame(const std::string& body) {
    int sent = 0;
    std::string refused;
    for (size_t i = 0; i < m_live.size(); ++i) {
        if (!m_liveOn[i] || std::find(m_noMusicOrders.begin(), m_noMusicOrders.end(), m_live[i].pid) != m_noMusicOrders.end()) continue;
        const HttpResult r = request(m_live[i], "POST", "audio/music", body);
        Json answer;
        Json::parse(r.body, answer);
        if (r.status == 200) ++sent;
        else if (r.status == 404 && answer["ok"].type == Json::Type::Null) m_noMusicOrders.push_back(m_live[i].pid); // an older engine doesn't know the path
        else if (r.status) refused = answer["error"].str(r.body);
    }
    if (sent) return;
    if (!refused.empty()) notify(trf("The game says: %s", refused.substr(0, 200).c_str()), true);
    else notify(musicInGames() ? tr("No running game answered (is it a development build of this project?)") : tr("This game needs a newer engine to play music from here"), true);
}

void App::drawMusicInGame(const MusicDef& d) {
    if (!musicInGames()) return;
    const float square = ImGui::GetFrameHeight();
    const bool saves = dirty() && playNeedsNow() == PlayNeeds::Save;
    form::sameLineIfFits(square * 2.0f + ImGui::GetStyle().ItemSpacing.x);
    if (iconButton(kIconLaunch, tr("Play the music in the game"), false, saves ? tr("(saves first)") : nullptr) && (!saves || save())) musicInGame("track=" + urlEncode(d.name));
    ImGui::SameLine();
    if (iconButton(kIconStop, tr("Stop the music in the game"))) musicInGame("stop=1");
}

// ---------------------------------------------------------------- Sections and jumps

void App::drawSections(size_t index) {
    MusicDef& d = m_file.music[index];
    int at = indexOf(d.sections, m_sectionShown);
    if (at < 0) at = sectionsByTime(d).front(), m_sectionShown = d.sections[static_cast<size_t>(at)].name;
    const float dpi = form::dpi(), square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    form::section(tr("Sections and jumps"));
    ImGui::PushID("sections");

    // ---- The one that is shown: its name and times
    std::string name = d.sections[static_cast<size_t>(at)].name;
    const std::string was = name;
    const float width = form::label(tr("Section"), tr("The one with the outline above. A click there shows another"));
    ImGui::SetNextItemWidth(std::max(width - square - gap, 40.0f * dpi));
    if (partName(name, [&](const std::string& n) { return freeSection(d, n) == n; }, true)) {
        renameSection(m_file.music, index, was, name);
        m_sectionShown = name;
    }
    ImGui::SameLine();
    const bool gone = iconButton(kIconRemove, tr("Delete section"), false, tr("With its jumps, and those that go to it"));
    {
        SectionDef& s = d.sections[static_cast<size_t>(at)];
        const float both = form::label(tr("From, to"), tr("Seconds of the file. The second one at 0: up to the next section, or the end of the file"));
        ImGui::SetNextItemWidth((both - gap) * 0.5f);
        if (ImGui::DragFloat("##from", &s.from, 0.005f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp)) dragged(s.from, 1.0f);
        ImGui::SameLine();
        ImGui::SetNextItemWidth((both - gap) * 0.5f);
        if (ImGui::DragFloat("##to", &s.to, 0.005f, 0.0f, 3600.0f, s.to > 0.0f ? "%.3f s" : tr("the next one"), ImGuiSliderFlags_AlwaysClamp)) dragged(s.to, 1.0f);
        if (m_music.active && ImGui::IsAnyItemActive()) m_holdApply = true;
    }

    // ---- Where the music goes from it, in the order of the file
    std::vector<size_t> rows;
    for (size_t i = 0; i < d.jumps.size(); ++i)
        if (d.jumps[i].from == m_sectionShown || d.jumps[i].from == "*") rows.push_back(i);
    ImGui::PushTextWrapPos(0.0f);
    if (rows.empty()) ImGui::TextDisabled("%s", tr("No jumps: it goes on with the next section by time, or ends as Loop says."));
    else ImGui::TextDisabled("%s", tr("The earliest point comes first; at the same point the first line that fits wins. Drag a row to change the order."));
    ImGui::PopTextWrapPos();
    int removed = -1, from = -1, to = -1;
    if (!rows.empty() && beginRows("##jumps", 10, rows.size())) {
        columns({"##grip", tr("From"), tr("To"), tr("When"), tr("If"), tr("Chance"), tr("Keep place"), tr("Fade"), tr("Fill"), "##remove"});
        for (const size_t i : rows) {
            JumpDef& j = d.jumps[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::Selectable("=", false, ImGuiSelectableFlags_None, ImVec2(ImGui::CalcTextSize("==").x, square));
            ImGui::SetItemTooltip("%s", tr("Drag: before or after another one"));
            if (ImGui::BeginDragDropSource()) {
                const int dragging = static_cast<int>(i);
                ImGui::SetDragDropPayload(kJumpPayload, &dragging, sizeof(dragging));
                ImGui::TextUnformatted((j.from + " \xE2\x86\x92 " + j.to).c_str()); // U+2192 rightwards arrow
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kJumpPayload)) from = *static_cast<const int*>(p->Data), to = static_cast<int>(i);
                ImGui::EndDragDropTarget();
            }

            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(110.0f * dpi);
            if (ImGui::BeginCombo("##fromSection", j.from == "*" ? tr("any section") : j.from.c_str())) {
                if (ImGui::Selectable(m_sectionShown.c_str(), j.from != "*")) j.from = m_sectionShown;
                if (ImGui::Selectable(tr("any section"), j.from == "*")) j.from = "*";
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(110.0f * dpi);
            const bool stops = j.to == "stop", known = stops || holds(d.sections, j.to);
            if (ImGui::BeginCombo("##to", stops ? tr("the end (stop)") : known ? j.to.c_str() : trf("%s (missing)", j.to.c_str()).c_str())) {
                for (const int k : sectionsByTime(d)) {
                    const std::string& s = d.sections[static_cast<size_t>(k)].name;
                    if (ImGui::Selectable(s.c_str(), j.to == s)) j.to = s;
                }
                if (ImGui::Selectable(tr("the end (stop)"), stops)) j.to = "stop";
                ImGui::EndCombo();
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(130.0f * dpi);
            pointCombo("##at", j.at, &d.markers, false);
            ImGui::TableNextColumn();
            drawConditions(d, j);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(64.0f * dpi);
            float percent = j.chance * 100.0f;
            if (ImGui::DragFloat("##chance", &percent, 0.5f, 0.0f, 100.0f, "%.0f %%", ImGuiSliderFlags_AlwaysClamp)) j.chance = percent / 100.0f;
            if (j.at == "beat" || j.at == "bar") ImGui::SetItemTooltip("%s", tr("Decided again at every beat or bar, so it soon happens"));
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(stops);
            checkbox("##keep", &j.keep);
            ImGui::SetItemTooltip("%s", tr("Lands on the same bar and beat of the other section, not on its start"));
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(72.0f * dpi);
            ImGui::DragFloat("##fade", &j.fade, 0.002f, 0.0f, 10.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TableNextColumn();
            drawFill(j.fill);
            ImGui::TableNextColumn();
            if (iconButton(kIconRemove, tr("Remove"))) removed = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (from >= 0 && to >= 0) moveItem(d.jumps, static_cast<size_t>(from), static_cast<size_t>(to));
    else if (removed >= 0) d.jumps.erase(d.jumps.begin() + removed);
    if (ImGui::Button(tr("Add jump"))) {
        JumpDef j;
        j.from = j.to = m_sectionShown;
        d.jumps.push_back(std::move(j));
    }
    if (gone) removeSection(m_file.music, index, std::string(m_sectionShown));
    ImGui::PopID();
}

// `if` of a jump as chips: all of them have to be true. A click on one opens its values
void App::drawConditions(const MusicDef& d, JumpDef& j) {
    int removed = -1;
    const float dpi = form::dpi();
    for (size_t i = 0; i < j.conditions.size(); ++i) {
        ConditionDef& c = j.conditions[i];
        ImGui::PushID(static_cast<int>(i));
        const auto param = std::find_if(d.params.begin(), d.params.end(), [&](const ParamDef& p) { return p.name == c.param; });
        if (param == d.params.end()) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        const bool open = ImGui::Button((conditionText(c) + "###chip").c_str());
        if (param == d.params.end()) {
            ImGui::PopStyleColor();
            ImGui::SetItemTooltip("%s", tr("The track has no such parameter. Add it, pick another one, or remove the condition"));
        }
        if (open) ImGui::OpenPopup("##condition");
        ImGui::SameLine();
        if (ImGui::BeginPopup("##condition")) {
            ImGui::SetNextItemWidth(120.0f * dpi);
            if (ImGui::BeginCombo("##param", c.param.c_str())) {
                for (const ParamDef& p : d.params)
                    if (ImGui::Selectable(p.name.c_str(), p.name == c.param) && p.name != c.param) c = newCondition(p);
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(56.0f * dpi);
            if (ImGui::BeginCombo("##op", compareText(c.op))) {
                for (const Compare op : {Compare::Equal, Compare::NotEqual, Compare::Less, Compare::LessEqual, Compare::Greater, Compare::GreaterEqual})
                    if (ImGui::Selectable(compareText(op), op == c.op)) c.op = op;
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(110.0f * dpi);
            if (const auto now = std::find_if(d.params.begin(), d.params.end(), [&](const ParamDef& p) { return p.name == c.param; }); now != d.params.end() && !now->states.empty()) {
                if (ImGui::BeginCombo("##value", c.value.c_str())) {
                    for (const ParamState& s : now->states)
                        if (ImGui::Selectable(s.name.c_str(), s.name == c.value)) c.value = s.name;
                    ImGui::EndCombo();
                }
            } else {
                float value = std::strtof(c.value.c_str(), nullptr);
                const float range = now != d.params.end() ? std::max(now->max - now->min, 0.001f) : 1.0f;
                if (ImGui::DragFloat("##value", &value, range / 200.0f, 0.0f, 0.0f, "%.6g")) {
                    dragged(value, range);
                    c.value = mkkit::format("%.6g", static_cast<double>(value));
                }
            }
            ImGui::SameLine();
            if (iconButton(kIconRemove, tr("Remove"))) removed = static_cast<int>(i), ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (removed >= 0) j.conditions.erase(j.conditions.begin() + removed);
    ImGui::BeginDisabled(d.params.empty());
    if (iconButton(kIconAdd, tr("Add a condition"), false, d.params.empty() ? tr("Add a parameter to the track first") : tr("All of them have to be true. For \"or\", add a second jump"))) j.conditions.push_back(newCondition(d.params.front()));
    ImGui::EndDisabled();
}

// A sound event that plays over the change, and how many beats it takes
void App::drawFill(FillDef& f) {
    const float dpi = form::dpi();
    ImGui::SetNextItemWidth(120.0f * dpi);
    if (ImGui::BeginCombo("##fill", f.event.empty() ? tr("(none)") : f.event.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char filter[64] = {};
        if (ImGui::IsWindowAppearing()) {
            filter[0] = 0;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(180.0f * dpi);
        ImGui::InputTextWithHint("##filter", tr("Filter"), filter, sizeof(filter));
        if (ImGui::Selectable(tr("(none)"), f.event.empty())) f = {};
        for (const EventDef& e : m_file.events)
            if ((!filter[0] || e.name.find(filter) != std::string::npos) && ImGui::Selectable(e.name.c_str(), e.name == f.event)) {
                f.event = e.name;
                if (f.beats <= 0.0f) f.beats = 1.0f;
            }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("%s", tr("The music stops there, this event plays, and the new part starts after its beats"));
    if (f.event.empty()) return;
    ImGui::SameLine();
    ImGui::SetNextItemWidth(84.0f * dpi);
    ImGui::DragFloat("##beats", &f.beats, 0.05f, 0.0f, 64.0f, tr("%.6g beats"), ImGuiSliderFlags_AlwaysClamp);
}

// ---------------------------------------------------------------- Stems

void App::drawStems(MusicDef& d, bool onDeck) {
    form::section(tr("Stems (same length, played together)"));
    ImGui::PushID("stems");
    const auto strip = [&](const std::string& stem) { // the first one is the timeline above
        const Wave* w = wave(stem);
        if (!w) return;
        double seconds = 0.0;
        const WavePick pick = waveStrip(w, 28.0f, onDeck && m_music.active && !m_music.waiting ? m_music.at : -1.0, onDeck ? m_music.start : 0.0, seconds);
        // Every move would open the files again: it goes there once, on release
        if (pick == WavePick::Released) {
            if (onDeck && m_music.active) seekDeck(m_music, seconds);
            else playMusic(std::string(d.name), seconds);
        }
        waveMenu([&] { playMusic(std::string(d.name), 0.0); }, false);
    };
    const auto listen = [&](const std::string& stem) {
        if (clipButton(stem) && m_music.active && !m_music.paused) toggleMusic(std::string(m_music.name)); // alone means without the music
        ImGui::SameLine();
    };
    int removeAt = -1;
    for (size_t i = 0; i < d.stems.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const std::string& stem = d.stems[i].name;
        const bool missing = resolveClip(stem).empty();
        listen(stem);
        const std::string text = missing ? trf("%s (missing)", stem.c_str()) : stem + (i == 0 && !d.stemParam.empty() ? tr("  (always on)") : "");
        if (missing) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        form::fitText(text.c_str(), ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        if (missing) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
        if (i > 0) strip(stem);
        ImGui::PopID();
    }
    if (removeAt >= 0) d.stems.erase(d.stems.begin() + removeAt);

    std::string removed;
    for (size_t i = 0; i < d.stemItems.size(); ++i) {
        StemDef& s = d.stemItems[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushID("own");
        listen(s.clip.name);
        bool remove = false, back = false;
        std::string detail = resolveClip(s.clip.name).empty() ? trf("%s (missing)", s.clip.name.c_str()) : s.clip.name;
        if (!s.in.empty()) detail = s.in + ", " + detail;
        const bool shown = partHeader(s.name, detail, false, false, remove, back);
        if (remove) removed = s.name;
        if (!d.stems.empty() || i > 0) strip(s.clip.name);
        if (shown) drawStem(d, s);
        ImGui::PopID();
        ImGui::PopID();
    }
    if (!removed.empty()) renameStem(d, removed, {});

    const bool full = stemCount(d) >= kStemsMost;
    ImGui::BeginDisabled(full);
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, form::kValueWidth * form::dpi()));
    const std::string file = clipCombo("##addstem", tr("+ Add stem from assets/"));
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", trf("%d of %d stems. Those in groups count too, picked or not", static_cast<int>(stemCount(d)), static_cast<int>(kStemsMost)).c_str());
    if (!file.empty()) {
        if (d.stemItems.empty()) {
            d.stems.push_back({file, {}});
        } else {
            StemDef s;
            s.name = freePart(d, file);
            s.clip.name = file;
            d.stemItems.push_back(std::move(s));
        }
    }
    if (!d.stems.empty()) {
        if (ImGui::Button(tr("Give the stems their own settings")) && !ownStems(d)) notify(trf("Rename the parameter first: %s has a space or a dot, or another part has that name", d.stemParam.c_str()), true);
        ImGui::SetItemTooltip("%s", tr("Each gets a name, a volume, a curve for a parameter, and can go into a group. It sounds the same until you change them."));
    } else if (!d.stemItems.empty()) {
        drawStemGroups(d);
    }
    ImGui::PopID();
}

void App::drawStem(MusicDef& d, StemDef& s) {
    form::label(tr("Name"));
    std::string name = s.name;
    if (partName(name, [&](const std::string& n) { return freePart(d, n) == n; }, true)) renameStem(d, std::string(s.name), name);
    form::label(tr("File"));
    if (const std::string file = clipCombo("##file", s.clip.name.c_str()); !file.empty()) s.clip = {file, {}};
    form::label(tr("Volume"));
    form::slider("##volume", &s.volume, 0.0f, 2.0f, "%.2f");
    if (!d.groups.empty()) {
        form::label(tr("Group"));
        stemGroupCombo(d, s.in, {});
    }
    if (!s.in.empty()) {
        form::label(tr("Weight"), tr("How often its group picks it, beside the others"));
        form::slider("##weight", &s.weight, 0.0f, 10.0f, "%.2f");
        form::label(tr("Chance"), tr("Whether it plays once it is picked"));
        form::slider("##chance", &s.chance, 0.0f, 1.0f, "%.2f");
    }
    form::label(tr("Fade"), tr("How long it takes to follow its curves"));
    float fade = s.fade < 0.0f ? d.stemFade : s.fade;
    if (ImGui::DragFloat("##fade", &fade, 0.01f, 0.0f, 10.0f, s.fade < 0.0f ? tr("%.2f s, as the track") : "%.2f s", ImGuiSliderFlags_AlwaysClamp)) s.fade = fade;

    // ---- Its volume by parameters
    const std::string target = s.name + ".volume";
    int removed = -1;
    for (size_t i = 0; i < d.curves.size(); ++i) {
        CurveDef& c = d.curves[i];
        if (c.target != target) continue;
        ImGui::PushID(static_cast<int>(i));
        const auto find = [&] { return std::find_if(d.params.begin(), d.params.end(), [&](const ParamDef& p) { return p.name == c.from; }); };
        auto param = find();
        const float width = form::label(tr("Follows")), square = ImGui::GetFrameHeight();
        ImGui::SetNextItemWidth(std::max(width - square - ImGui::GetStyle().ItemSpacing.x, 40.0f));
        if (ImGui::BeginCombo("##param", param != d.params.end() ? c.from.c_str() : trf("%s (missing)", c.from.c_str()).c_str())) {
            for (const ParamDef& p : d.params) {
                const bool taken = p.name != c.from && std::any_of(d.curves.begin(), d.curves.end(), [&](const CurveDef& o) { return o.from == p.name && o.target == target; });
                if (!ImGui::Selectable(p.name.c_str(), p.name == c.from, taken ? ImGuiSelectableFlags_Disabled : 0) || p.name == c.from) continue;
                if (param != d.params.end() && param->max > param->min) // the same picture over the other range
                    for (CurvePoint& point : c.points) point.x = p.min + (point.x - param->min) / (param->max - param->min) * (p.max - p.min);
                c.from = p.name;
            }
            ImGui::EndCombo();
            param = find();
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removed = static_cast<int>(i);
        CurveView view;
        view.yMax = 2.0f;
        if (param != d.params.end()) {
            view.xMin = param->min, view.xMax = param->max;
            const auto given = m_musicParams.find(param->name);
            view.at = given != m_musicParams.end() ? given->second : param->hasInitial ? param->initial : param->min;
        }
        view.xName = c.from;
        view.yName = tr("Volume");
        curveEditor("curve", c.points, view);
        ImGui::PopID();
    }
    if (removed >= 0) d.curves.erase(d.curves.begin() + removed);
    const auto unused = std::find_if(d.params.begin(), d.params.end(), [&](const ParamDef& p) {
        return std::none_of(d.curves.begin(), d.curves.end(), [&](const CurveDef& c) { return c.from == p.name && c.target == target; });
    });
    if (unused == d.params.end() && !d.params.empty()) return;
    if (ImGui::Button(tr("Follow a parameter"))) {
        if (d.params.empty()) {
            ParamDef p;
            p.name = freePart(d, "tension");
            d.params.push_back(std::move(p));
        }
        const ParamDef& p = unused == d.params.end() ? d.params.front() : *unused; // the list was empty when there was no unused one
        CurveDef c{p.name, target, {{p.min, 0.0f, CurveShape::Linear}}};
        if (p.max > p.min) c.points.push_back({p.max, 1.0f, CurveShape::Linear});
        d.curves.push_back(std::move(c));
    }
}

// The group something is in. self: a group, which can't go into itself
void App::stemGroupCombo(const MusicDef& d, std::string& in, const std::string& self) {
    if (!ImGui::BeginCombo("##in", in.empty() ? tr("(none)") : in.c_str())) return;
    if (ImGui::Selectable(tr("(none)"), in.empty())) in.clear();
    for (const StemGroupDef& g : d.groups)
        if ((self.empty() || !insideGroup(d, g.name, self)) && ImGui::Selectable(g.name.c_str(), g.name == in)) in = g.name;
    ImGui::EndCombo();
}

// Which stems play together: a group picks some of its own
void App::drawStemGroups(MusicDef& d) {
    std::string removed;
    for (size_t i = 0; i < d.groups.size(); ++i) {
        StemGroupDef& g = d.groups[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushID("group");
        const auto children = std::count_if(d.stemItems.begin(), d.stemItems.end(), [&](const StemDef& s) { return s.in == g.name; }) +
                              std::count_if(d.groups.begin(), d.groups.end(), [&](const StemGroupDef& o) { return o.in == g.name; });
        bool remove = false, back = false;
        const bool shown = partHeader(g.name, trf("%s, %d of %d", containerText(g.order), static_cast<int>(g.count), static_cast<int>(children)), false, d.groups.size() <= 3, remove, back);
        if (remove) removed = g.name;
        if (shown) {
            form::label(tr("Name"));
            std::string name = g.name;
            if (partName(name, [&](const std::string& n) { return freePart(d, n) == n; }, true)) renameStemGroup(d, std::string(g.name), name);
            form::label(tr("Order"));
            orderCombo("##order", g.order);
            form::label(tr("How many"), tr("This many of it play together"));
            int count = static_cast<int>(g.count);
            if (form::slider("##count", &count, 1, static_cast<int>(kStemsMost))) g.count = static_cast<uint32_t>(count);
            form::label(tr("Picks"));
            const char* when[] = {tr("at every section"), tr("once, when the music starts")};
            int every = g.everyPlay ? 1 : 0;
            if (ImGui::Combo("##every", &every, when, 2)) g.everyPlay = every == 1;
            if (g.order == Container::Random) {
                form::label(tr("Don't repeat"), tr("This many last picks aren't picked again"));
                int avoid = static_cast<int>(g.avoid);
                if (form::slider("##avoid", &avoid, 0, static_cast<int>(kStemsMost))) g.avoid = static_cast<uint32_t>(avoid);
            }
            if (d.groups.size() > 1) {
                form::label(tr("Group"));
                stemGroupCombo(d, g.in, g.name);
            }
            if (!g.in.empty()) {
                form::label(tr("Weight"), tr("How often its group picks it, beside the others"));
                form::slider("##weight", &g.weight, 0.0f, 10.0f, "%.2f");
                form::label(tr("Chance"), tr("Whether it plays once it is picked"));
                form::slider("##chance", &g.chance, 0.0f, 1.0f, "%.2f");
            }
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    if (!removed.empty()) renameStemGroup(d, removed, {});
    if (ImGui::Button(tr("Add group"))) {
        StemGroupDef g;
        g.name = freePart(d, "group");
        d.groups.push_back(std::move(g));
    }
    ImGui::SetItemTooltip("%s", tr("Picks which of its stems play, so the same music sounds a little different each time"));
}

void App::orderCombo(const char* id, Container& order) {
    if (!ImGui::BeginCombo(id, containerText(order))) return;
    for (const Container c : {Container::Sequence, Container::Shuffle, Container::Random})
        if (ImGui::Selectable(containerText(c), c == order)) order = c;
    ImGui::EndCombo();
}

// ---------------------------------------------------------------- Parameters

// What conditions and curves read. The value is the game's global parameter of the same name
void App::drawMusicParams(MusicDef& d) {
    std::string summary;
    for (const ParamDef& p : d.params) summary += (summary.empty() ? "" : ", ") + p.name;
    if (d.sections.empty() && d.stemItems.empty() && d.params.empty()) return; // nothing could read one
    if (!form::foldSection(tr("Parameters"), summary.empty() ? tr("none") : summary.c_str(), !d.params.empty())) return;
    ImGui::PushID("musicParams");
    std::string removed;
    for (size_t i = 0; i < d.params.size(); ++i) {
        ParamDef& p = d.params[i];
        ImGui::PushID(static_cast<int>(i));
        bool remove = false, back = false;
        const bool shown = partHeader(p.name, trf("%g to %g", static_cast<double>(p.min), static_cast<double>(p.max)), false, d.params.size() <= 3, remove, back);
        if (remove) removed = p.name;
        if (shown) {
            form::label(tr("Name"), trf("game code: setParam(\"%s\", value)", p.name.c_str()).c_str());
            const std::string was = p.name;
            if (partName(p.name, [&](const std::string& n) { return freePart(d, n) == n; }, true)) {
                renameMusicParam(d, was, p.name);
                if (const auto at = m_musicParams.find(was); at != m_musicParams.end()) m_musicParams[p.name] = at->second;
            }
            const float range = std::max(p.max - p.min, 0.001f), speed = range / 200.0f;
            form::label(tr("Range"));
            if (ImGui::DragFloatRange2("##range", &p.min, &p.max, speed, 0.0f, 0.0f, "%.6g", "%.6g")) dragged(p.min, range), dragged(p.max, range);
            form::label(tr("Default"), tr("When the game says nothing"));
            float initial = p.hasInitial ? p.initial : p.min;
            if (ImGui::DragFloat("##default", &initial, speed, p.min, p.max, "%.6g", ImGuiSliderFlags_AlwaysClamp)) {
                dragged(initial, range);
                p.hasInitial = initial != p.min;
                p.initial = p.hasInitial ? initial : 0.0f;
            }
            const std::vector<ParamState> before = p.states;
            EventDef none; // it renames states in the parts of an event; here conditions have them
            drawStates(none, p, nullptr);
            if (before.size() == p.states.size())
                for (size_t k = 0; k < before.size(); ++k)
                    if (before[k].name != p.states[k].name) renameMusicState(d, p.name, before[k].name, p.states[k].name);
        }
        ImGui::PopID();
    }
    if (!removed.empty()) {
        renameMusicParam(d, removed, {});
        std::erase_if(d.params, [&](const ParamDef& p) { return p.name == removed; });
    }
    if (ImGui::Button(tr("Add parameter"))) {
        ParamDef p;
        p.name = freePart(d, "param");
        d.params.push_back(std::move(p));
    }
    ImGui::PopID();
}

// ---------------------------------------------------------------- Transitions to the track

void App::drawEnters(MusicDef& d) {
    const std::string summary = d.enters.empty() ? quantizeText(d.transition) : trf("%d rule(s)", static_cast<int>(d.enters.size()));
    if (!form::foldSection(tr("Transitions to this track"), summary.c_str(), true)) return;
    const float dpi = form::dpi();
    ImGui::PushID("enters");
    int removed = -1;
    const EnterDef* tried = nullptr;
    if (beginRows("##enters", 8, d.enters.size() + 1)) {
        columns({tr("From"), tr("At"), tr("Lands on"), tr("Out"), tr("In"), tr("Fill"), "##try", "##remove"});
        const auto fromText = [&](const std::string& from) -> std::string {
            if (from == "*") return tr("any track");
            if (from == "none") return tr("silence");
            const auto [track, section] = enterFrom(m_file.music, from);
            const int at = indexOf(m_file.music, track);
            const bool known = at >= 0 && (section.empty() || holds(m_file.music[static_cast<size_t>(at)].sections, section));
            const std::string text = section.empty() ? track : track + ": " + section;
            return known ? text : trf("%s (missing)", text.c_str());
        };
        for (size_t i = 0; i < d.enters.size(); ++i) {
            EnterDef& e = d.enters[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(150.0f * dpi);
            if (ImGui::BeginCombo("##from", fromText(e.from).c_str(), ImGuiComboFlags_HeightLarge)) {
                const auto item = [&](const std::string& from) {
                    const bool taken = from != e.from && std::any_of(d.enters.begin(), d.enters.end(), [&](const EnterDef& o) { return o.from == from; }); // the first one would win
                    if (ImGui::Selectable((fromText(from) + "##" + from).c_str(), from == e.from, taken ? ImGuiSelectableFlags_Disabled : 0)) e.from = from;
                };
                item("*");
                item("none");
                for (const MusicDef& o : m_file.music) {
                    if (o.name == d.name || isPlaylist(o)) continue; // what sounds is a track of the playlist
                    item(o.name);
                    for (const SectionDef& s : o.sections) item(o.name + "." + s.name);
                }
                ImGui::EndCombo();
            }
            const bool silence = e.from == "none";
            const int source = indexOf(m_file.music, enterFrom(m_file.music, e.from).first);
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(silence);
            ImGui::SetNextItemWidth(130.0f * dpi);
            pointCombo("##at", e.at, source >= 0 ? &m_file.music[static_cast<size_t>(source)].markers : nullptr, true);
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            drawLanding(d, e, silence);
            const auto seconds = [&](const char* id, float& v, bool off) {
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(off);
                ImGui::SetNextItemWidth(76.0f * dpi);
                float shown = v < 0.0f ? d.crossfade : v;
                if (ImGui::DragFloat(id, &shown, 0.005f, 0.0f, 10.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp)) v = shown;
                if (v < 0.0f) ImGui::SetItemTooltip("%s", tr("As in the last row"));
                ImGui::EndDisabled();
            };
            seconds("##out", e.out, silence);
            seconds("##in", e.in, false);
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(silence);
            drawFill(e.fill);
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!m_audio);
            if (ImGui::Button(tr("Try"))) tried = &e;
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("%s", tr("Plays the other one for a moment, then goes over to this"));
            ImGui::TableNextColumn();
            if (iconButton(kIconRemove, tr("Remove"))) removed = static_cast<int>(i);
            ImGui::PopID();
        }
        // ---- What no row says: `transition` and `crossfade`
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(d.enters.empty() ? tr("any track") : tr("any other"));
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(130.0f * dpi);
        if (ImGui::BeginCombo("##transition", quantizeText(d.transition))) {
            for (const Quantize q : {Quantize::Immediate, Quantize::Beat, Quantize::Bar})
                if (ImGui::Selectable(quantizeText(q), q == d.transition)) d.transition = q;
            ImGui::EndCombo();
        }
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", tr("the start"));
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(76.0f * dpi);
        ImGui::DragFloat("##crossfade", &d.crossfade, 0.005f, 0.0f, 4.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", tr("Crossfade: out and in"));
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%.2f s", static_cast<double>(d.crossfade));
        ImGui::EndTable();
    }
    if (tried) tryEnter(d, *tried); // before a row goes: it points at one
    if (removed >= 0) d.enters.erase(d.enters.begin() + removed);
    const auto taken = [&](const std::string& from) { return std::any_of(d.enters.begin(), d.enters.end(), [&](const EnterDef& e) { return e.from == from; }); };
    std::string next;
    for (const MusicDef& o : m_file.music)
        if (next.empty() && o.name != d.name && !isPlaylist(o) && !taken(o.name)) next = o.name;
    if (next.empty()) next = !taken("*") ? "*" : !taken("none") ? "none" : "";
    ImGui::BeginDisabled(next.empty());
    if (ImGui::Button(tr("Add transition"))) {
        EnterDef e;
        e.from = next;
        d.enters.push_back(std::move(e));
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", tr("For one track, or one section of it. The most exact row counts, whatever the order"));
    ImGui::PopID();
}

void App::drawLanding(const MusicDef& d, EnterDef& e, bool silence) {
    const auto text = [&]() -> std::string {
        switch (e.land) {
        case LandKind::Start: return tr("the start");
        case LandKind::Same: return tr("the same place");
        case LandKind::Section: return holds(d.sections, e.landName) ? e.landName : trf("%s (missing)", e.landName.c_str());
        case LandKind::Marker: return trf("marker %s", e.landName.c_str());
        }
        return {};
    };
    ImGui::SetNextItemWidth(130.0f * form::dpi());
    if (!ImGui::BeginCombo("##land", text().c_str())) return;
    const auto item = [&](LandKind kind, const std::string& name, const std::string& words) {
        if (ImGui::Selectable((words + "##" + std::to_string(static_cast<int>(kind)) + name).c_str(), e.land == kind && e.landName == name)) e.land = kind, e.landName = name;
    };
    item(LandKind::Start, {}, tr("the start"));
    if (!silence) {
        item(LandKind::Same, {}, tr("the same place"));
        ImGui::SetItemTooltip("%s", tr("The same bar and beat as in the other track: for two versions of one song"));
    }
    for (const int i : sectionsByTime(d)) item(LandKind::Section, d.sections[static_cast<size_t>(i)].name, d.sections[static_cast<size_t>(i)].name);
    for (const int i : byTime(d.markers)) item(LandKind::Marker, d.markers[static_cast<size_t>(i)].name, trf("marker %s", d.markers[static_cast<size_t>(i)].name.c_str()));
    ImGui::EndCombo();
}

// Plays the other track a little before the change, then asks for this one as the game would (updateDecks)
void App::tryEnter(const MusicDef& d, const EnterDef& e) {
    if (!m_audio) return;
    m_mixer.stopMusic(0.0f);
    m_music = {};
    m_musicTry = {};
    if (e.from == "none") return playMusic(std::string(d.name), 0.0);
    auto [track, section] = enterFrom(m_file.music, e.from);
    if (track == "*") { // one that has no row of its own
        track.clear();
        for (const MusicDef& o : m_file.music)
            if (track.empty() && o.name != d.name && stemCount(o) > 0 && std::none_of(d.enters.begin(), d.enters.end(), [&](const EnterDef& r) { return enterFrom(m_file.music, r.from).first == o.name; }))
                track = o.name;
    }
    const int at = indexOf(m_file.music, track);
    if (at < 0) return notify(tr("There is no other track to come from"), true);
    const MusicDef& o = m_file.music[static_cast<size_t>(at)];
    const ClipRef* const stem = firstStem(o);
    const Wave* const w = stem ? wave(stem->name) : nullptr;
    const double length = w ? w->seconds : 0.0;
    const int part = section.empty() ? -1 : indexOf(o.sections, section);
    const double begin = part >= 0 ? static_cast<double>(o.sections[static_cast<size_t>(part)].from) : 0.0;
    double from = begin;
    if (e.at == "end") {
        const double end = part >= 0 ? sectionEnd(o, static_cast<size_t>(part), length) : !o.sections.empty() ? sectionEnd(o, static_cast<size_t>(sectionsByTime(o).front()), length) : o.loopEnd > 0.0f ? static_cast<double>(o.loopEnd) : length;
        from = std::max(end - 3.0, begin);
    } else if (const int marker = indexOf(o.markers, e.at); marker >= 0) {
        from = std::max(static_cast<double>(o.markers[static_cast<size_t>(marker)].at) - 3.0, begin);
    }
    playMusic(std::string(track), from);
    m_musicTry = {.to = d.name, .when = m_time + 1.5};
}

// ---------------------------------------------------------------- Playlist

void App::drawPlaylist(MusicDef& d) {
    form::section(tr("Tracks"));
    ImGui::PushID("playlist");
    const MusicInfo info = m_audio ? m_mixer.music() : MusicInfo{};
    const float square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    int removed = -1, from = -1, to = -1;
    for (size_t i = 0; i < d.tracks.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const int at = indexOf(m_file.music, d.tracks[i]);
        const bool nested = at >= 0 && isPlaylist(m_file.music[static_cast<size_t>(at)]), plays = info.playlist == d.name && info.track == d.tracks[i];
        const std::string text = std::to_string(i + 1) + ".  " + (at < 0 ? trf("%s (missing)", d.tracks[i].c_str()) : nested ? trf("%s (a playlist: skipped)", d.tracks[i].c_str()) : d.tracks[i]);
        if (at < 0 || nested) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        ImGui::AlignTextToFramePadding();
        ImGui::Selectable((text + "###row").c_str(), plays, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(std::max(ImGui::GetContentRegionAvail().x - square - gap, 40.0f), square));
        if (at < 0 || nested) ImGui::PopStyleColor();
        if (at >= 0 && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_musicSelected = at;
        ImGui::SetItemTooltip("%s", tr("Drag: another place. Double-click shows the track"));
        if (ImGui::BeginDragDropSource()) {
            const int dragging = static_cast<int>(i);
            ImGui::SetDragDropPayload(kTrackPayload, &dragging, sizeof(dragging));
            ImGui::TextUnformatted(d.tracks[i].c_str());
            ImGui::EndDragDropSource();
        }
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kTrackPayload)) from = *static_cast<const int*>(p->Data), to = static_cast<int>(i);
            ImGui::EndDragDropTarget();
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removed = static_cast<int>(i);
        ImGui::PopID();
    }
    if (from >= 0 && to >= 0) moveItem(d.tracks, static_cast<size_t>(from), static_cast<size_t>(to));
    else if (removed >= 0) d.tracks.erase(d.tracks.begin() + removed);
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, form::kValueWidth * form::dpi()));
    if (ImGui::BeginCombo("##addtrack", tr("+ Add track"))) {
        for (const MusicDef& o : m_file.music)
            if (o.name != d.name && !isPlaylist(o) && ImGui::Selectable(o.name.c_str())) d.tracks.push_back(o.name);
        ImGui::EndCombo();
    }
    form::label(tr("Order"));
    orderCombo("##order", d.order);
    form::label(tr("Gap"), tr("Silence between two tracks. 0: they go over into each other as their transitions say"));
    ImGui::DragFloat("##gap", &d.gap, 0.05f, 0.0f, 600.0f, d.gap > 0.0f ? "%.2f s" : tr("none"), ImGuiSliderFlags_AlwaysClamp);
    form::label(tr("Rounds"), tr("How often it goes through all of them. 0: until the game stops it"));
    int rounds = static_cast<int>(d.repeats);
    if (ImGui::DragInt("##repeats", &rounds, 0.05f, 0, 1000, rounds ? "%d" : tr("until it is stopped"), ImGuiSliderFlags_AlwaysClamp)) d.repeats = static_cast<uint32_t>(rounds);
    ImGui::PopID();
}

// ---------------------------------------------------------------- The rest of a track

void App::drawTrackFields(size_t index, bool playlist) {
    MusicDef& d = m_file.music[index];
    const float dpi = form::dpi();
    const bool wide = !playlist && ImGui::GetContentRegionAvail().x >= 720.0f * dpi;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(wide ? 12.0f * dpi : 0.0f, 0.0f));
    const bool table = ImGui::BeginTable("##columns", wide ? 2 : 1, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX);
    ImGui::PopStyleVar();
    if (!table) return;
    ImGui::TableNextColumn();
    form::section(playlist ? tr("Playlist") : tr("Track"));
    std::string error;
    const std::string was = d.name;
    if (nameField((std::string(tr("Name")) + "##music").c_str(), d.name, m_musicRename, sizeof(m_musicRename), m_musicRenaming, m_musicSelected,
                  [&](const std::string& n) { return std::any_of(m_file.music.begin(), m_file.music.end(), [&](const MusicDef& o) { return &o != &d && o.name == n; }); },
                  error, trf("game code: playMusic(\"%s\")", d.name.c_str()).c_str())) {
        const std::string now = std::exchange(d.name, was);
        if (askRename(UseKind::Music, was, now)) renameMusic(was, now);
    }
    form::label("");
    if (ImGui::SmallButton(tr("Where it is used..."))) showUses(UseKind::Music, d.name);
    if (!error.empty()) notify(error, true);
    if (playlist) {
        ImGui::EndTable();
        return;
    }
    form::label(tr("Volume"));
    form::slider("##musicvolume", &d.volume, 0.0f, 2.0f, "%.2f");
    form::label(tr("Bus"));
    busCombo("##musicbus", d.bus, m_file, false);
    form::label(tr("Loop"));
    if (iconButton(kIconLoop, tr("Loop"), false, d.sections.empty() ? tr("Plays again from the start until the game stops it") : tr("After the last section it goes back to where the loop starts"), d.loop)) d.loop = !d.loop;
    if (d.loop) {
        const float width = form::label(tr("Loop from, to"), tr("What is before the first time plays once (an intro). The second one at 0 is the end of the file."));
        ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        ImGui::DragFloat("##loopStart", &d.loopStart, 0.01f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        ImGui::DragFloat("##loopEnd", &d.loopEnd, 0.01f, 0.0f, 3600.0f, d.loopEnd > 0.0f ? "%.3f s" : tr("the end"), ImGuiSliderFlags_AlwaysClamp);
    }

    if (wide) ImGui::TableNextColumn();
    form::section(tr("Timing"));
    form::label(tr("BPM"), tr("At the start. Right-click the ruler above the waveform for a change on the way"));
    ImGui::DragFloat("##bpm", &d.bpm, 0.5f, 20.0f, 400.0f, "%.6g");
    d.bpm = std::max(d.bpm, 1.0f);
    int beats = static_cast<int>(d.beatsPerBar);
    form::label(tr("Beats per bar"));
    if (form::slider("##beats", &beats, 1, 12)) d.beatsPerBar = static_cast<uint32_t>(beats);
    form::label(tr("Pickup before beat 1"));
    ImGui::DragFloat("##pickup", &d.offset, 0.005f, 0.0f, 10.0f, "%.3f s");
    if (!d.stemItems.empty()) {
        form::label(tr("Stem fade"), tr("How long stems take to follow a parameter, where they don't say it themselves"));
        ImGui::DragFloat("##stemfade", &d.stemFade, 0.01f, 0.0f, 10.0f, "%.2f s");
    }
    if (!d.stems.empty() && form::foldSection(tr("Stem parameter"), d.stemParam.empty() ? tr("none") : d.stemParam.c_str(), !d.stemParam.empty())) {
        char param[64];
        std::snprintf(param, sizeof(param), "%s", d.stemParam.c_str());
        form::label(tr("Name"));
        if (ImGui::InputTextWithHint("##stemparam", tr("e.g. tension"), param, sizeof(param))) d.stemParam = param;
        ImGui::SetItemTooltip("%s", tr("No parameter: every stem plays. With one, stems after the first come in one by one as it rises."));
        form::label(tr("Range"));
        ImGui::DragFloatRange2("##stem", &d.paramMin, &d.paramMax, 0.05f);
        if (d.stemItems.empty()) {
            form::label(tr("Stem fade"));
            ImGui::DragFloat("##stemfade", &d.stemFade, 0.01f, 0.0f, 10.0f, "%.2f s");
        }
    }
    drawMusicMarkers(index);
    ImGui::EndTable();
}

void App::renameMusic(const std::string& from, const std::string& to) {
    if (std::any_of(m_file.music.begin(), m_file.music.end(), [&](const MusicDef& o) { return o.name == to; })) return;
    for (MusicDef& d : m_file.music) {
        if (d.name != from) continue;
        d.name = from; // renameTrack looks for it
        renameTrack(m_file.music, from, to);
        d.name = to;
        renameActionTargets(m_file, ActionKind::Music, from, to);
        if (m_playlistShown == from) m_playlistShown = to;
        m_music = {}; // the runtime knows it by its old name
        m_musicTry = {};
        m_musicRenaming = -1;
        return;
    }
}

} // namespace mkaudio::tool
