#include "mkkit/Curve.h"

#include "mkkit/Form.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>

namespace mkkit {
namespace form = mktool::form;

CurveRange curveRange(std::span<const CurveLine> lines) {
    CurveRange r{0.0f, 0.0f};
    for (const CurveLine& line : lines)
        for (const CurvePoint& p : line.points) r.lo = std::min(r.lo, p.value), r.hi = std::max(r.hi, p.value);
    const float room = std::max((r.hi - r.lo) * 0.25f, 0.01f);
    return {r.lo < 0.0f ? r.lo - room : 0.0f, r.hi + room};
}

PointEdit curveEditor(const char* id, std::span<const CurveLine> lines, PointPick& picked, const CurveOptions& options) {
    PointEdit edit;
    if (lines.empty()) return edit;
    const float dpi = form::dpi(), pad = 8.0f * dpi, reach = 9.0f * dpi;
    const ImVec2 a = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 4.0f * pad), options.height * dpi);
    ImGui::InvisibleButton(id, size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    ImGui::SetItemTooltip("%s", kitText(trn("Double-click to add a point, drag to move it, right-click to remove it."))); // on a point, its value (below)
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);

    // The range holds still while a point is dragged; a drag past the edge makes room when it is let go
    ImGuiStorage& store = *ImGui::GetStateStorage();
    const ImGuiID loId = ImGui::GetID((std::string(id) + "lo").c_str()), hiId = ImGui::GetID((std::string(id) + "hi").c_str());
    CurveRange range = curveRange(lines);
    if (held && !ImGui::IsItemActivated()) range = {store.GetFloat(loId, range.lo), store.GetFloat(hiId, range.hi)};
    store.SetFloat(loId, range.lo), store.SetFloat(hiId, range.hi);

    const float w = size.x - 2.0f * pad, h = size.y - 2.0f * pad;
    const auto place = [&](float at, float value) { return ImVec2(a.x + pad + w * at, a.y + pad + h * (1.0f - (value - range.lo) / (range.hi - range.lo))); };
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float at = std::clamp((mouse.x - a.x - pad) / w, 0.0f, 1.0f);
    float value = roundedPoint(range.lo + (1.0f - (mouse.y - a.y - pad) / h) * (range.hi - range.lo));
    if (options.positive) value = std::max(value, 0.0f);

    const auto exists = [&](const PointPick& p) {
        return p.point >= 0 && p.line >= 0 && p.line < static_cast<int>(lines.size()) && p.point < static_cast<int>(lines[static_cast<std::size_t>(p.line)].points.size());
    };
    PointPick over;
    if (hovered && (!held || ImGui::IsItemActivated())) {
        float nearest = reach;
        for (int line = 0; line < static_cast<int>(lines.size()); ++line)
            for (int i = 0; i < static_cast<int>(lines[static_cast<std::size_t>(line)].points.size()); ++i) {
                const CurvePoint& point = lines[static_cast<std::size_t>(line)].points[static_cast<std::size_t>(i)];
                const ImVec2 p = place(point.at, point.value);
                if (const float d = std::hypot(p.x - mouse.x, p.y - mouse.y); d < nearest) nearest = d, over = {line, i};
            }
    }
    if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        picked.point = over.point;
        if (over.point >= 0) picked.line = over.line;
    }
    if (hovered && over.point < 0 && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        std::size_t nearer = 0;
        for (std::size_t i = 1; i < lines.size(); ++i)
            if (std::fabs(lines[i].sample(at) - value) < std::fabs(lines[nearer].sample(at) - value)) nearer = i;
        edit = {PointEdit::Action::Add, static_cast<int>(nearer), -1, at, value};
    } else if (over.point >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && lines[static_cast<std::size_t>(over.line)].points.size() > 1) {
        edit = {PointEdit::Action::Remove, over.line, over.point, 0.0f, 0.0f};
        picked.point = -1;
    } else if (held && exists(picked) && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        const std::span<const CurvePoint> points = lines[static_cast<std::size_t>(picked.line)].points;
        edit = {PointEdit::Action::Move, picked.line, picked.point, points.size() > 1 ? at : points[0].at, value};
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 b(a.x + size.x, a.y + size.y);
    draw->AddRectFilled(a, b, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    draw->PushClipRect(a, b, true);
    const ImU32 gridColor = ImGui::GetColorU32(gray(6)), lineColor = ImGui::GetColorU32(accent());
    for (int i = 0; i <= 4; ++i) {
        const float x = a.x + pad + w * static_cast<float>(i) / 4.0f;
        draw->AddLine(ImVec2(x, a.y + pad), ImVec2(x, a.y + pad + h), gridColor);
    }
    draw->AddLine(place(0.0f, 0.0f), place(1.0f, 0.0f), gridColor);
    const int steps = std::clamp(static_cast<int>(w / (3.0f * dpi)), 16, 256);
    const auto share = [&](int i) { return static_cast<float>(i) / static_cast<float>(steps); };
    if (lines.size() == 2) { // the area between; without soft edges, which would show between the strips
        const ImDrawListFlags flags = draw->Flags;
        draw->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        ImVec4 area = accent();
        area.w = 0.18f;
        for (int i = 0; i < steps; ++i) {
            const float t0 = share(i), t1 = share(i + 1);
            draw->AddQuadFilled(place(t0, lines[0].sample(t0)), place(t1, lines[0].sample(t1)), place(t1, lines[1].sample(t1)), place(t0, lines[1].sample(t0)), ImGui::GetColorU32(area));
        }
        draw->Flags = flags;
    }
    for (int line = 0; line < static_cast<int>(lines.size()); ++line) {
        const CurveLine& l = lines[static_cast<std::size_t>(line)];
        for (int i = 0; i < steps; ++i) draw->AddLine(place(share(i), l.sample(share(i))), place(share(i + 1), l.sample(share(i + 1))), lineColor, 2.0f * dpi);
        for (int i = 0; i < static_cast<int>(l.points.size()); ++i) {
            const ImVec2 p = place(l.points[static_cast<std::size_t>(i)].at, l.points[static_cast<std::size_t>(i)].value);
            const bool isOver = over == PointPick{line, i}, isPicked = picked == PointPick{line, i};
            const float radius = (isOver ? 6.0f : 4.5f) * dpi;
            draw->AddCircleFilled(p, radius, isPicked ? lineColor : ImGui::GetColorU32(ImGuiCol_FrameBg));
            draw->AddCircle(p, radius, isPicked ? ImGui::GetColorU32(ImGuiCol_Text) : lineColor, 0, 1.5f * dpi);
        }
    }
    draw->PopClipRect();
    const PointPick shown = over.point >= 0 ? over : picked;
    if ((over.point >= 0 || held) && exists(shown)) {
        const CurvePoint& p = lines[static_cast<std::size_t>(shown.line)].points[static_cast<std::size_t>(shown.point)];
        ImGui::SetTooltip("%s", (options.text ? options.text(p) : format("%.0f%%: %.3g", static_cast<double>(p.at * 100.0f), static_cast<double>(p.value))).c_str());
    }
    return edit;
}

} // namespace mkkit
