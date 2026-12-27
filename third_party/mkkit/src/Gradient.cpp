#include "mkkit/Gradient.h"

#include "mkkit/Form.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <algorithm>
#include <cmath>

namespace mkkit {
namespace form = mktool::form;

PointEdit gradientBar(const char* id, std::span<const GradientStop> stops, const std::function<ImU32(float)>& sample, PointPick& picked, const GradientOptions& options) {
    PointEdit edit;
    const float dpi = form::dpi(), pad = 8.0f * dpi, bar = 24.0f * dpi, handle = 6.0f * dpi;
    const ImVec2 a = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 4.0f * pad), bar + handle * 2.0f + 4.0f * dpi);
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImGui::SetItemTooltip("%s", kitText(trn("Double-click to add a point, drag to move it, right-click to remove it.")));
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const float w = size.x - 2.0f * pad, x0 = a.x + pad;
    const float mouse = ImGui::GetIO().MousePos.x, at = std::clamp((mouse - x0) / w, 0.0f, 1.0f);
    const int count = static_cast<int>(stops.size());
    int over = -1;
    if (hovered) {
        float nearest = 9.0f * dpi;
        for (int i = 0; i < count; ++i)
            if (const float d = std::fabs(x0 + w * stops[static_cast<std::size_t>(i)].at - mouse); d < nearest) nearest = d, over = i;
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) picked = {options.line, over};
    const bool mine = picked.line == options.line && picked.point >= 0 && picked.point < count;
    if (hovered && over < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        edit = {PointEdit::Action::Add, options.line, -1, at, 0.0f};
    } else if (over >= 0 && count > std::max(options.least, 1) && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        edit = {PointEdit::Action::Remove, options.line, over, 0.0f, 0.0f};
        picked.point = over = -1;
    } else if (held && mine && count > 1 && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        edit = {PointEdit::Action::Move, options.line, picked.point, at, 0.0f};
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float cell = bar * 0.5f; // a checkerboard behind it shows the alpha
    for (int i = 0; static_cast<float>(i) * cell < w; ++i)
        for (int j = 0; j < 2; ++j)
            draw->AddRectFilled(ImVec2(x0 + static_cast<float>(i) * cell, a.y + static_cast<float>(j) * cell),
                                ImVec2(std::min(x0 + static_cast<float>(i + 1) * cell, x0 + w), a.y + static_cast<float>(j + 1) * cell),
                                ((i + j) & 1) ? IM_COL32(110, 110, 110, 255) : IM_COL32(70, 70, 70, 255));
    const int steps = std::clamp(static_cast<int>(w / (4.0f * dpi)), 16, 200);
    for (int i = 0; i < steps; ++i) {
        const float t0 = static_cast<float>(i) / static_cast<float>(steps), t1 = static_cast<float>(i + 1) / static_cast<float>(steps);
        const ImU32 c0 = sample(t0), c1 = sample(t1);
        draw->AddRectFilledMultiColor(ImVec2(x0 + w * t0, a.y), ImVec2(x0 + w * t1, a.y + bar), c0, c1, c1, c0);
    }
    for (int i = 0; i < count; ++i) {
        const GradientStop& stop = stops[static_cast<std::size_t>(i)];
        const bool isPicked = picked == PointPick{options.line, i};
        const ImVec2 c(x0 + w * stop.at, a.y + bar + 3.0f * dpi + handle), lo(c.x - handle, c.y - handle), hi(c.x + handle, c.y + handle);
        draw->AddRectFilled(lo, hi, stop.color | IM_COL32_A_MASK, 3.0f * dpi);
        draw->AddRect(lo, hi, ImGui::GetColorU32(isPicked ? accent() : i == over ? gray(12) : gray(9)), 3.0f * dpi, 0, (isPicked ? 2.0f : 1.0f) * dpi);
    }
    if (over >= 0) {
        const float share = stops[static_cast<std::size_t>(over)].at;
        ImGui::SetTooltip("%s", (options.text ? options.text(share) : format("%.0f%%", static_cast<double>(share * 100.0f))).c_str());
    }
    return edit;
}

} // namespace mkkit
