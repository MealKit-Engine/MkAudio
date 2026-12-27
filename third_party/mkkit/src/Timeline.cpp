#include "mkkit/Timeline.h"

#include "mkkit/Form.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <algorithm>
#include <cmath>

namespace mkkit {
namespace form = mktool::form;

float timeStep(float seconds, float width, float least) {
    float step = 0.05f;
    for (const float next : {0.05f, 0.1f, 0.25f, 0.5f, 1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 30.0f, 60.0f, 120.0f, 300.0f, 600.0f})
        if (step = next; next / seconds * width >= least) break;
    return step;
}

float TimeArea::mouseTime() const { return std::max(timeAt(ImGui::GetIO().MousePos.x), 0.0f); }

float TimeArea::mouseTime(float snap) const {
    const float time = mouseTime();
    const bool snaps = snap > 0.0f && !ImGui::GetIO().KeyCtrl;
    return std::round((snaps ? std::round(time / snap) * snap : time) * 1000.0f) / 1000.0f;
}

bool TimeArea::ruler(const char* id, float y, float height, float gridTo, const char* tooltip) const {
    const float dpi = form::dpi(), pad = 10.0f * dpi; // the ends are easier to hit with some room beside them
    ImGui::SetCursorScreenPos(ImVec2(m_left - pad, y));
    ImGui::InvisibleButton(id, ImVec2(m_width + pad * 2.0f, height));
    if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
    const bool held = ImGui::IsItemActive();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImU32 line = ImGui::GetColorU32(gridTo > 0.0f ? gray(6) : gray(11)), text = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const float every = timeStep(m_seconds, m_width, 56.0f * dpi);
    for (int i = 0; static_cast<float>(i) * every <= m_seconds + 1e-4f; ++i) {
        const float time = static_cast<float>(i) * every, x = xOf(time);
        draw.AddLine(ImVec2(x, y + height * 0.6f), ImVec2(x, gridTo > 0.0f ? gridTo : y + height), line, std::max(dpi, 1.0f));
        draw.AddText(ImVec2(x + 4.0f * dpi, y), text, format(kitText(trn("%g s")), static_cast<double>(time)).c_str());
    }
    return held;
}

TimeArea::Grip TimeArea::grip(const char* id, float x0, float x1, float top, float bottom, const char* tooltip, ImGuiMouseCursor cursor) const {
    ImGui::SetCursorScreenPos(ImVec2(x0, top));
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton(id, ImVec2(std::max(x1 - x0, 1.0f), std::max(bottom - top, 1.0f)));
    const Grip g{ImGui::IsItemActivated(), ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 1.0f), ImGui::IsItemHovered()};
    if (g.hovered || ImGui::IsItemActive()) ImGui::SetMouseCursor(cursor);
    if (tooltip) ImGui::SetItemTooltip("%s", tooltip);
    return g;
}

void TimeArea::playhead(float time, float top, float bottom, ImU32 color) const {
    const float x = xOf(std::clamp(time, 0.0f, m_seconds));
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x, top), ImVec2(x, bottom), color, 1.5f * form::dpi());
}

void keyMark(ImDrawList& draw, ImVec2 c, float half, ImU32 fill, ImU32 ring) {
    draw.AddQuadFilled(ImVec2(c.x, c.y - half), ImVec2(c.x + half, c.y), ImVec2(c.x, c.y + half), ImVec2(c.x - half, c.y), fill);
    if (!ring) return;
    const float outer = half + 2.0f * form::dpi();
    draw.AddQuad(ImVec2(c.x, c.y - outer), ImVec2(c.x + outer, c.y), ImVec2(c.x, c.y + outer), ImVec2(c.x - outer, c.y), ring, 1.5f * form::dpi());
}

} // namespace mkkit
