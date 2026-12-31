#pragma once

// Form pieces shared by the MealKit tools (engine docs/TOOL_DESIGN.md 3.2).
// They replace the habits that make a tool read as a stock Dear ImGui window:
//   label()   the name in a left column and the control beside it, so values line up ("Volume [====  0.90]",
//             not ImGui's "[0.90] Volume" with the name after the field). A control is never wider than kValueWidth (a
//             slider across a wide panel is hard to set), and in a very narrow panel it goes under its name
//   slider()  a bar that fills up to the value instead of a knob drawn over the number
//   section() a title with space above instead of ImGui's "--- Title -------" separator line
//   foldSection() one that opens and closes, for settings most things leave alone: closed, it says what they are
//   sameLineIfFits() a row of buttons that goes on in the next line instead of running out of the panel
//   chip()    a pill that toggles a filter instead of a row of checkboxes
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace mktool::form {

inline float dpi() { return ImGui::GetStyle().FontScaleDpi; }

// The accent of the current theme (Style.h). From the style's check mark, so this header stays usable without the kit's sources
inline ImVec4 accent(float alpha = 1.0f) {
    ImVec4 color = ImGui::GetStyle().Colors[ImGuiCol_CheckMark];
    color.w = alpha;
    return color;
}

inline constexpr float kValueWidth = 340.0f;   // widest control of a row, at 100%
inline constexpr float kWide = 100000.0f;      // label(..., kWide): the whole panel (long text, a curve)
inline constexpr float kStackedBelow = 190.0f; // a panel narrower than this puts the control under its name

inline bool stacked() { return ImGui::GetContentRegionAvail().x < kStackedBelow * dpi(); }

// Left column: a third of the panel, 104..170 px at 100% (0 where rows are stacked)
inline float labelWidth() {
    return stacked() ? 0.0f : std::clamp(ImGui::GetContentRegionAvail().x * 0.33f, 104.0f * dpi(), 170.0f * dpi());
}

// Starts a row: the name in the left column (ends in "..." where it doesn't fit, whole in a tooltip), then the cursor in the
// value column with the next item as wide as what is left, up to maxWidth (at 100%). Returns that width, for rows that put two
// controls side by side
inline float label(const char* text, const char* tooltip = nullptr, float maxWidth = kValueWidth) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float column = labelWidth();
    const float x0 = ImGui::GetCursorPosX();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool above = column <= 0.0f;
    const float height = above ? ImGui::GetTextLineHeight() : ImGui::GetFrameHeight();
    const float room = above ? std::max(1.0f, ImGui::GetContentRegionAvail().x) : column - style.ItemSpacing.x;
    ImGui::Dummy(ImVec2(room, height));
    const char* end = ImGui::FindRenderedTextEnd(text);
    const bool cut = ImGui::CalcTextSize(text, end).x > room;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // Names a step dimmer than values and section titles (gray 11, the secondary text step)
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
    ImGui::RenderTextEllipsis(draw, ImVec2(pos.x, pos.y + (above ? 0.0f : style.FramePadding.y)), ImVec2(pos.x + room, pos.y + height), pos.x + room, text, end, nullptr);
    ImGui::PopStyleColor();
    if ((cut || tooltip) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        if (cut && tooltip) ImGui::SetTooltip("%.*s\n%s", static_cast<int>(end - text), text, tooltip);
        else if (cut) ImGui::SetTooltip("%.*s", static_cast<int>(end - text), text);
        else ImGui::SetTooltip("%s", tooltip);
    }
    if (above) ImGui::SetCursorPosX(x0);
    else {
        ImGui::SameLine();
        ImGui::SetCursorPosX(x0 + column); // not SameLine(x): inside a table column that counts the column's own offset twice
    }
    const float width = std::max(1.0f, std::min(ImGui::GetContentRegionAvail().x, maxWidth * dpi()));
    ImGui::SetNextItemWidth(width);
    return width;
}

// A row with only text in the value column (read-only values, hints next to a name)
inline void labelText(const char* name, const char* value) {
    label(name);
    ImGui::AlignTextToFramePadding();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", value);
    ImGui::PopTextWrapPos();
}

// Text of a row in width px: "..." at the end where it doesn't fit, whole in a tooltip. As high as a control, so buttons can follow
inline void fitText(const char* text, float width, ImGuiCol color = ImGuiCol_Text) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 pos = ImGui::GetCursorScreenPos(), size(std::max(width, 1.0f), ImGui::GetFrameHeight());
    ImGui::Dummy(size);
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[color]);
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), ImVec2(pos.x, pos.y + style.FramePadding.y), ImVec2(pos.x + size.x, pos.y + size.y), pos.x + size.x, text,
                              nullptr, nullptr);
    ImGui::PopStyleColor();
    if (ImGui::CalcTextSize(text).x > size.x) ImGui::SetItemTooltip("%s", text);
}

// Between two items of a row: the next one (width px wide) stays on this line, or starts the next where it would be cut off
inline void sameLineIfFits(float width) {
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x; // the cursor is at the line's start here
    if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right) ImGui::SameLine();
}

// Section title: a step brighter and larger than the rows, space above it, no line
inline void section(const char* title) {
    const float d = dpi();
    if (ImGui::GetCursorPosY() > ImGui::GetStyle().WindowPadding.y + ImGui::GetFrameHeight()) ImGui::Dummy(ImVec2(0.0f, 10.0f * d));
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.07f); // unscaled size: ImGui applies the DPI scale
    ImGui::TextUnformatted(title, ImGui::FindRenderedTextEnd(title));
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0.0f, 2.0f * d));
}

// A section that opens and closes with a click on its title. Closed, it shows the summary beside the title: what the settings
// inside are, so nothing is hidden, only quieter. open: the state until the user clicks. Returns whether to draw the rows
inline bool foldSection(const char* title, const char* summary = nullptr, bool open = false) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float d = dpi();
    if (ImGui::GetCursorPosY() > style.WindowPadding.y + ImGui::GetFrameHeight()) ImGui::Dummy(ImVec2(0.0f, 4.0f * d));
    ImGuiStorage* storage = ImGui::GetStateStorage();
    ImGui::PushID("fold");
    const ImGuiID id = ImGui::GetID(title);
    bool shown = storage->GetBool(id, open);
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = std::max(1.0f, ImGui::GetContentRegionAvail().x), height = ImGui::GetFrameHeight();
    if (ImGui::InvisibleButton(title, ImVec2(width, height), ImGuiButtonFlags_EnableNav)) {
        shown = !shown;
        storage->SetBool(id, shown);
    }
    ImGui::PopID();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 end(pos.x + width, pos.y + height);
    if (ImGui::IsItemHovered()) draw->AddRectFilled(pos, end, ImGui::GetColorU32(ImGuiCol_HeaderHovered), style.FrameRounding);
    // The title starts where section() titles do; the arrow is at the right end
    const float arrow = ImGui::GetFontSize();
    const float right = end.x - arrow - style.ItemSpacing.x;
    ImGui::RenderArrow(draw, ImVec2(end.x - arrow - 2.0f * d, pos.y + (height - arrow) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                       shown ? ImGuiDir_Down : ImGuiDir_Right);
    const char* titleEnd = ImGui::FindRenderedTextEnd(title);
    ImGui::PushFont(nullptr, style.FontSizeBase * 1.07f);
    const float titleY = pos.y + (height - ImGui::GetFontSize()) * 0.5f;
    ImGui::RenderTextEllipsis(draw, ImVec2(pos.x, titleY), ImVec2(right, end.y), right, title, titleEnd, nullptr);
    const float left = pos.x + ImGui::CalcTextSize(title, titleEnd).x + style.ItemSpacing.x * 2.0f;
    ImGui::PopFont();
    if (!shown && summary && *summary && left < right) {
        ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[ImGuiCol_TextDisabled]);
        ImGui::RenderTextEllipsis(draw, ImVec2(left, pos.y + style.FramePadding.y), ImVec2(right, end.y), right, summary, nullptr, nullptr);
        ImGui::PopStyleColor();
        if (left + ImGui::CalcTextSize(summary).x > right) ImGui::SetItemTooltip("%s", summary);
    }
    return shown;
}

namespace detail {
// Where along [lo, hi] the value sits, 0..1 (logarithmic like ImGui when asked; 0 and below count as the start)
inline float fraction(float v, float lo, float hi, bool logarithmic) {
    if (hi == lo) return 0.0f;
    if (logarithmic && lo >= 0.0f && hi > 0.0f) {
        const float base = std::max(lo, hi * 1e-4f);
        if (v <= base) return 0.0f;
        return std::clamp(std::log(v / base) / std::log(hi / base), 0.0f, 1.0f);
    }
    return std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
}

// Draws the field and its fill where the slider will be, then hides ImGui's own frame and knob for the slider call
inline void beginFill(const char* id, float t) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + ImGui::CalcItemWidth(), a.y + ImGui::GetFrameHeight());
    const ImGuiID itemId = ImGui::GetID(id);
    const bool active = ImGui::GetActiveID() == itemId;
    const bool hovered = !active && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(a, b);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(a, b, ImGui::GetColorU32(active ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), style.FrameRounding);
    if (t > 0.0f) {
        draw->PushClipRect(a, ImVec2(a.x + (b.x - a.x) * t, b.y), true);
        draw->AddRectFilled(a, b, ImGui::GetColorU32(accent(active ? 0.75f : hovered ? 0.6f : 0.5f)), style.FrameRounding);
        draw->PopClipRect();
    }
    const ImVec4 clear(0.0f, 0.0f, 0.0f, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, clear);
    ImGui::PushStyleColor(ImGuiCol_SliderGrab, clear);
    ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, clear);
}
inline void endFill() { ImGui::PopStyleColor(5); }
} // namespace detail

// A slider drawn as a bar filled up to the value, the number on top always readable
inline bool slider(const char* id, float* v, float lo, float hi, const char* format = "%.2f", ImGuiSliderFlags flags = 0) {
    detail::beginFill(id, detail::fraction(*v, lo, hi, (flags & ImGuiSliderFlags_Logarithmic) != 0));
    const bool changed = ImGui::SliderFloat(id, v, lo, hi, format, flags);
    detail::endFill();
    return changed;
}

inline bool slider(const char* id, int* v, int lo, int hi, const char* format = "%d", ImGuiSliderFlags flags = 0) {
    detail::beginFill(id, detail::fraction(static_cast<float>(*v), static_cast<float>(lo), static_cast<float>(hi), false));
    const bool changed = ImGui::SliderInt(id, v, lo, hi, format, flags);
    detail::endFill();
    return changed;
}

// One choice of a segmented control (pages of one window, like MkManager's [Projects | Tools]): call between
// beginSegments and endSegments, one per choice. The picked one is a raised gray pill, the rest plain text. True when clicked
inline void beginSegments() {
    const float height = ImGui::GetFrameHeight();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSplit(2); // the track goes under the pills once their total width is known
    draw->ChannelsSetCurrent(1);
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, height * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f * dpi(), ImGui::GetStyle().ItemSpacing.y));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(height * 0.6f, ImGui::GetStyle().FramePadding.y));
}
inline bool segment(const char* text, bool selected) {
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushStyleColor(ImGuiCol_Button, selected ? style.Colors[ImGuiCol_ButtonActive] : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, selected ? style.Colors[ImGuiCol_ButtonActive] : style.Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_ButtonActive]);
    ImGui::PushStyleColor(ImGuiCol_Text, selected ? style.Colors[ImGuiCol_Text] : style.Colors[ImGuiCol_TextDisabled]);
    const bool pressed = ImGui::Button(text);
    ImGui::PopStyleColor(4);
    ImGui::SameLine();
    return pressed;
}
inline void endSegments() {
    ImGui::PopStyleVar(3);
    ImGui::NewLine();
    ImGui::EndGroup();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->ChannelsSetCurrent(0);
    const float pad = 3.0f * dpi();
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    draw->AddRectFilled(ImVec2(a.x - pad, a.y - pad), ImVec2(b.x + pad, a.y + ImGui::GetFrameHeight() + pad),
                        ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetFrameHeight() * 0.5f + pad);
    draw->ChannelsMerge();
}

// A filter pill: on = a gray fill and strong text, off = an outline and dim text (the accent stays with the primary button). Returns true when clicked (the value is already flipped)
inline bool chip(const char* text, bool* on) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float height = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, height * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(height * 0.5f, style.FramePadding.y));
    ImGui::PushStyleColor(ImGuiCol_Button, *on ? style.Colors[ImGuiCol_Border] : ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, *on ? style.Colors[ImGuiCol_ScrollbarGrabHovered] : style.Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, style.Colors[ImGuiCol_FrameBgActive]);
    ImGui::PushStyleColor(ImGuiCol_Text, style.Colors[*on ? ImGuiCol_Text : ImGuiCol_TextDisabled]);
    const bool pressed = ImGui::Button(text);
    ImGui::PopStyleColor(4);
    if (!*on) {
        const float width = std::max(1.0f, dpi());
        ImGui::GetWindowDrawList()->AddRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_Border), height * 0.5f, 0, width);
    }
    ImGui::PopStyleVar(2);
    if (pressed) *on = !*on;
    return pressed;
}

} // namespace mktool::form
