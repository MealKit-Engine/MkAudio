// The Events panel in App (App.h): the list with its folders, tags and colors, several events selected at once and edited together, and what is
// silenced while listening (mute and solo). Folders are only a view: the order of the file stays the order of the events.
#include "App.h"
#include "AppShared.h"
#include "Strings.h"
#include "SynthEdit.h"
#include "UserStore.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/List.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

constexpr const char* kFoldsFile = "folders.txt";
constexpr uint32_t kColors[] = {0xE5484D, 0xF76B15, 0xFFC53D, 0x46A758, 0x12A594, 0x3E8FE0, 0x8E4EC6, 0xE93D82};

std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string word; in >> word;) out.push_back(word);
    return out;
}

// "a / b//c " as the file has it: "a/b/c"
std::string folderPath(const std::string& text) {
    std::string out;
    std::istringstream in(text);
    for (std::string part; std::getline(in, part, '/');) {
        const size_t from = part.find_first_not_of(" \t"), to = part.find_last_not_of(" \t");
        if (from == std::string::npos) continue;
        out += (out.empty() ? "" : "/") + part.substr(from, to - from + 1);
    }
    return out;
}

bool inFolder(const std::string& folder, const std::string& parent) {
    return folder == parent || (folder.size() > parent.size() && folder.compare(0, parent.size(), parent) == 0 && folder[parent.size()] == '/');
}

std::string parentOf(const std::string& folder) {
    const size_t slash = folder.find_last_of('/');
    return slash == std::string::npos ? std::string() : folder.substr(0, slash);
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return text;
}

bool has(const std::vector<std::string>& names, const std::string& name) { return std::find(names.begin(), names.end(), name) != names.end(); }

void put(std::vector<std::string>& names, const std::string& name, bool on) {
    std::erase(names, name);
    if (on) names.push_back(name);
}

ImVec4 colorOf(uint32_t rgb) { return mkkit::rgb(rgb); }

} // namespace

std::string valueText(bool v) { return v ? tr("on") : tr("off"); }

struct App::Folder {
    std::string path;
    std::vector<Folder> inside;
    std::vector<int> events; // right in it
    int count = 0;           // with those in the folders inside
};

// ---------------------------------------------------------------- Selection

bool App::eventPicked(int index) const {
    return index == m_selected || (index >= 0 && index < static_cast<int>(m_file.events.size()) && has(m_also, m_file.events[static_cast<size_t>(index)].name));
}

std::vector<int> App::pickedEvents() const {
    std::vector<int> out;
    if (!eventSelected()) return out;
    for (int i = 0; i < static_cast<int>(m_file.events.size()); ++i)
        if (eventPicked(i)) out.push_back(i);
    return out;
}

// add: Ctrl, one more or one less. range: Shift, all between the last one clicked and this one, as the list shows them
void App::clickEvent(int index, bool add, bool range) {
    const auto nameAt = [this](int i) { return m_file.events[static_cast<size_t>(i)].name; };
    if ((!add && !range) || !eventSelected() || presetShown()) {
        selectEvent(index);
        m_anchor = nameAt(index);
        return;
    }
    if (range) {
        const auto from = std::find_if(m_listOrder.begin(), m_listOrder.end(), [&](int i) { return i < static_cast<int>(m_file.events.size()) && nameAt(i) == m_anchor; });
        const auto to = std::find(m_listOrder.begin(), m_listOrder.end(), index);
        if (from == m_listOrder.end() || to == m_listOrder.end()) {
            clickEvent(index, false, false);
            return;
        }
        const std::vector<int> all(std::min(from, to), std::max(from, to) + 1);
        selectEvent(index);
        for (const int i : all)
            if (i != index) m_also.push_back(nameAt(i));
        return;
    }
    m_anchor = nameAt(index);
    if (index != m_selected && !eventPicked(index)) { // the last one clicked is the one the panel shows
        std::vector<std::string> also = m_also;
        also.push_back(nameAt(m_selected));
        selectEvent(index);
        m_also = std::move(also);
    } else if (index != m_selected) {
        std::erase(m_also, nameAt(index));
    } else if (!m_also.empty()) {
        std::vector<std::string> also = m_also;
        const std::string next = also.back();
        also.pop_back();
        for (int i = 0; i < static_cast<int>(m_file.events.size()); ++i)
            if (nameAt(i) == next) selectEvent(i);
        m_also = std::move(also);
    }
}

void App::selectAllEvents() {
    if (m_listOrder.empty()) return;
    const int first = std::find(m_listOrder.begin(), m_listOrder.end(), m_selected) != m_listOrder.end() ? m_selected : m_listOrder.front();
    const std::vector<int> all = m_listOrder;
    selectEvent(first);
    for (const int i : all)
        if (i != first && i < static_cast<int>(m_file.events.size())) m_also.push_back(m_file.events[static_cast<size_t>(i)].name);
}

void App::eventRenamed(const std::string& from, const std::string& to) {
    m_versions.renamed(from, to);
    followRename(from, to);
    if (from != to) renameActionTargets(m_file, ActionKind::Play, from, to); // "do" lines that start or stop it
}

void App::followRename(const std::string& from, const std::string& to) {
    if (from == to) return;
    for (std::vector<std::string>* names : {&m_audition.muteEvents, &m_audition.soloEvents, &m_also}) {
        std::erase(*names, to); // of a deleted event
        std::replace(names->begin(), names->end(), from, to);
    }
    for (Board& b : m_boards)
        for (BoardRow& r : b.rows)
            if (r.event == from) r.event = to;
    if (m_anchor == from) m_anchor = to;
    if (m_compare && m_compare->event == to) m_compare.reset();
    if (m_compare && m_compare->event == from) m_compare->event = to;
}

// ---------------------------------------------------------------- Several events at once

std::vector<std::string> App::eventBuses() const {
    std::vector<std::string> out;
    for (const char* b : kStandardBuses)
        if (std::string(b) != "master") out.push_back(b);
    for (const BusDef& b : m_file.buses)
        if (b.name != "master" && !has(out, b.name)) out.push_back(b.name);
    return out;
}

// Draws the primary one. What changed in it is done to the others too
void App::editMany(const std::function<void(EventDef&)>& draw) {
    EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    const std::vector<int> picked = pickedEvents();
    for (const int i : picked)
        if (i != m_selected) m_others.push_back(&m_file.events[static_cast<size_t>(i)]);
    const EventDef before = e;
    const std::string text = textOf(e);
    draw(e);
    m_others.clear();
    if (textOf(e) == text) return;
    // A drag starts from the same events each frame: else a setting one of them has no place for would be tried again and again
    if (!m_manyEdit) {
        m_manyEdit = ManyEdit{before, {}, {}};
        for (const int i : picked)
            if (i != m_selected) m_manyEdit->others.push_back(m_file.events[static_cast<size_t>(i)]);
    }
    m_manyEdit->lost.clear();
    for (const EventDef& start : m_manyEdit->others) {
        const auto at = std::find_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == start.name; });
        if (at == m_file.events.end()) continue;
        EventDef next = start;
        std::vector<std::string> lost;
        if (e.base != m_manyEdit->before.base) setBase(m_file, next, e.base, &lost);
        else applyChange(m_file, m_manyEdit->before, e, next, &lost);
        next.name = start.name;
        *at = std::move(next);
        if (!lost.empty()) m_manyEdit->lost.push_back(start.name);
    }
}

void App::settleMany() {
    if (!m_manyEdit || ImGui::IsAnyItemActive()) return;
    if (!m_manyEdit->lost.empty()) {
        std::string names;
        for (size_t i = 0; i < m_manyEdit->lost.size() && i < 4; ++i) names += (i ? ", " : "") + m_manyEdit->lost[i];
        if (m_manyEdit->lost.size() > 4) names += ", ...";
        m_notices.warn(trf("%d event(s) have no place for all of this change and keep what they had there: %s", static_cast<int>(m_manyEdit->lost.size()), names.c_str()));
    }
    m_manyEdit.reset();
}

// "2 more" of the title, and what a value is in each of them
std::string App::mixedTip(const std::vector<std::pair<std::string, std::string>>& values) const {
    std::string text = tr("Not the same in all of them. A change here goes to all.");
    for (size_t i = 0; i < values.size() && i < 12; ++i) text += "\n" + values[i].first + (values[i].second.empty() ? "" : ": " + values[i].second);
    if (values.size() > 12) text += "\n" + trf("and %d more", static_cast<int>(values.size() - 12));
    return text;
}

// ---------------------------------------------------------------- Mute and solo

// Only names that are there: a solo of an event that is gone would silence everything
Audition App::auditionNow() const {
    Audition a = m_audition;
    const auto gone = [this](const std::string& name) { return std::none_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& e) { return e.name == name; }); };
    std::erase_if(a.muteEvents, gone);
    std::erase_if(a.soloEvents, gone);
    const auto goneBus = [this](const std::string& name) { return !knownBus(m_file, name); };
    std::erase_if(a.muteBuses, goneBus);
    std::erase_if(a.soloBuses, goneBus);
    return a;
}

void App::applyAudition() {
    if (!m_audio) return;
    const Audition now = auditionNow();
    if (rowKey() == m_heardRows && now.muteEvents == m_heard.muteEvents && now.soloEvents == m_heard.soloEvents && now.muteBuses == m_heard.muteBuses && now.soloBuses == m_heard.soloBuses) return;
    m_heardRows = rowKey();
    m_heard = now;
    Audition copies = now; // a row of the soundboard may play a copy of its event
    if (const Board* b = board())
        for (size_t i = 0; i < b->rows.size(); ++i)
            for (std::vector<std::string>* names : {&copies.muteEvents, &copies.soloEvents})
                if (has(*names, b->rows[i].event)) names->push_back(rowEvent(i));
    m_mixer.setAudition(copies);
}

void App::auditionPicked(bool solo) {
    std::vector<std::string>& names = solo ? m_audition.soloEvents : m_audition.muteEvents;
    const std::vector<int> picked = pickedEvents();
    const bool all = std::all_of(picked.begin(), picked.end(), [&](int i) { return has(names, m_file.events[static_cast<size_t>(i)].name); });
    for (const int i : picked) put(names, m_file.events[static_cast<size_t>(i)].name, !all);
}

// Two letters in the row of a bus, or of an event on a soundboard
void App::auditionLetters(const std::string& bus, std::vector<std::string>& mute, std::vector<std::string>& solo) {
    const auto letter = [&](const char* text, const char* tip, std::vector<std::string>& names, const ImVec4& color) {
        const bool on = has(names, bus);
        ImGui::PushStyleColor(ImGuiCol_Button, on ? color : ImVec4(0, 0, 0, 0));
        if (on) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::gray(2)), ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color);
        const std::string id = std::string(text) + "##" + bus + text;
        if (ImGui::Button(id.c_str(), ImVec2(ImGui::GetFrameHeight(), 0.0f))) put(names, bus, !on);
        ImGui::PopStyleColor(on ? 3 : 1);
        ImGui::SetItemTooltip("%s", tip);
    };
    letter("M", tr("Mute: only here while listening, it isn't saved"), mute, mkkit::warning());
    ImGui::SameLine(0.0f, 2.0f * form::dpi());
    letter("S", tr("Solo: only this and what is in it is heard. It isn't saved"), solo, mkkit::good());
}

// ---------------------------------------------------------------- Folders

std::optional<std::vector<std::string>> App::kept(const char* file) {
    std::erase(m_unkept, file);
    auto lines = readKept(pathOf(m_userDir) / file, m_project);
    if (!lines) m_unkept.push_back(file); // written now, it would lose what is in it
    return lines;
}

void App::keep(const char* file, const std::vector<std::string>& lines) {
    if (!has(m_unkept, file) && writeKept(pathOf(m_userDir) / file, m_project, lines)) return;
    if (!std::exchange(m_keepSaid, true)) notify(trf("Cannot save %s in the user folder: soundboards and closed folders are not kept", file), true);
}

void App::readFolds() {
    m_closedFolders.clear();
    m_newFolders.clear();
    if (m_userDir.empty()) return;
    const auto lines = kept(kFoldsFile);
    if (!lines) return;
    for (const std::string& line : *lines)
        if (line.rfind("closed ", 0) == 0) m_closedFolders.push_back(line.substr(7));
}

void App::foldFolder(const std::string& path, bool closed) {
    put(m_closedFolders, path, closed);
    if (m_userDir.empty()) return;
    std::vector<std::string> lines;
    for (const std::string& f : m_closedFolders) lines.push_back("closed " + f);
    keep(kFoldsFile, lines);
}

void App::moveToFolder(const std::vector<std::string>& events, const std::string& folder) {
    for (EventDef& e : m_file.events)
        if (has(events, e.name)) e.folder = folder;
}

// Also what is in the folders inside it. An empty name takes it apart: what was in it goes one up
void App::renameFolder(const std::string& from, const std::string& to) {
    const auto rename = [&](std::string& folder) {
        if (!inFolder(folder, from)) return;
        folder = to + folder.substr(from.size());
        if (!folder.empty() && folder.front() == '/') folder.erase(0, 1);
    };
    for (EventDef& e : m_file.events) rename(e.folder);
    for (std::string& f : m_newFolders) rename(f);
    for (std::string& f : m_closedFolders) rename(f);
    std::erase(m_newFolders, std::string());
    std::erase(m_closedFolders, std::string());
    foldFolder(to.empty() ? from : to, has(m_closedFolders, to.empty() ? from : to)); // written under the new names
}

void App::askFolder(bool rename, const std::string& path) {
    m_folderAsked = true;
    m_folderRename = rename;
    m_folderFrom = path;
    std::snprintf(m_folderName, sizeof(m_folderName), "%s", rename ? path.c_str() : path.empty() ? "" : (path + "/").c_str());
}

void App::drawFolderPopup() {
    if (std::exchange(m_folderAsked, false)) ImGui::OpenPopup("##folder");
    if (!ImGui::BeginPopup("##folder")) return;
    ImGui::TextUnformatted(m_folderRename ? tr("Rename the folder") : m_folderTake ? tr("New folder for the selected events") : tr("New folder"));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(240.0f * form::dpi());
    const bool enter = ImGui::InputTextWithHint("##name", tr("e.g. weapons/guns"), m_folderName, sizeof(m_folderName), ImGuiInputTextFlags_EnterReturnsTrue);
    const std::string name = folderPath(m_folderName);
    const bool intoItself = m_folderRename && name != m_folderFrom && inFolder(name, m_folderFrom);
    ImGui::BeginDisabled(name.empty() || intoItself);
    ImGui::SameLine();
    if (ImGui::Button(m_folderRename ? tr("Rename") : tr("Make")) || (enter && !name.empty() && !intoItself)) {
        if (m_folderRename) {
            renameFolder(m_folderFrom, name);
        } else {
            if (!has(m_newFolders, name)) m_newFolders.push_back(name);
            if (m_folderTake) {
                std::vector<std::string> names;
                for (const int i : pickedEvents()) names.push_back(m_file.events[static_cast<size_t>(i)].name);
                moveToFolder(names, name);
            }
        }
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    if (!m_folderRename && !m_folderTake) ImGui::TextDisabled("%s", tr("Drag events into it. A folder without any isn't kept."));
    ImGui::EndPopup();
    if (!ImGui::IsPopupOpen("##folder")) m_folderTake = false;
}

// Lets dragged events fall on the item just drawn
void App::dropOnFolder(const std::string& folder) {
    if (!ImGui::BeginDragDropTarget()) return;
    if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEventPayload)) {
        std::vector<std::string> names;
        std::istringstream in(std::string(static_cast<const char*>(p->Data), static_cast<size_t>(p->DataSize)));
        for (std::string name; std::getline(in, name);) names.push_back(name);
        moveToFolder(names, folder);
        if (!folder.empty() && has(m_closedFolders, folder)) foldFolder(folder, false);
    }
    ImGui::EndDragDropTarget();
}

bool App::matchesFilter(const EventDef& e) const {
    for (const std::string& word : words(m_filter)) {
        if (word.rfind("tag:", 0) == 0) {
            const std::string tag = lower(word.substr(4));
            if (std::none_of(e.tags.begin(), e.tags.end(), [&](const std::string& t) { return lower(t).rfind(tag, 0) == 0; })) return false;
        } else if (e.name.find(word) == std::string::npos) {
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------- The panel

// Folder, tags, color... of everything selected
void App::drawEventMenu() {
    mkkit::Commands& c = m_shell.commands;
    const std::vector<int> picked = pickedEvents();
    const bool many = picked.size() > 1;
    const auto each = [&](const std::function<void(EventDef&)>& change) {
        for (const int i : picked) change(m_file.events[static_cast<size_t>(i)]);
    };
    const auto all = [&](const std::function<bool(const EventDef&)>& test) {
        return std::all_of(picked.begin(), picked.end(), [&](int i) { return test(m_file.events[static_cast<size_t>(i)]); });
    };
    if (many) {
        if (ImGui::MenuItem(iconFont ? (std::string(kIconPlay) + "  " + tr("Play them together")).c_str() : tr("Play them together"), nullptr, false, m_audio)) playPicked();
    } else {
        c.menuItem("Play from the start", false, kIconPlay);
        c.menuItem("Play in game", false, kIconLaunch);
        c.menuItem("Export Event to WAV...");
        if (ImGui::MenuItem(tr("Where it is used..."))) showUses(UseKind::Event, m_file.events[static_cast<size_t>(m_selected)].name);
    }
    if (ImGui::MenuItem(tr("Mute"), nullptr, all([&](const EventDef& e) { return has(m_audition.muteEvents, e.name); }))) auditionPicked(false);
    ImGui::SetItemTooltip("%s", tr("Only here while listening, it isn't saved"));
    if (ImGui::MenuItem(tr("Solo"), nullptr, all([&](const EventDef& e) { return has(m_audition.soloEvents, e.name); }))) auditionPicked(true);
    ImGui::SetItemTooltip("%s", tr("Only here while listening, it isn't saved"));
    ImGui::Separator();
    if (ImGui::BeginMenu(tr("Folder"))) {
        std::vector<std::string> folders = m_newFolders;
        for (const EventDef& e : m_file.events)
            if (!e.folder.empty() && !has(folders, e.folder)) folders.push_back(e.folder);
        std::sort(folders.begin(), folders.end());
        if (ImGui::MenuItem(tr("none"), nullptr, all([](const EventDef& e) { return e.folder.empty(); }))) each([](EventDef& e) { e.folder.clear(); });
        for (const std::string& f : folders)
            if (ImGui::MenuItem((f + "##folder").c_str(), nullptr, all([&](const EventDef& e) { return e.folder == f; }))) each([&](EventDef& e) { e.folder = f; });
        ImGui::Separator();
        if (ImGui::MenuItem(tr("New folder..."))) {
            m_folderTake = true;
            askFolder(false, {});
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Tags"))) {
        std::vector<std::string> tags;
        for (const EventDef& e : m_file.events)
            for (const std::string& t : e.tags)
                if (!has(tags, t)) tags.push_back(t);
        std::sort(tags.begin(), tags.end());
        const auto set = [&](const std::string& tag, bool on) {
            each([&](EventDef& e) {
                if (has(e.tags, tag) != on) put(e.tags, tag, on);
            });
        };
        ImGui::PushItemFlag(ImGuiItemFlags_AutoClosePopups, false);
        for (const std::string& t : tags) {
            const bool on = all([&](const EventDef& e) { return has(e.tags, t); });
            if (ImGui::MenuItem((t + "##tag").c_str(), nullptr, on)) set(t, !on);
        }
        ImGui::PopItemFlag();
        if (!tags.empty()) ImGui::Separator();
        ImGui::SetNextItemWidth(160.0f * form::dpi());
        if (ImGui::InputTextWithHint("##newTag", tr("New tag, then Enter"), m_newTag, sizeof(m_newTag), ImGuiInputTextFlags_EnterReturnsTrue)) {
            for (const std::string& t : words(m_newTag)) set(t, true);
            m_newTag[0] = 0;
        }
        ImGui::SetItemTooltip("%s", tr("The search finds it with tag:name"));
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Color"))) {
        const float side = ImGui::GetFrameHeight();
        for (size_t i = 0; i < std::size(kColors); ++i) {
            if (i % 4) ImGui::SameLine();
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::ColorButton("##color", colorOf(kColors[i]), ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop, ImVec2(side, side)))
                each([&](EventDef& e) { e.color = kColors[i], e.hasColor = true; });
            ImGui::PopID();
        }
        if (ImGui::MenuItem(tr("none"), nullptr, all([](const EventDef& e) { return !e.hasColor; }))) each([](EventDef& e) { e.hasColor = false, e.color = 0; });
        if (ImGui::BeginMenu(tr("Another color"))) {
            const ImVec4 now = colorOf(m_file.events[static_cast<size_t>(m_selected)].color);
            float rgb[3] = {now.x, now.y, now.z};
            if (ImGui::ColorPicker3("##picker", rgb, ImGuiColorEditFlags_NoSidePreview)) {
                const auto byte = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
                const uint32_t color = byte(rgb[0]) << 16 | byte(rgb[1]) << 8 | byte(rgb[2]);
                each([&](EventDef& e) { e.color = color, e.hasColor = true; });
            }
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (many) { // one alone has these in its panel
        if (ImGui::BeginMenu(tr("Bus"))) {
            for (const std::string& bus : eventBuses())
                if (ImGui::MenuItem((bus + "##bus").c_str(), nullptr, all([&](const EventDef& e) { return e.bus == bus; }))) each([&](EventDef& e) { e.bus = bus; });
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu(tr("Preset"))) {
            std::optional<std::string> pick;
            if (ImGui::MenuItem(tr("none"), nullptr, all([](const EventDef& e) { return e.base.empty(); }))) pick = std::string();
            for (const EventDef& p : m_file.presets)
                if (ImGui::MenuItem((p.name + "##preset").c_str(), nullptr, all([&](const EventDef& e) { return e.base == p.name; }))) pick = p.name;
            if (pick) {
                std::vector<std::string> lost;
                each([&](EventDef& e) {
                    if (e.base != *pick) setBase(m_file, e, *pick, &lost);
                });
                sayLost(lost);
            }
            ImGui::EndMenu();
        }
    }
    ImGui::Separator();
    c.menuItem("Copy events", false, kIconCopy);
    c.menuItem("Paste events");
    c.menuItem("Duplicate event", false, kIconCopy);
    c.menuItem("Delete event", false, kIconRemove);
}

void App::playPicked() {
    playEvent(0.0);
    const std::vector<int> picked = pickedEvents();
    for (const int i : picked)
        if (i != m_selected) m_mixer.play(m_file.events[static_cast<size_t>(i)].name, m_place);
}

void App::drawEventRow(int index) {
    const EventDef& e = m_file.events[static_cast<size_t>(index)];
    const ClipRef* first = clipAt(e, 0);
    const NodeDef* synth = first ? nullptr : firstSynth(e);
    const bool noClip = !first && !synth, bad = broken(e), muted = has(m_audition.muteEvents, e.name), solo = has(m_audition.soloEvents, e.name);
    std::string tags;
    for (const std::string& t : e.tags) tags += (tags.empty() ? "" : ", ") + t;
    ImGui::PushID(e.name.c_str());
    const mkkit::ListRowResult row = mkkit::listRow({.id = "event",
                                                     .name = e.name,
                                                     .detail = trf("%d clip(s), %s", clipCount(e) + static_cast<int>(synthCount(e) + std::count_if(e.clips.begin(), e.clips.end(), isEventClip)), e.bus.c_str()),
                                                     .state = bad ? noClip ? tr("no clip") : tr("missing clip") : muted ? tr("muted") : solo ? tr("solo") : "",
                                                     .stateColor = bad ? mkkit::danger() : muted ? mkkit::warning() : mkkit::good(),
                                                     .picture = [&](ImDrawList& draw, ImVec2 min, float size) {
                                                         const ImVec2 max(min.x + size, min.y + size);
                                                         draw.AddRectFilled(min, max, ImGui::GetColorU32(mkkit::gray(3)), size * 0.14f);
                                                         const Wave* w = first ? wave(first->name) : synth ? synthWave(e.name + "/" + synth->id, synth->synth) : nullptr;
                                                         const float pad = size * 0.125f;
                                                         if (w) drawWave(draw, ImVec2(min.x + pad, min.y + pad), ImVec2(max.x - pad, max.y - pad), w->peaks, size * 0.094f);
                                                         if (e.hasColor) draw.AddRectFilled(ImVec2(min.x - size * 0.156f, min.y), ImVec2(min.x - size * 0.0625f, max.y), ImGui::GetColorU32(colorOf(e.color)), size * 0.05f);
                                                     },
                                                     .selected = eventPicked(index) && !presetShown(),
                                                     .tooltip = tags.empty() ? nullptr : tags.c_str()});
    if (index == m_selected && std::exchange(m_revealEvent, false)) ImGui::SetScrollHereY(0.5f);
    if (row.clicked && !row.opened) clickEvent(index, ImGui::GetIO().KeyCtrl, ImGui::GetIO().KeyShift);
    if (row.opened) {
        selectEvent(index);
        playEvent(0.0);
    }
    if (ImGui::BeginDragDropSource()) {
        std::string names = e.name;
        if (eventPicked(index)) {
            names.clear();
            for (const int i : pickedEvents()) names += (names.empty() ? "" : "\n") + m_file.events[static_cast<size_t>(i)].name;
        }
        ImGui::SetDragDropPayload(kEventPayload, names.data(), names.size());
        const int count = static_cast<int>(std::count(names.begin(), names.end(), '\n')) + 1;
        ImGui::TextUnformatted(count > 1 ? trf("%d event(s)", count).c_str() : names.c_str());
        ImGui::EndDragDropSource();
    }
    dropOnFolder(e.folder);
    if (ImGui::IsMouseHoveringRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax())) m_hoveredRow = index;
    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::IsWindowAppearing() && !eventPicked(index)) clickEvent(index, false, false); // the menu is about what is selected
        if (ImGui::IsWindowAppearing() && presetShown()) m_presetSelected = -1;
        drawEventMenu();
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

void App::drawFolder(const Folder& folder, bool open) {
    for (const Folder& f : folder.inside) {
        ImGui::PushID(f.path.c_str());
        const bool shown = open || !has(m_closedFolders, f.path);
        const float d = form::dpi(), height = std::floor(28.0f * d);
        if (ImGui::Selectable("##folder", false, ImGuiSelectableFlags_AllowOverlap, ImVec2(0.0f, height)) && !open) foldFolder(f.path, shown);
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        dropOnFolder(f.path);
        if (ImGui::IsMouseHoveringRect(min, max)) m_hoveredFolder = f.path;
        ImDrawList& draw = *ImGui::GetWindowDrawList();
        const float font = ImGui::GetFontSize(), y = min.y + (height - font) * 0.5f;
        ImGui::RenderArrow(&draw, ImVec2(min.x + 6.0f * d, y), ImGui::GetColorU32(ImGuiCol_TextDisabled), shown ? ImGuiDir_Down : ImGuiDir_Right, 0.8f);
        const std::string count = std::to_string(f.count);
        const float right = max.x - 8.0f * d - ImGui::CalcTextSize(count.c_str()).x;
        draw.AddText(ImVec2(right, y), ImGui::GetColorU32(ImGuiCol_TextDisabled), count.c_str());
        const std::string name = f.path.substr(f.path.find_last_of('/') == std::string::npos ? 0 : f.path.find_last_of('/') + 1);
        ImGui::RenderTextEllipsis(&draw, ImVec2(min.x + 10.0f * d + font, y), ImVec2(right - 6.0f * d, max.y), right - 6.0f * d, name.c_str(), nullptr, nullptr);
        if (ImGui::BeginPopupContextItem("##folderMenu")) {
            if (ImGui::MenuItem(tr("Select its events"))) {
                std::vector<std::string> names;
                int last = -1;
                for (int i = 0; i < static_cast<int>(m_file.events.size()); ++i)
                    if (inFolder(m_file.events[static_cast<size_t>(i)].folder, f.path)) names.push_back(m_file.events[static_cast<size_t>(i)].name), last = i;
                if (last >= 0) {
                    names.pop_back();
                    selectEvent(last);
                    m_also = std::move(names);
                }
            }
            if (ImGui::MenuItem(tr("Rename..."))) askFolder(true, f.path);
            if (ImGui::MenuItem(tr("New folder in it..."))) askFolder(false, f.path);
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Take the folder apart"))) m_after = [this, path = f.path] { renameFolder(path, parentOf(path)); };
            ImGui::SetItemTooltip("%s", tr("Its events stay, one folder up"));
            ImGui::EndPopup();
        }
        if (shown) {
            ImGui::Indent(12.0f * d);
            drawFolder(f, open);
            ImGui::Unindent(12.0f * d);
        }
        ImGui::PopID();
    }
    for (const int i : folder.events) {
        m_listOrder.push_back(i);
        drawEventRow(i);
    }
}

void App::drawEventList() {
    m_eventsFocused = false;
    m_hoveredRow = -1;
    m_hoveredFolder.reset();
    bool* open = m_shell.dock.panel("Events"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconAudio, "Events").c_str(), open);
    m_eventsFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const int total = static_cast<int>(m_file.events.size());
    // The folders, each with what matches
    Folder root;
    const auto folderAt = [&](const std::string& path) {
        Folder* at = &root;
        for (size_t from = 0; from < path.size();) {
            const size_t slash = std::min(path.find('/', from), path.size());
            const std::string here = path.substr(0, slash);
            auto next = std::find_if(at->inside.begin(), at->inside.end(), [&](const Folder& f) { return f.path == here; });
            if (next == at->inside.end()) next = at->inside.insert(std::upper_bound(at->inside.begin(), at->inside.end(), here, [](const std::string& a, const Folder& b) { return lower(a) < lower(b.path); }), Folder{here, {}, {}, 0});
            at = &*next;
            from = slash + 1;
        }
        return at;
    };
    int shown = 0;
    for (int i = 0; i < total; ++i) {
        const EventDef& e = m_file.events[static_cast<size_t>(i)];
        if (!matchesFilter(e)) continue;
        ++shown;
        folderAt(folderPath(e.folder))->events.push_back(i);
    }
    if (!m_filter[0])
        for (const std::string& f : m_newFolders) folderAt(f);
    const std::function<int(Folder&)> count = [&](Folder& f) {
        f.count = static_cast<int>(f.events.size());
        for (Folder& in : f.inside) f.count += count(in);
        return f.count;
    };
    count(root);

    mkkit::searchField("##filter", trf("Search (%s)", m_shell.commands.shortcutOf("Search").c_str()).c_str(), m_filter, sizeof(m_filter),
                       {.shown = shown, .total = total, .focus = std::exchange(m_focusFilter, false)});
    ImGui::SetItemTooltip("%s", tr("Part of a name, or tag:combat for a tag"));
    if (iconButton(kIconAdd, tr("New event"))) ImGui::OpenPopup("##newEvent");
    if (ImGui::BeginPopup("##newEvent")) {
        drawNewEventMenu();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    if (iconButton(kIconFolderAdd, tr("New folder"))) askFolder(false, {});
    ImGui::SameLine();
    ImGui::BeginDisabled(!eventSelected() || presetShown());
    if (iconButton(kIconCopy, tr("Duplicate event"))) duplicateEvent();
    ImGui::SameLine();
    if (iconButton(kIconRemove, tr("Delete event"))) deleteEvent();
    ImGui::EndDisabled();
    drawFolderPopup();
    ImGui::Separator();
    if (m_externalChange) {
        ImGui::TextColored(mkkit::warning(), "%s", tr("sounds.events changed on disk"));
        if (ImGui::SmallButton(tr("Reload (lose my changes)"))) load(true);
        ImGui::Separator();
    }
    if (static_cast<int>(m_file.events.size()) == total) { // else a button above changed the list
        ImGui::BeginChild("##list");
        drawPresetList();
        if (m_file.events.empty())
            mkkit::emptyState(tr("No events yet."), [this] {
                if (mkkit::actionButton(kIconAdd, tr("New event"), {.primary = true, .iconFont = iconFont})) ImGui::OpenPopup("##newEventEmpty");
                if (ImGui::BeginPopup("##newEventEmpty")) {
                    drawNewEventMenu();
                    ImGui::EndPopup();
                }
            });
        else if (shown == 0)
            mkkit::noMatches();
        if (static_cast<int>(m_file.events.size()) == total) {
            m_listOrder.clear();
            drawFolder(root, m_filter[0] != 0);
        }
        if (ImGui::BeginPopupContextWindow("##listMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
            drawNewEventMenu();
            ImGui::Separator();
            m_shell.commands.menuItem("Paste events");
            ImGui::EndPopup();
        }
        if (const ImVec2 rest = ImGui::GetContentRegionAvail(); !root.inside.empty() && rest.y > 4.0f) { // below the rows: out of every folder
            ImGui::InvisibleButton("##rest", ImVec2(std::max(rest.x, 1.0f), rest.y));
            dropOnFolder({});
        }
        ImGui::EndChild();
    }
    m_listHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_RootAndChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    ImGui::End();
    if (const auto after = std::exchange(m_after, nullptr)) after();
}

} // namespace mkaudio::tool
