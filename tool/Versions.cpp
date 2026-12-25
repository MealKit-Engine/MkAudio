// Versions of an event in App (App.h): A against B while editing, and the list of what each event was in this run. Older ones are git's job.
#include "App.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <ctime>
#include <sstream>
#include <string_view>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

// The lines of each event of a file's text, by name
std::map<std::string, std::string> eventBlocks(const std::string& text) {
    std::map<std::string, std::string> out;
    std::string* block = nullptr;
    size_t from = 0;
    while (from < text.size()) {
        const size_t end = std::min(text.find('\n', from), text.size());
        const std::string_view line(text.data() + from, end - from);
        from = end + 1;
        if (line.rfind("event ", 0) == 0) block = &out[std::string(line.substr(6))];
        else if (line.empty()) block = nullptr;
        else if (block) block->append(line).push_back('\n');
    }
    return out;
}

std::vector<std::pair<std::string, std::string>> settings(const std::string& text) { // name, value of each line after the first
    std::vector<std::pair<std::string, std::string>> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line[0] == '@' || line[0] == '#' || line.rfind("event ", 0) == 0) continue;
        const size_t space = line.find(' ');
        out.emplace_back(line.substr(0, space), space == std::string::npos ? std::string() : line.substr(space + 1));
    }
    return out;
}

std::string cut(const std::string& text) {
    constexpr size_t kLongest = 28;
    if (text.size() <= kLongest) return text;
    size_t end = kLongest;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end; // not inside of a letter
    return text.substr(0, end) + "...";
}

// "volume 0.8 → 0.6": the first setting that changed. count: how many lines did
std::string changeText(const std::string& before, const std::string& after, int& count) {
    auto a = settings(before), b = settings(after);
    const auto drop = [](auto& from, const auto& those) {
        auto left = those;
        std::erase_if(from, [&](const auto& line) {
            const auto at = std::find(left.begin(), left.end(), line);
            if (at == left.end()) return false;
            left.erase(at);
            return true;
        });
    };
    const auto all = a;
    drop(a, b);
    drop(b, all);
    count = static_cast<int>(std::max(a.size(), b.size()));
    constexpr const char* kArrow = " \xE2\x86\x92 ";
    if (!b.empty()) {
        const auto was = std::find_if(a.begin(), a.end(), [&](const auto& l) { return l.first == b.front().first; });
        return b.front().first + " " + (was == a.end() ? std::string() : cut(was->second) + kArrow) + cut(b.front().second);
    }
    if (!a.empty()) return trf("%s back to the usual", (a.front().first + " " + cut(a.front().second)).c_str());
    return tr("order"); // the same lines in another order
}

std::string clockText() {
    const std::time_t now = std::time(nullptr);
    char text[16] = {};
    if (const std::tm* t = std::localtime(&now)) std::strftime(text, sizeof(text), "%H:%M:%S", t);
    return text;
}

} // namespace

// ---------------------------------------------------------------- What each event was

// After an edit, before and after it: the text of the file
void App::keepVersions(const std::string& before, const std::string& after) {
    const auto was = eventBlocks(before), is = eventBlocks(after);
    for (const EventDef& e : m_file.events) {
        const auto now = is.find(e.name), old = was.find(e.name);
        if (now != is.end() && old == was.end()) m_versions.created(e.name);
        if (now == is.end() || old == was.end() || now->second == old->second) continue;
        const auto last = std::find_if(m_lastEvents.begin(), m_lastEvents.end(), [&](const EventDef& o) { return o.name == e.name; });
        if (last == m_lastEvents.end()) continue;
        const std::string text = textOf(e), first = textOf(*last);
        Version v{.event = e, .time = clockText(), .text = text, .summary = {}};
        v.summary = changeText(first, text, v.changes);
        m_versions.add(e.name, {.event = *last, .time = {}, .text = first, .summary = {}}, std::move(v)); // before it: how it was at first
    }
    m_versions.commit(before, after);
}

// ---------------------------------------------------------------- A against B

bool App::showsA() const {
    return m_compare && m_compare->showA && eventSelected() && !presetShown() && comparing(m_file.events[static_cast<size_t>(m_selected)]);
}

void App::startCompare() {
    if (!eventSelected() || presetShown()) return;
    const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    m_compare = VersionPair{e.name, e, false};
}

void App::switchCompare() {
    if (m_compare) m_compare->showA = !m_compare->showA;
}

void App::endCompare(bool keepA) {
    if (!m_compare) return;
    if (keepA)
        for (EventDef& e : m_file.events)
            if (e.name == m_compare->event) {
                const std::string name = e.name;
                e = m_compare->a;
                e.name = name;
            }
    m_compare.reset();
}

// At the end of the name's row
void App::drawVersionButtons(const EventDef& e) {
    ImGui::SameLine();
    ImGui::BeginDisabled(!m_versions.of(e.name));
    if (iconButton(kIconHistory, tr("Versions"), false, tr("What this event was since the tool was opened"))) ImGui::OpenPopup("##versions");
    ImGui::EndDisabled();
    drawVersions();
    ImGui::SameLine();
    const bool on = comparing(e);
    if (iconButton(kIconCompare, tr("Compare"), false, tr("Keeps the event as it is now as A. Your edits go on in B, and you hear either one."), on)) {
        if (on) endCompare(false);
        else startCompare();
    }
}

void App::drawCompareBar() {
    if (!m_compare || !eventSelected() || !comparing(m_file.events[static_cast<size_t>(m_selected)])) return;
    const std::string key = m_shell.commands.shortcutOf("Switch between A and B");
    form::label(tr("Hear"), trf("A is how the event was, B has your edits. Saving always writes B. Key: %s", key.c_str()).c_str());
    const auto side = [&](const char* name, bool a) {
        const bool on = m_compare->showA == a;
        if (on) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(name, ImVec2(ImGui::GetFrameHeight() * 1.6f, 0.0f))) m_compare->showA = a;
        if (on) ImGui::PopStyleColor();
    };
    side("A", true);
    ImGui::SameLine(0.0f, 2.0f * form::dpi());
    side("B", false);
    ImGui::SameLine();
    const auto button = [](const char* text) {
        form::sameLineIfFits(ImGui::CalcTextSize(text).x + ImGui::GetStyle().FramePadding.x * 2.0f);
        return ImGui::Button(text);
    };
    const bool keepA = button(tr("Keep A"));
    ImGui::SetItemTooltip("%s", tr("Your edits since then go. Undo brings them back."));
    const bool keepB = button(tr("Keep B"));
    if (keepA || keepB) m_after = [this, keepA] { endCompare(keepA); };
}

void App::drawVersions() {
    if (!ImGui::BeginPopup("##versions")) {
        return;
    }
    const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    const Versions::List* const list = m_versions.of(e.name);
    if (!list) {
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return;
    }
    const std::string now = textOf(e);
    ImGui::TextDisabled("%s", tr("A click plays that version"));
    const float d = form::dpi();
    const auto row = [&](const EventDef& version, const std::string& text, const char* time, const std::string& what, int id) {
        ImGui::PushID(id);
        const bool current = text == now, shown = m_trial && textOf(*m_trial) == text;
        const float back = ImGui::CalcTextSize(tr("Go back to this")).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ImGui::AlignTextToFramePadding();
        if (ImGui::Selectable("##version", shown, ImGuiSelectableFlags_NoAutoClosePopups | ImGuiSelectableFlags_AllowOverlap, ImVec2(420.0f * d, ImGui::GetFrameHeight()))) {
            m_trial = version;
            m_trial->name = e.name;
            applyToMixer();
            playEvent(0.0);
        }
        ImGui::SameLine(6.0f * d);
        ImGui::TextDisabled("%s", time);
        ImGui::SameLine(76.0f * d);
        form::fitText(what.c_str(), (420.0f - 76.0f - 16.0f) * d - back);
        ImGui::SameLine(420.0f * d - back);
        if (current) ImGui::TextDisabled("%s", tr("now"));
        else if (ImGui::SmallButton(tr("Go back to this"))) {
            m_after = [this, version] {
                EventDef& event = m_file.events[static_cast<size_t>(m_selected)];
                const std::string name = event.name;
                event = version;
                event.name = name;
            };
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopID();
    };
    ImGui::BeginChild("##list", ImVec2(430.0f * d, std::min(static_cast<float>(list->size() + 1) * (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.y) + 12.0f * d, 360.0f * d)));
    const auto saved = std::find_if(m_savedEvents.begin(), m_savedEvents.end(), [&](const EventDef& o) { return o.name == e.name; });
    const bool savedIsFirst = saved != m_savedEvents.end() && list->front().summary.empty() && list->front().text == textOf(*saved);
    for (int i = static_cast<int>(list->size()) - 1; i >= 0; --i) {
        const Version& v = (*list)[static_cast<size_t>(i)];
        const std::string what = v.summary.empty() ? std::string(savedIsFirst ? tr("As saved") : tr("At first")) : v.changes > 1 ? v.summary + " " + trf("and %d more", v.changes - 1) : v.summary;
        row(v.event, v.text, v.time.c_str(), what, i);
    }
    if (saved != m_savedEvents.end() && !savedIsFirst) row(*saved, textOf(*saved), "", tr("As saved"), -1);
    ImGui::EndChild();
    ImGui::EndPopup();
}

} // namespace mkaudio::tool
