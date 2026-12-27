#include "mkkit/Palette.h"

#include "mkkit/Controls.h"
#include "mkkit/Crash.h"
#include "mkkit/FuzzyMatch.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"

#include <algorithm>
#include <cstdio>

namespace mkkit {

void Palette::open(const std::string& query) {
    m_open = true;
    m_initial = query;
}

void Palette::draw(Commands& commands, const char* hint, const Source& source) {
    if (m_open && ImGui::GetFrameCount() > 2) { // windows appearing on the first frame take focus and close the popup
        ImGui::OpenPopup("##palette");
        m_open = false;
        std::snprintf(m_search, sizeof(m_search), "%s", m_initial.c_str());
        m_initial.clear();
        m_cursor = 0;
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + 60.0f * dpi), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(std::min(ImGui::GetFontSize() * 34.0f, vp->WorkSize.x - 32.0f * dpi), 0.0f));
    m_showing = ImGui::BeginPopup("##palette");
    if (!m_showing) return;

    struct Item {
        std::string label;
        std::string hint;
        std::function<void()> run;
        int score = 0;
    };
    std::vector<Item> items;
    const char* q = m_search;
    const Add add = [&](std::string label, std::string itemHint, std::function<void()> run, int score) {
        if (score >= 0) items.push_back({std::move(label), std::move(itemHint), std::move(run), score});
    };
    for (const Command& c : commands.all()) {
        if ((c.flags & kNotInPalette) || !Commands::enabled(c)) continue;
        const char* shown = commands.label(c.name);
        add(shown, Commands::chordText(c.chord), c.run, std::max(fuzzyScore(shown, q), fuzzyScore(c.name, q)));
    }
    if (source) source(q, add);
    // Best match first; with nothing typed, recently run items first
    if (!q[0])
        for (Item& it : items) {
            const auto recent = std::find(m_recent.begin(), m_recent.end(), it.label);
            if (recent != m_recent.end()) it.score = 1000 - static_cast<int>(recent - m_recent.begin());
        }
    std::stable_sort(items.begin(), items.end(), [](const Item& a, const Item& b) { return a.score > b.score; });
    if (q[0] && !items.empty()) { // scattered letters only count when nothing matches better
        const int keep = items.front().score / 2;
        std::erase_if(items, [keep](const Item& it) { return it.score < keep; });
    }
    if (items.size() > 200) items.erase(items.begin() + 200, items.end());

    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputTextWithHint("##q", hint ? hint : kitText(trn("Type a command or name")), m_search, sizeof(m_search))) m_cursor = 0;
    const bool moved = ImGui::IsKeyPressed(ImGuiKey_DownArrow) || ImGui::IsKeyPressed(ImGuiKey_UpArrow);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) ++m_cursor;
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) --m_cursor;
    m_cursor = std::clamp(m_cursor, 0, std::max(0, static_cast<int>(items.size()) - 1));
    const Item* chosen = nullptr;
    if (confirmPressed() && !items.empty()) chosen = &items[static_cast<size_t>(m_cursor)];

    const float rowH = ImGui::GetTextLineHeightWithSpacing();
    if (ImGui::BeginChild("##items", ImVec2(0, rowH * std::min(12.0f, std::max(1.0f, static_cast<float>(items.size()))) + 4.0f))) {
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            const Item& it = items[static_cast<size_t>(i)];
            ImGui::PushID(i);
            if (ImGui::Selectable(it.label.c_str(), i == m_cursor)) chosen = &it;
            if (i == m_cursor && moved) ImGui::SetScrollHereY();
            if (!it.hint.empty()) {
                ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(it.hint.c_str()).x);
                ImGui::TextDisabled("%s", it.hint.c_str());
            }
            ImGui::PopID();
        }
        if (items.empty()) ImGui::TextDisabled("%s", kitText(trn("Nothing found")));
    }
    ImGui::EndChild();
    if (chosen) {
        const std::function<void()> run = chosen->run;
        const std::string label = chosen->label;
        std::erase(m_recent, label);
        m_recent.insert(m_recent.begin(), label);
        if (m_recent.size() > 8) m_recent.pop_back();
        if (onRecent) onRecent();
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        m_showing = false;
        crashLog(label);
        run();
        return;
    }
    if (cancelPressed()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

} // namespace mkkit
