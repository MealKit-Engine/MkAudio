#include "mkkit/StatusBar.h"

#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <imgui_internal.h> // BeginViewportSideBar

#include <algorithm>

namespace mkkit {
namespace {

float itemWidth(const StatusItem& item) {
    return ImGui::CalcTextSize(item.text.c_str()).x + (item.click ? ImGui::GetStyle().FramePadding.x * 2.0f : 0.0f);
}

void drawItem(const StatusItem& item) {
    ImGui::PushStyleColor(ImGuiCol_Text, item.color.w > 0.0f ? item.color : gray(11));
    if (item.click) {
        if (ImGui::SmallButton(item.text.c_str())) item.click();
    } else {
        ImGui::TextUnformatted(item.text.c_str());
    }
    ImGui::PopStyleColor();
    if (!item.tooltip.empty()) ImGui::SetItemTooltip("%s", item.tooltip.c_str());
}

} // namespace

void statusBar(const std::vector<StatusItem>& left, const std::vector<StatusItem>& right) {
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##StatusBar", ImGui::GetMainViewport(), ImGuiDir_Down, ImGui::GetFrameHeight(), flags)) {
        if (ImGui::BeginMenuBar()) {
            const float gap = ImGui::GetFontSize();
            float rightWidth = 0.0f;
            for (const StatusItem& item : right)
                if (!item.text.empty()) rightWidth += itemWidth(item) + gap;
            const float rightX = std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - rightWidth + gap);
            // The left side is cut before the right one in a narrow window
            const ImVec2 window = ImGui::GetWindowPos();
            ImGui::PushClipRect(window, ImVec2(window.x + (rightWidth > 0.0f ? rightX - gap * 0.5f : ImGui::GetWindowWidth()), window.y + ImGui::GetWindowHeight()), true);
            int id = 0;
            for (const StatusItem& item : left) {
                if (item.text.empty()) continue;
                ImGui::PushID(id++);
                drawItem(item);
                ImGui::PopID();
                ImGui::Dummy(ImVec2(std::max(0.0f, gap - ImGui::GetStyle().ItemSpacing.x * 2.0f), 0.0f));
            }
            ImGui::PopClipRect();
            float x = rightX;
            for (const StatusItem& item : right) {
                if (item.text.empty()) continue;
                ImGui::SetCursorPosX(x);
                x += itemWidth(item) + gap;
                ImGui::PushID(id++);
                drawItem(item);
                ImGui::PopID();
            }
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
}

StatusItem unsavedStatus(int count, std::function<void()> click) {
    if (count <= 0) return {};
    return {.text = format(kitText(trn("%d unsaved")), count), .tooltip = kitText(trn("Save all")), .click = std::move(click)};
}

StatusItem problemsStatus(int count, std::function<void()> click) {
    if (count <= 0) return {};
    return {.text = format(kitText(trn("%d problem(s)")), count), .color = warning(), .click = std::move(click)};
}

} // namespace mkkit
