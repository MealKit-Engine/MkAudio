#include "mkkit/Controls.h"

#include "mkkit/Language.h"
#include "mkkit/Style.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mkkit {
namespace {

constexpr const char* kIconLanguage = "\xEF\x93\xB3"; // local_language LocaleLanguage

ImVec4 outline() { return ImGui::IsItemHovered() ? gray(11) : gray(9); }

// Pushes the fill and mark of a checkbox or radio button in the state it is drawn in; popControlColors after
void pushControlColors(bool on) {
    const ImVec4 clear(0.0f, 0.0f, 0.0f, 0.0f);
    const ImGuiStyle& s = ImGui::GetStyle();
    ImGui::PushStyleColor(ImGuiCol_FrameBg, on ? accent() : clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, on ? accentHover() : s.Colors[ImGuiCol_FrameBg]);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, on ? accentDown() : s.Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_CheckMark, gray(12));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, s.FrameRounding * 0.5f); // a 4 px box, not the round 8 px of fields
}

void popControlColors() {
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(4);
}

} // namespace

bool checkbox(const char* label, bool* v) {
    const bool on = *v;
    pushControlColors(on);
    const bool changed = ImGui::Checkbox(label, v);
    const float rounding = ImGui::GetStyle().FrameRounding;
    popControlColors();
    if (!on) {
        // The box is the square at the start of the item (ImGui::Checkbox check_bb)
        const ImVec2 p = ImGui::GetItemRectMin();
        const float size = ImGui::GetFrameHeight();
        const float width = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
        const float inset = width * 0.5f;
        ImGui::GetWindowDrawList()->AddRect({p.x + inset, p.y + inset}, {p.x + size - inset, p.y + size - inset},
                                            ImGui::GetColorU32(outline()), rounding, 0, width);
    }
    return changed;
}

bool radioButton(const char* label, bool active) {
    pushControlColors(active);
    const bool pressed = ImGui::RadioButton(label, active);
    popControlColors();
    if (!active) {
        // Same circle as ImGui::RadioButton: radius (square - 1) / 2 around the square's center
        const ImVec2 p = ImGui::GetItemRectMin();
        const float size = ImGui::GetFrameHeight();
        const float width = std::max(1.0f, ImGui::GetStyle().FontScaleDpi);
        const ImVec2 center(std::floor(p.x + size * 0.5f + 0.5f), std::floor(p.y + size * 0.5f + 0.5f));
        ImGui::GetWindowDrawList()->AddCircle(center, (size - 1.0f) * 0.5f - width * 0.5f, ImGui::GetColorU32(outline()), 0, width);
    }
    return pressed;
}

bool iconButton(const char* glyph, const char* name, const IconButton& options) {
    std::string label = options.iconFont ? glyph : name;
    if (options.iconFont && options.suffix && *options.suffix) label += std::string(" ") + options.suffix;
    label += std::string("##") + name;
    if (options.iconFont) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    }
    const bool square = options.square && options.iconFont;
    const bool pressed = options.small ? ImGui::SmallButton(label.c_str())
                                       : ImGui::Button(label.c_str(), ImVec2(square ? ImGui::GetFrameHeight() : 0.0f, 0.0f));
    if (options.iconFont) ImGui::PopStyleColor(2);
    if ((options.iconFont || options.detail) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) {
        if (options.detail) ImGui::SetTooltip("%s\n%s", name, options.detail);
        else ImGui::SetTooltip("%s", name);
    }
    return pressed;
}

std::string panelTitle(const char* glyph, const char* text, const char* id) {
    return (glyph ? std::string(glyph) + "  " : std::string()) + text + "###" + id;
}

bool confirmPressed() { return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false); }
bool cancelPressed() { return ImGui::IsKeyPressed(ImGuiKey_Escape); }

int digitPressed() {
    for (int i = 0; i < 9; ++i)
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false)) return i + 1;
    return 0;
}

LanguagePick languageButton(bool iconFont, const char* translatedName) {
    // The name in English too while another language is on, so someone who can't read it still knows the button
    const std::string name = std::strcmp(language(), "en") == 0 ? std::string("Language") : std::string(translatedName) + " (Language)";
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight()); // the right end, inside the padding
    if (iconButton(kIconLanguage, name.c_str(), {.iconFont = iconFont})) ImGui::OpenPopup("##language");
    LanguagePick pick = LanguagePick::None;
    if (ImGui::BeginPopup("##language")) {
        for (const Language& l : kLanguages) {
            if (ImGui::MenuItem(l.name, nullptr, std::strcmp(language(), l.code) == 0)) {
                if (saveLanguage(l.code)) pick = LanguagePick::Saved;
                else {
                    setLanguage(l.code);
                    pick = LanguagePick::NotSaved;
                }
            }
        }
        ImGui::EndPopup();
    }
    return pick;
}

} // namespace mkkit
