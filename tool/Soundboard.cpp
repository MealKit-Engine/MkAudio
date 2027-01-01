#include "Soundboard.h"

#include "App.h"
#include "EffectEditor.h"
#include "AppShared.h"
#include "Strings.h"
#include "UserStore.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <sstream>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr const char* kBoardsFile = "soundboards.txt";
constexpr size_t kSoundsKept = 16; // of a row that starts again and again

} // namespace

Board* App::board() { return m_board >= 0 && m_board < static_cast<int>(m_boards.size()) ? &m_boards[static_cast<size_t>(m_board)] : nullptr; }

void App::loadBoards() {
    m_boards.clear();
    if (!m_userDir.empty())
        if (const auto lines = kept(kBoardsFile)) m_boards = readBoards(*lines);
    m_savedBoards = writeBoards(m_boards);
    m_board = m_boards.empty() ? -1 : 0;
    m_boardRow = -1;
    m_boardFrom = -1.0;
}

void App::keepBoards() {
    if (m_userDir.empty() || m_project.empty() || ImGui::IsAnyItemActive()) return;
    std::vector<std::string> now = writeBoards(m_boards);
    if (now == m_savedBoards) return;
    m_savedBoards = std::move(now);
    keep(kBoardsFile, m_savedBoards);
}

// The mixer has no volume for one play: a row with its own one plays a copy of the event
std::string App::rowEvent(size_t row) const {
    const BoardRow& r = m_boards[static_cast<size_t>(m_board)].rows[row];
    return r.volume == 1.0f ? r.event : r.event + kCopyMark + std::to_string(row);
}

void App::addRowEvents(std::vector<EventDef>& events) const {
    if (m_board < 0 || m_board >= static_cast<int>(m_boards.size())) return;
    const std::vector<BoardRow>& rows = m_boards[static_cast<size_t>(m_board)].rows;
    const size_t count = events.size();
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].volume == 1.0f) continue;
        const auto e = std::find_if(events.begin(), events.begin() + static_cast<std::ptrdiff_t>(count), [&](const EventDef& o) { return o.name == rows[i].event; });
        if (e == events.begin() + static_cast<std::ptrdiff_t>(count)) continue;
        EventDef copy = *e;
        copy.name = rowEvent(i);
        copy.volume *= rows[i].volume;
        events.push_back(std::move(copy));
    }
}

std::string App::rowKey() const { // what of the board the mixer's events depend on
    std::string key;
    if (m_board < 0 || m_board >= static_cast<int>(m_boards.size())) return key;
    const std::vector<BoardRow>& rows = m_boards[static_cast<size_t>(m_board)].rows;
    for (size_t i = 0; i < rows.size(); ++i)
        if (rows[i].volume != 1.0f) key += rowEvent(i) + " " + std::to_string(rows[i].volume) + "\n";
    return key;
}

void App::playRow(size_t row) {
    Board* b = board();
    if (!b || row >= b->rows.size()) return;
    BoardRow& r = b->rows[row];
    if (m_boardInGame) {
        for (size_t i = 0; i < m_live.size(); ++i)
            if (m_liveOn[i]) request(m_live[i], "POST", "audio/play", "event=" + urlEncode(r.event), 200);
    }
    if (!m_audio) return;
    std::erase_if(r.sounds, [this](Handle h) { return !m_mixer.playing(h); });
    if (r.sounds.size() >= kSoundsKept) {
        m_mixer.stop(r.sounds.front());
        r.sounds.erase(r.sounds.begin());
    }
    const std::string name = rowEvent(row);
    r.sounds.push_back(r.placed ? m_mixer.play(name, r.at) : m_mixer.play2D(name));
}

void App::stopRows() {
    m_boardFrom = -1.0;
    for (Board& b : m_boards)
        for (BoardRow& r : b.rows) {
            for (const Handle h : r.sounds) m_mixer.stop(h, 0.05f);
            r.sounds.clear();
            r.next = -1.0;
        }
}

void App::playBoard() {
    stopRows();
    Board* b = board();
    if (!b) return;
    m_boardFrom = m_time;
    for (BoardRow& r : b->rows) r.next = m_time + static_cast<double>(r.start);
}

void App::updateBoard() {
    Board* b = board();
    if (!b) return;
    for (size_t i = 0; i < b->rows.size(); ++i) {
        BoardRow& r = b->rows[i];
        if (r.next < 0.0 || m_time < r.next) continue;
        r.next = r.every > 0.0f ? std::max(r.next + static_cast<double>(r.every), m_time) : -1.0; // a slow frame isn't caught up with
        playRow(i);
    }
    if (m_boardFrom >= 0.0 && std::all_of(b->rows.begin(), b->rows.end(), [this](const BoardRow& r) {
            return r.next < 0.0 && std::none_of(r.sounds.begin(), r.sounds.end(), [this](Handle h) { return m_mixer.playing(h); });
        }))
        m_boardFrom = -1.0;
}

void App::addRows(const std::vector<std::string>& events) {
    if (!board()) {
        m_boards.push_back({tr("Board 1"), {}});
        m_board = 0;
    }
    for (const std::string& name : events) {
        BoardRow r;
        r.event = name;
        const auto e = std::find_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == name; });
        r.placed = e != m_file.events.end() && e->spatial;
        const auto place = static_cast<float>(board()->rows.size() % 5); // side by side in front of the listener
        r.at = {m_listener.x + (place - 2.0f) * 3.0f, 0.0f, m_listener.z + 5.0f};
        board()->rows.push_back(std::move(r));
    }
}

void App::drawSoundboard() {
    bool* open = m_shell.dock.panel("Soundboard"); // nullptr: closed
    if (!open) return;
    if (const ImGuiWindow* buses = ImGui::FindWindowByName("###Buses"); buses && buses->DockId) ImGui::SetNextWindowDockID(buses->DockId, ImGuiCond_FirstUseEver);
    ImGui::Begin(panelTitle(kIconBoard, "Soundboard").c_str(), open);
    const float d = form::dpi(), square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    const auto dropHere = [&] {
        if (!ImGui::BeginDragDropTarget()) return;
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEventPayload)) {
            std::vector<std::string> names;
            std::istringstream in(std::string(static_cast<const char*>(p->Data), static_cast<size_t>(p->DataSize)));
            for (std::string name; std::getline(in, name);) names.push_back(name);
            addRows(names);
        }
        ImGui::EndDragDropTarget();
    };

    // ---- Which board, play, stop
    const bool playing = m_boardFrom >= 0.0;
    ImGui::BeginDisabled(!m_audio || !board() || board()->rows.empty());
    if (iconButton(kIconPlay, tr("Play all"), false, tr("Each one at its start time"))) playBoard();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (iconButton(kIconStop, tr("Stop all"))) stopRows();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    if (playing) ImGui::Text("%.1f s", m_time - m_boardFrom);
    else ImGui::TextDisabled("0.0 s");
    ImGui::SameLine(0.0f, gap * 2.0f);
    ImGui::SetNextItemWidth(std::min(180.0f * d, ImGui::GetContentRegionAvail().x * 0.4f));
    if (ImGui::BeginCombo("##board", board() ? board()->name.c_str() : tr("no board"))) {
        for (int i = 0; i < static_cast<int>(m_boards.size()); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(m_boards[static_cast<size_t>(i)].name.c_str(), i == m_board) && i != m_board) {
                stopRows();
                m_board = i;
                m_boardRow = -1;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine();
    if (iconButton(kIconMore, tr("Boards"))) {
        ImGui::OpenPopup("##boards");
        std::snprintf(m_boardName, sizeof(m_boardName), "%s", board() ? board()->name.c_str() : "");
    }
    if (ImGui::BeginPopup("##boards")) {
        if (board()) {
            ImGui::SetNextItemWidth(200.0f * d);
            if (ImGui::InputTextWithHint("##name", tr("Name"), m_boardName, sizeof(m_boardName)) && m_boardName[0]) board()->name = m_boardName;
            ImGui::Separator();
        }
        if (ImGui::MenuItem(tr("New board"))) {
            stopRows();
            m_boards.push_back({trf("Board %d", static_cast<int>(m_boards.size()) + 1), {}});
            m_board = static_cast<int>(m_boards.size()) - 1;
            m_boardRow = -1;
        }
        if (board() && ImGui::BeginMenu(tr("Delete this board"))) {
            if (ImGui::MenuItem(trf("Delete %s", board()->name.c_str()).c_str())) {
                stopRows();
                m_boards.erase(m_boards.begin() + m_board);
                m_board = std::min(m_board, static_cast<int>(m_boards.size()) - 1);
                m_boardRow = -1;
            }
            ImGui::EndMenu();
        }
        ImGui::EndPopup();
    }
    if (!m_live.empty()) {
        form::sameLineIfFits(ImGui::CalcTextSize(tr("In the game")).x + square + gap);
        checkbox(tr("In the game"), &m_boardInGame);
        ImGui::SetItemTooltip("%s", tr("Each start plays in the running game too, at its listener"));
    }
    if (!m_shell.dock.isOpen("Top view")) {
        form::sameLineIfFits(ImGui::CalcTextSize(tr("Show the top view")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        if (ImGui::Button(tr("Show the top view"))) m_shell.dock.show("Top view");
    }

    // ---- Rows
    ImGui::BeginChild("##rows");
    Board* b = board();
    if (!b || b->rows.empty()) {
        mkkit::emptyState(tr("Drag events here from the list, to hear them together."));
    } else if (ImGui::BeginTable("##sounds", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_ScrollY,
                                 ImVec2(0.0f, std::min(ImGui::GetContentRegionAvail().y - square, static_cast<float>(b->rows.size() + 1) * (square + 8.0f * d) + 4.0f * d)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Event"), ImGuiTableColumnFlags_None, 1.8f);
        ImGui::TableSetupColumn(tr("Volume"), ImGuiTableColumnFlags_None, 0.9f);
        ImGui::TableSetupColumn(tr("Place"), ImGuiTableColumnFlags_None, 1.5f);
        ImGui::TableSetupColumn(tr("Start time"), ImGuiTableColumnFlags_None, 0.7f);
        ImGui::TableSetupColumn(tr("Again every"), ImGuiTableColumnFlags_None, 0.7f);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, square * 3.0f + gap * 2.0f);
        ImGui::TableHeadersRow();
        int removeAt = -1;
        for (size_t i = 0; i < b->rows.size(); ++i) {
            BoardRow& r = b->rows[i];
            const bool missing = std::none_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& e) { return e.name == r.event; });
            const bool sounds = std::any_of(r.sounds.begin(), r.sounds.end(), [this](Handle h) { return m_mixer.playing(h); });
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!m_audio || missing);
            if (iconButton(sounds ? kIconStop : kIconPlay, sounds ? tr("Stop") : tr("Play"))) {
                if (sounds) {
                    for (const Handle h : r.sounds) m_mixer.stop(h, 0.05f);
                    r.next = -1.0;
                } else {
                    playRow(i);
                }
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (missing) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
            if (ImGui::Selectable((missing ? trf("%s (missing)", r.event.c_str()) : r.event).c_str(), m_boardRow == static_cast<int>(i), ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, square))) {
                m_boardRow = static_cast<int>(i);
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) select(r.event);
            }
            if (missing) ImGui::PopStyleColor();
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            volumeSlider("##volume", r.volume);
            ImGui::TableNextColumn();
            if (ImGui::Button(r.placed ? "3D" : "2D", ImVec2(square * 1.4f, 0.0f))) r.placed = !r.placed;
            ImGui::SetItemTooltip("%s", r.placed ? tr("Stands in the world. Click: at the listener") : tr("At the listener. Click: place it in the world"));
            if (r.placed) {
                ImGui::SameLine();
                const float each = (ImGui::GetContentRegionAvail().x - gap) * 0.5f;
                ImGui::SetNextItemWidth(each);
                bool moved = ImGui::DragFloat("##x", &r.at.x, 0.05f, -2000.0f, 2000.0f, "x %.1f");
                ImGui::SameLine();
                ImGui::SetNextItemWidth(each);
                moved |= ImGui::DragFloat("##z", &r.at.z, 0.05f, -2000.0f, 2000.0f, "z %.1f");
                if (moved)
                    for (const Handle h : r.sounds) m_mixer.setPosition(h, r.at);
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::DragFloat("##start", &r.start, 0.02f, 0.0f, 600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::DragFloat("##every", &r.every, 0.02f, 0.0f, 600.0f, r.every > 0.0f ? "%.2f s" : tr("once"), ImGuiSliderFlags_AlwaysClamp);
            if (r.every > 0.0f && r.every < 0.05f) r.every = 0.05f;
            ImGui::TableNextColumn();
            auditionLetters(r.event, m_audition.muteEvents, m_audition.soloEvents);
            ImGui::SameLine();
            if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (removeAt >= 0) {
            for (const Handle h : b->rows[static_cast<size_t>(removeAt)].sounds) m_mixer.stop(h, 0.05f);
            b->rows.erase(b->rows.begin() + removeAt);
            m_boardRow = -1;
        }
    }
    ImGui::EndChild();
    dropHere();
    ImGui::End();
}

} // namespace mkaudio::tool
