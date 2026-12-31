#include "CurveEditor.h"
#include "Strings.h"

#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

std::string number(float v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.4g", static_cast<double>(v));
    return text;
}

} // namespace

float rounded(float v, float range) {
    if (!(range > 0.0f)) return v;
    const double step = std::pow(10.0, std::floor(std::log10(static_cast<double>(range))) - 3.0);
    return static_cast<float>(std::round(static_cast<double>(v) / step) * step);
}

const char* shapeText(CurveShape shape) {
    switch (shape) {
    case CurveShape::Linear: return tr("straight");
    case CurveShape::Hold: return tr("hold, then jump");
    case CurveShape::Smooth: return tr("smooth");
    case CurveShape::In: return tr("slow start");
    case CurveShape::Out: return tr("slow end");
    case CurveShape::Exp: return tr("even in ratios");
    }
    return "";
}

bool curveEditor(const char* id, std::vector<CurvePoint>& points, const CurveView& view) {
    const float dpi = form::dpi(), pad = 8.0f * dpi;
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, pad * 3.0f), std::floor(80.0f * dpi));
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + size.x, p0.y + size.y);
    float xMin = view.xMin, xMax = view.xMax, yMin = view.yMin, yMax = view.yMax;
    ImGui::PushID(id);
    // While a point is dragged the graph keeps its scale, else a point pulled over the edge would run away
    ImGuiStorage& store = *ImGui::GetStateStorage();
    const ImGuiID keys[] = {ImGui::GetID("x0"), ImGui::GetID("x1"), ImGui::GetID("y0"), ImGui::GetID("y1")}, dragging = ImGui::GetID("drag");
    if (store.GetBool(dragging)) {
        xMin = store.GetFloat(keys[0]), xMax = store.GetFloat(keys[1]), yMin = store.GetFloat(keys[2]), yMax = store.GetFloat(keys[3]);
    } else {
        for (const CurvePoint& p : points) {
            xMin = std::min(xMin, p.x), xMax = std::max(xMax, p.x);
            yMin = std::min(yMin, p.y), yMax = std::max(yMax, p.y);
        }
        if (!(xMax > xMin)) xMax = xMin + 1.0f;
        if (!(yMax > yMin)) yMax = yMin + 1.0f;
        store.SetFloat(keys[0], xMin), store.SetFloat(keys[1], xMax), store.SetFloat(keys[2], yMin), store.SetFloat(keys[3], yMax);
    }
    const auto xOf = [&](float x) { return p0.x + pad + (std::clamp(x, xMin, xMax) - xMin) / (xMax - xMin) * (size.x - 2 * pad); };
    const auto xAt = [&](float px) { return xMin + std::clamp((px - p0.x - pad) / (size.x - 2 * pad), 0.0f, 1.0f) * (xMax - xMin); };
    const bool log = view.logFrom > 0.0f;
    const float octaves = log ? std::log(std::max(yMax, view.logFrom * 2.0f) / view.logFrom) : 1.0f;
    const auto yOf = [&](float y) {
        const float t = log ? (y <= view.logFrom ? 0.0f : std::log(y / view.logFrom) / octaves) : (y - yMin) / (yMax - yMin);
        return p1.y - pad - std::clamp(t, 0.0f, 1.0f) * (size.y - 2 * pad);
    };
    const auto yAt = [&](float py) {
        const float t = std::clamp((p1.y - pad - py) / (size.y - 2 * pad), 0.0f, 1.0f);
        if (!log) return rounded(yMin + t * (yMax - yMin), yMax - yMin);
        const float y = view.logFrom * std::exp(t * octaves);
        return t <= 0.0f ? yMin : std::min(rounded(y, y), yMax);
    };
    const auto valueText = [&](const CurvePoint& p) {
        char y[48];
        std::snprintf(y, sizeof(y), view.yFormat, static_cast<double>(p.y));
        return number(p.x) + ": " + (view.offAtZero && p.y <= 0.0f ? tr("off") : y);
    };

    bool changed = false;
    int menuFor = -1;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##graph", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    draw->AddRectFilled(p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * dpi);
    const ImU32 grid = ImGui::GetColorU32(mkkit::gray(6)); // drawn as the kit's curve editor is, so every tool's curves look alike
    for (int i = 0; i <= 4; ++i) {
        const float x = p0.x + pad + (size.x - 2 * pad) * static_cast<float>(i) / 4.0f;
        draw->AddLine(ImVec2(x, p0.y + pad), ImVec2(x, p1.y - pad), grid);
    }
    if (yMin <= 0.0f && yMax >= 0.0f && !log) draw->AddLine(ImVec2(p0.x + pad, yOf(0.0f)), ImVec2(p1.x - pad, yOf(0.0f)), grid);
    if (!std::isnan(view.at)) draw->AddLine(ImVec2(xOf(view.at), p0.y + 2), ImVec2(xOf(view.at), p1.y - 2), ImGui::GetColorU32(ImGuiCol_TextDisabled));
    // Drawn from the runtime's own curveValue, so every shape is what is heard
    const ImU32 color = ImGui::GetColorU32(mkkit::accent());
    const float width = size.x - 2 * pad, step = 2.0f * dpi;
    draw->PathClear();
    size_t next = 0;
    for (float px = 0.0f; !points.empty(); px += step) {
        const float x = xAt(p0.x + pad + std::min(px, width));
        const size_t before = next;
        for (; next < points.size() && (points[next].x <= x || px >= width); ++next) { // the corners
            if (next > 0 && points[next - 1].shape == CurveShape::Hold) draw->PathLineTo(ImVec2(xOf(points[next].x), yOf(points[next - 1].y)));
            draw->PathLineTo(ImVec2(xOf(points[next].x), yOf(points[next].y)));
        }
        if (next == before) draw->PathLineTo(ImVec2(p0.x + pad + std::min(px, width), yOf(curveValue(points, x))));
        if (px >= width) break;
    }
    draw->PathStroke(color, 0, 2.0f * dpi);

    const float hit = 7.0f * dpi;
    bool onPoint = false, anyActive = false;
    for (size_t i = 0; i < points.size(); ++i) {
        CurvePoint& p = points[i];
        ImGui::PushID(static_cast<int>(i));
        const ImVec2 c(xOf(p.x), yOf(p.y));
        ImGui::SetCursorScreenPos(ImVec2(c.x - hit, c.y - hit));
        ImGui::InvisibleButton("##point", ImVec2(hit * 2, hit * 2), ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const bool active = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left), over = ImGui::IsItemHovered();
        onPoint = onPoint || over || active;
        anyActive = anyActive || active;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) { // grabbed beside its middle, it doesn't jump
            store.SetFloat(ImGui::GetID("dx"), c.x - mouse.x);
            store.SetFloat(ImGui::GetID("dy"), c.y - mouse.y);
        }
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f * dpi)) {
            const CurvePoint old = p;
            p.y = yAt(mouse.y + store.GetFloat(ImGui::GetID("dy")));
            if (!view.endsOnly || (i > 0 && i + 1 < points.size())) {
                const float gap = (xMax - xMin) * 0.001f;
                const float lo = i > 0 ? points[i - 1].x + gap : xMin, hi = i + 1 < points.size() ? points[i + 1].x - gap : xMax;
                if (lo <= hi) p.x = std::clamp(rounded(xAt(mouse.x + store.GetFloat(ImGui::GetID("dx"))), xMax - xMin), lo, hi);
            }
            changed = changed || p.x != old.x || p.y != old.y;
        }
        if (over && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) menuFor = static_cast<int>(i);
        ImGui::PopID();
        const ImVec2 dot(xOf(p.x), yOf(p.y));
        const float radius = (active || over ? 6.0f : 4.5f) * dpi;
        draw->AddCircleFilled(dot, radius, active ? color : ImGui::GetColorU32(ImGuiCol_FrameBg));
        draw->AddCircle(dot, radius, active ? ImGui::GetColorU32(ImGuiCol_Text) : color, 0, 1.5f * dpi);
        if (active || over) ImGui::SetTooltip("%s", valueText(p).c_str());
    }
    store.SetBool(dragging, anyActive);
    ImGui::SetCursorScreenPos(p0);
    ImGui::Dummy(size);

    if (hovered && !onPoint) {
        CurvePoint add{rounded(xAt(mouse.x), xMax - xMin), yAt(mouse.y), CurveShape::Linear};
        size_t at = 0;
        while (at < points.size() && points[at].x < add.x) ++at;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (at == points.size() || points[at].x != add.x) {
                if (at > 0) add.shape = points[at - 1].shape;
                points.insert(points.begin() + static_cast<std::ptrdiff_t>(at), add);
                changed = true;
            }
        } else if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            if (!points.empty()) menuFor = static_cast<int>(at > 0 ? at - 1 : 0);
        } else {
            add.y = curveValue(points, add.x);
            ImGui::SetTooltip("%s\n%s", valueText(add).c_str(), tr("Double-click adds a point, right-click has the shapes"));
        }
    }

    const ImGuiID menuPoint = ImGui::GetID("menuPoint");
    if (menuFor >= 0) {
        store.SetInt(menuPoint, menuFor);
        ImGui::OpenPopup("##pointMenu");
    }
    if (ImGui::BeginPopup("##pointMenu")) {
        const size_t i = static_cast<size_t>(store.GetInt(menuPoint));
        if (i >= points.size()) {
            ImGui::CloseCurrentPopup();
        } else {
            CurvePoint& p = points[i];
            const bool ends = view.endsOnly && (i == 0 || i + 1 == points.size());
            ImGui::Dummy(ImVec2(240.0f * dpi, 0.0f));
            // Typed values apply when they are done: half a number would push the point past its neighbors
            float x = p.x, y = p.y;
            form::label(tr("At"));
            ImGui::BeginDisabled(ends);
            ImGui::InputFloat("##x", &x, 0.0f, 0.0f, "%.6g");
            if (ImGui::IsItemDeactivatedAfterEdit() && std::isfinite(x) && x != p.x && (i == 0 || x > points[i - 1].x) && (i + 1 == points.size() || x < points[i + 1].x)) {
                p.x = x;
                changed = true;
            }
            ImGui::EndDisabled();
            form::label(tr("Value"));
            ImGui::InputFloat("##y", &y, 0.0f, 0.0f, "%.6g");
            if (ImGui::IsItemDeactivatedAfterEdit() && std::isfinite(y) && y != p.y) {
                p.y = std::max(y, view.yLeast);
                changed = true;
            }
            ImGui::Separator();
            ImGui::TextDisabled("%s", tr("The line after this point"));
            for (const CurveShape s : {CurveShape::Linear, CurveShape::Hold, CurveShape::Smooth, CurveShape::In, CurveShape::Out, CurveShape::Exp})
                if (ImGui::MenuItem(shapeText(s), nullptr, p.shape == s, i + 1 < points.size()) && p.shape != s) {
                    p.shape = s;
                    changed = true;
                }
            ImGui::Separator();
            if (ImGui::MenuItem(tr("Remove the point"), nullptr, false, points.size() > 1 && !ends)) {
                points.erase(points.begin() + static_cast<std::ptrdiff_t>(i));
                changed = true;
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopID();
    return changed;
}

} // namespace mkaudio::tool
