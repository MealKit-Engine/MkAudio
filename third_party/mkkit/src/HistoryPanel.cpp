#include "mkkit/HistoryPanel.h"

#include "mkkit/Controls.h"
#include "mkkit/Dock.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"

#include <imgui.h>
#include <imgui_internal.h> // DockId of a window by name

namespace mkkit {

int historyList(const std::vector<std::string>& names, std::size_t done) {
    if (names.empty()) {
        emptyState(kitText(trn("No changes yet. Each one is listed here, and a click goes back to it.")));
        return 0;
    }
    int steps = 0;
    // A new or undone step scrolls the list to where the document is
    ImGuiStorage& store = *ImGui::GetStateStorage();
    const ImGuiID shown = ImGui::GetID("##history");
    const int now = static_cast<int>(done), key = now * 4096 + static_cast<int>(names.size());
    const bool moved = store.GetInt(shown, -1) != key;
    store.SetInt(shown, key);
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(names.size()) + 1);
    if (moved) clipper.IncludeItemByIndex(now);
    while (clipper.Step())
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ImGui::PushID(i);
            const std::string& name = i == 0 ? std::string(kitText(trn("Start"))) : names[static_cast<std::size_t>(i - 1)];
            if (i > now) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable("##step", i == now)) steps = i - now;
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float room = ImGui::GetContentRegionAvail().x;
            if (ImGui::CalcTextSize(name.c_str()).x > room) ImGui::SetItemTooltip("%s", name.c_str());
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->PushClipRect(min, max, true);
            draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(min.x + ImGui::GetStyle().ItemSpacing.x * 0.5f, (min.y + max.y - ImGui::GetTextLineHeight()) * 0.5f),
                          ImGui::GetColorU32(ImGuiCol_Text), name.c_str());
            draw->PopClipRect();
            if (i > now) ImGui::PopStyleColor();
            if (moved && i == now) ImGui::SetScrollHereY();
            ImGui::PopID();
        }
    return steps;
}

int historyPanel(DockArea& dock, const char* beside, std::size_t done, const std::function<std::vector<std::string>()>& names) {
    bool* open = dock.panel("History");
    if (!open) return 0;
    if (const ImGuiWindow* other = ImGui::FindWindowByName((std::string("###") + beside).c_str()); other && other->DockId != 0)
        ImGui::SetNextWindowDockID(other->DockId, ImGuiCond_FirstUseEver);
    int steps = 0;
    if (ImGui::Begin(panelTitle(nullptr, kitText(trn("History")), "History").c_str(), open, ImGuiWindowFlags_NoFocusOnAppearing)) steps = historyList(names(), done);
    ImGui::End();
    return steps;
}

} // namespace mkkit
