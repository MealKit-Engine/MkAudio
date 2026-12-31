#pragma once

// Color field of the MealKit tools.
// ImGui::ColorEdit4 with its own picker popup, which adds OKLab and OKLCH rows under the picker's RGB, HSV and hex rows
// (ImGui's popup can't be extended). The math is the engine editor's (module-editor Oklab.h, https://bottosson.github.io/posts/oklab/).
#include "Style.h"

#include <imgui.h>
#include <imgui_internal.h> // FindRenderedTextEnd

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace mktool::color {

struct Lab {
    float L = 0.0f, a = 0.0f, b = 0.0f;
};
struct Lch {
    float L = 0.0f, C = 0.0f, h = 0.0f; // hue in degrees
};

constexpr float kDegrees = 57.29577951f; // per radian
constexpr float kGray = 2e-4f;           // chroma below this has no meaningful hue

inline float toLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
inline float toSrgb(float v) { return v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f; }

// linear: the values are linear light (environment colors), otherwise sRGB (object and UI colors)
inline Lab toLab(const float rgb[3], bool linear) {
    const float r = linear ? rgb[0] : toLinear(rgb[0]), g = linear ? rgb[1] : toLinear(rgb[1]), b = linear ? rgb[2] : toLinear(rgb[2]);
    const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    return {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s, 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
            0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
}

inline void toLinearRgb(const Lab& c, float out[3]) {
    const float l = c.L + 0.3963377774f * c.a + 0.2158037573f * c.b;
    const float m = c.L - 0.1055613458f * c.a - 0.0638541728f * c.b;
    const float s = c.L - 0.0894841775f * c.a - 1.2914855480f * c.b;
    const float l3 = l * l * l, m3 = m * m * m, s3 = s * s * s;
    out[0] = 4.0767416621f * l3 - 3.3077115913f * m3 + 0.2309699292f * s3;
    out[1] = -1.2684380046f * l3 + 2.6097574011f * m3 - 0.3413193965f * s3;
    out[2] = -0.0041960863f * l3 - 0.7034186147f * m3 + 1.7076147010f * s3;
}

// Writes RGB in 0..top (linear light; FLT_MAX for HDR). A color outside keeps its lightness and hue and loses chroma until it fits;
// returns true then.
inline bool toRgb(const Lab& c, float out[3], bool linear, float top = 1.0f) {
    constexpr float kSlack = 5e-4f; // rounding of the matrices at the edges (white, pure primaries)
    const auto fits = [&](float scale) {
        toLinearRgb({c.L, c.a * scale, c.b * scale}, out);
        return std::min({out[0], out[1], out[2]}) >= -kSlack && std::max({out[0], out[1], out[2]}) <= top + kSlack;
    };
    const bool outside = !fits(1.0f);
    if (outside) {
        float low = 0.0f, high = 1.0f;
        for (int i = 0; i < 20; ++i) {
            const float middle = (low + high) * 0.5f;
            (fits(middle) ? low : high) = middle;
        }
        fits(low);
    }
    for (int i = 0; i < 3; ++i) {
        out[i] = std::clamp(out[i], 0.0f, top);
        if (!linear) out[i] = toSrgb(out[i]);
    }
    return outside;
}

// previousHue is kept for grays
inline Lch toLch(const Lab& c, float previousHue = 0.0f) {
    const float chroma = std::hypot(c.a, c.b);
    if (chroma < kGray) return {c.L, 0.0f, previousHue};
    const float hue = std::atan2(c.b, c.a) * kDegrees;
    return {c.L, chroma, hue < 0.0f ? hue + 360.0f : hue};
}

inline Lab toLab(const Lch& c) { return {c.L, c.C * std::cos(c.h / kDegrees), c.C * std::sin(c.h / kDegrees)}; }

// The OKLab and OKLCH rows of the open picker. The values are held here, not read back from the color every frame: a stored color
// (8 bits, or text) would swallow small drags, grays would lose their hue and an out-of-range value would snap back.
inline bool oklabRows(float* value, ImGuiColorEditFlags flags, bool linear, float width, const char* outsideTip) {
    static struct {
        ImGuiID id = 0;
        float rgb[3] = {}; // the color the values below stand for
        Lab lab;
        Lch lch;
        bool outside = false;
    } state;
    const bool hdr = (flags & ImGuiColorEditFlags_HDR) != 0, floats = (flags & ImGuiColorEditFlags_Float) != 0;
    const ImGuiID id = ImGui::GetID("##oklab");
    bool same = state.id == id && !ImGui::IsWindowAppearing();
    for (int i = 0; i < 3; ++i) // within what storing the color rounds off
        same = same && std::fabs(value[i] - state.rgb[i]) <= (floats ? 5e-4f * std::max(1.0f, std::fabs(value[i])) : 0.51f / 255.0f);
    if (!same) { // another picker, or changed by the picker or another row
        const float hue = state.id == id ? state.lch.h : 0.0f;
        state.id = id;
        std::copy(value, value + 3, state.rgb);
        state.lab = toLab(value, linear);
        state.lch = toLch(state.lab, hue);
        state.outside = false;
    }
    struct Part {
        float* v;
        float speed, min, max;
        const char* format;
    };
    const float spacing = ImGui::GetStyle().ItemInnerSpacing.x, nameWidth = ImGui::CalcTextSize("OKLCH").x + spacing * 2.0f;
    const float left = ImGui::GetCursorPosX(), each = std::floor((width - nameWidth - spacing * 2.0f) / 3.0f);
    const auto row = [&](const char* name, const Part(&parts)[3]) {
        bool edited = false;
        ImGui::PushID(name);
        ImGui::AlignTextToFramePadding();
        if (state.outside) ImGui::TextColored(mkkit::warning(), "%s", name);
        else ImGui::TextDisabled("%s", name);
        if (state.outside) ImGui::SetItemTooltip("%s", outsideTip);
        for (int i = 0; i < 3; ++i) {
            if (i) ImGui::SameLine(0.0f, spacing);
            else ImGui::SameLine(left + nameWidth);
            ImGui::PushID(i);
            ImGui::SetNextItemWidth(i < 2 ? each : width - nameWidth - (each + spacing) * 2.0f);
            edited |= ImGui::DragFloat("##value", parts[i].v, parts[i].speed, parts[i].min, parts[i].max, parts[i].format, ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
        }
        ImGui::PopID();
        return edited;
    };
    const float lightest = hdr ? 4.0f : 1.0f, chroma = hdr ? 1.5f : 0.4f;
    const bool labEdited = row("OKLab", {{&state.lab.L, 0.002f, 0.0f, lightest, "%.3f"},
                                         {&state.lab.a, 0.001f, -chroma, chroma, "%.3f"},
                                         {&state.lab.b, 0.001f, -chroma, chroma, "%.3f"}});
    if (labEdited) state.lch = toLch(state.lab, state.lch.h);
    const bool lchEdited = row("OKLCH", {{&state.lch.L, 0.002f, 0.0f, lightest, "%.3f"},
                                         {&state.lch.C, 0.001f, 0.0f, chroma, "%.3f"},
                                         {&state.lch.h, 1.0f, 0.0f, 360.0f, "%.1f"}});
    if (lchEdited) state.lab = toLab(state.lch);
    if (!labEdited && !lchEdited) return false;
    state.outside = toRgb(state.lab, state.rgb, linear, hdr ? FLT_MAX : 1.0f);
    std::copy(state.rgb, state.rgb + 3, value);
    return true;
}

// Like ImGui::ColorEdit4 (three values with ImGuiColorEditFlags_NoAlpha). finished, if given, turns true on the frame an edit is
// over (IsItemDeactivatedAfterEdit does not see into the popup).
inline bool edit(const char* label, float* value, ImGuiColorEditFlags flags, bool linear, const char* outsideTip, bool* finished = nullptr) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float side = ImGui::GetFrameHeight(), width = ImGui::CalcItemWidth();
    const bool alpha = !(flags & ImGuiColorEditFlags_NoAlpha);
    ImGui::PushID(label);
    const ImGuiID id = ImGui::GetID("##field");
    ImGui::BeginGroup();
    ImGui::SetNextItemWidth(std::max(width - side - style.ItemInnerSpacing.x, 1.0f));
    bool changed = ImGui::ColorEdit4("##field", value, flags | ImGuiColorEditFlags_NoSmallPreview | ImGuiColorEditFlags_NoLabel);
    ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
    static ImVec4 before; // the color when the picker opened, shown beside the current one
    const ImVec4 shown(value[0], value[1], value[2], alpha ? value[3] : 1.0f);
    if (ImGui::ColorButton("##swatch", shown, flags, ImVec2(side, side))) {
        before = shown;
        ImGui::OpenPopup("##picker");
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, ImGui::GetItemRectMax().y + style.ItemSpacing.y), ImGuiCond_Appearing);
    }
    if (const char* end = ImGui::FindRenderedTextEnd(label); end != label) {
        ImGui::SameLine(0.0f, style.ItemInnerSpacing.x);
        ImGui::TextUnformatted(label, end);
    }
    if (ImGui::BeginPopup("##picker")) {
        const float total = side * 12.0f;
        const ImGuiColorEditFlags forwarded = ImGuiColorEditFlags_DataTypeMask_ | ImGuiColorEditFlags_PickerMask_ | ImGuiColorEditFlags_InputMask_ |
                                              ImGuiColorEditFlags_HDR | ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_AlphaBar;
        ImGui::SetNextItemWidth(total);
        changed |= ImGui::ColorPicker4("##full", value,
                                       (flags & forwarded) | ImGuiColorEditFlags_DisplayMask_ | ImGuiColorEditFlags_NoLabel | ImGuiColorEditFlags_AlphaPreviewHalf,
                                       &before.x);
        changed |= oklabRows(value, flags, linear, total, outsideTip);
        ImGui::EndPopup();
    }
    ImGui::EndGroup();
    static ImGuiID editing = 0;
    if (changed) editing = id;
    const bool over = editing == id && !ImGui::IsAnyItemActive();
    if (over) editing = 0;
    if (finished) *finished = over;
    ImGui::PopID();
    return changed;
}

} // namespace mktool::color
