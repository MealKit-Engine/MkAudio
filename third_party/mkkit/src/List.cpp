#include "mkkit/List.h"

#include "mkkit/Controls.h"
#include "mkkit/Fonts.h"
#include "mkkit/Style.h"

#include <imgui_internal.h> // RenderTextEllipsis

#include <algorithm>
#include <cmath>

namespace mkkit {

void rowText(ImDrawList& draw, ImVec2 min, ImVec2 max, const RowText& text) {
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    if (max.x <= min.x) return;
    const auto line = [&](const std::string& s, float y, float reserve) {
        ImGui::RenderTextEllipsis(&draw, ImVec2(min.x, y), ImVec2(max.x - reserve, y + ImGui::GetTextLineHeight()), max.x - reserve, s.c_str(),
                                  s.c_str() + s.size(), nullptr);
        return std::min(ImGui::CalcTextSize(s.c_str()).x, max.x - reserve - min.x);
    };
    const float middle = std::floor((min.y + max.y) * 0.5f);
    {
        FontScope font(text.large ? tokens::kBodyLarge : tokens::kBody, text.large);
        const float height = ImGui::GetTextLineHeight();
        const float y = text.detail.empty() ? middle - height * 0.5f : middle - height - (text.large ? 2.0f * dpi : 0.0f);
        const float dot = 3.0f * dpi, gap = 7.0f * dpi;
        ImGui::PushStyleColor(ImGuiCol_Text, text.dim ? gray(11) : gray(12));
        const float width = line(text.name, y, text.unsaved ? gap + dot * 2.0f : 0.0f);
        ImGui::PopStyleColor();
        if (text.unsaved) draw.AddCircleFilled(ImVec2(min.x + width + gap + dot, y + height * 0.5f), dot, ImGui::GetColorU32(warning()));
    }
    if (text.detail.empty()) return;
    FontScope font(text.large ? tokens::kBody : tokens::kCaption);
    ImGui::PushStyleColor(ImGuiCol_Text, gray(11));
    line(text.detail, middle + (text.large ? 4.0f : 1.0f) * dpi, 0.0f);
    ImGui::PopStyleColor();
}

ListRowResult listRow(const ListRow& row) {
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const float height = std::floor((row.large ? 60.0f : row.detail.empty() ? 30.0f : 44.0f) * dpi * std::max(1.0f, textScale()));
    const float picture = std::floor((row.large ? 44.0f : row.detail.empty() ? 20.0f : 32.0f) * dpi);
    const float pad = std::floor((row.large ? 14.0f : 8.0f) * dpi);
    const float width = row.width > 0.0f ? row.width : ImGui::GetContentRegionAvail().x;
    ListRowResult result;
    ImGui::PushID(row.id);
    result.clicked = ImGui::Selectable("##row", row.selected, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_AllowOverlap, ImVec2(width, height));
    result.opened = result.clicked && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
    ImGui::PopID();
    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    if (!ImGui::IsItemVisible()) return result;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    // A child window without padding clips the part of the row left of it: keep the bar inside
    if (row.selected) selectionBar(ImVec2(std::max(min.x, draw.GetClipRectMin().x), min.y), max);
    const float middle = std::floor((min.y + max.y) * 0.5f);
    float left = min.x + pad, right = max.x - pad;
    if (row.picture) {
        row.picture(draw, ImVec2(left, middle - std::floor(picture * 0.5f)), picture);
        left += picture + pad;
    }
    if (!row.state.empty()) {
        FontScope font(row.large ? tokens::kBody : tokens::kCaption);
        const ImVec2 size = ImGui::CalcTextSize(row.state.c_str());
        // A narrow list keeps the name readable: the state gives way first (it is in the tooltip too)
        if (right - size.x - left > 80.0f * dpi) {
            right -= size.x;
            draw.AddText(ImVec2(right, middle - size.y * 0.5f), ImGui::GetColorU32(row.stateColor.w > 0.0f ? row.stateColor : gray(11)), row.state.c_str());
            right -= pad;
        }
    }
    rowText(draw, ImVec2(left, min.y), ImVec2(right, max.y), {.name = row.name, .detail = row.detail, .large = row.large, .unsaved = row.unsaved});
    if (row.tooltip && *row.tooltip) ImGui::SetItemTooltip("%s", row.tooltip);
    return result;
}

} // namespace mkkit
