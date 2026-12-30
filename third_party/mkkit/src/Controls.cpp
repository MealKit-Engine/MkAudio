#include "mkkit/Controls.h"

#include "mkkit/Fonts.h"
#include "mkkit/KitText.h"
#include "mkkit/Language.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mkkit {
namespace {

constexpr const char* kIconLanguage = "\xEF\x93\xB3"; // local_language LocaleLanguage

std::string (*g_shortcutLookup)(const char* label) = nullptr;

ImVec4 outline() { return ImGui::IsItemHovered() ? gray(11) : gray(9); }

// Pushes the fill and mark of a checkbox or radio button in the state it is drawn in; popControlColors after
void pushControlColors(bool on) {
    const ImVec4 clear(0.0f, 0.0f, 0.0f, 0.0f);
    const ImGuiStyle& s = ImGui::GetStyle();
    ImGui::PushStyleColor(ImGuiCol_FrameBg, on ? accent() : clear);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, on ? accentHover() : s.Colors[ImGuiCol_FrameBg]);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, on ? accentDown() : s.Colors[ImGuiCol_FrameBgHovered]);
    ImGui::PushStyleColor(ImGuiCol_CheckMark, on ? onAccent() : gray(12));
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

void setShortcutLookup(std::string (*lookup)(const char* label)) { g_shortcutLookup = lookup; }

void nameTooltip(const char* name, const char* detail, const char* shortcut) {
    std::string title = name;
    std::string about = detail ? detail : "";
    if (const std::size_t line = title.find('\n'); line != std::string::npos) {
        about = title.substr(line + 1) + (about.empty() ? "" : "\n" + about);
        title.resize(line);
    }
    const std::string keys = shortcut ? shortcut : g_shortcutLookup ? g_shortcutLookup(title.c_str()) : std::string();
    if (!ImGui::BeginTooltip()) return;
    ImGui::TextUnformatted(title.c_str());
    if (!keys.empty()) {
        ImGui::SameLine(0.0f, ImGui::GetFontSize());
        ImGui::TextDisabled("%s", keys.c_str());
    }
    if (!about.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 26.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, gray(11));
        ImGui::TextUnformatted(about.c_str());
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
    }
    ImGui::EndTooltip();
}

bool iconButton(const char* glyph, const char* name, const IconButton& options) {
    std::string label = options.iconFont ? glyph : name;
    if (options.iconFont && options.suffix && *options.suffix) label += std::string(" ") + options.suffix;
    label += std::string("##") + name;
    if (options.iconFont) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
    }
    if (options.active) {
        ImGui::PushStyleColor(ImGuiCol_Button, gray(5));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, gray(6));
        ImGui::PushStyleColor(ImGuiCol_Text, textStrong());
    }
    const bool square = options.square && options.iconFont;
    // A glyph wider than the square minus its padding would start at the padding instead of the middle: no padding there
    const bool centered = square && !options.small;
    if (centered) ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, ImGui::GetStyle().FramePadding.y));
    const bool pressed = options.small ? ImGui::SmallButton(label.c_str())
                                       : ImGui::Button(label.c_str(), ImVec2(square ? ImGui::GetFrameHeight() : 0.0f, 0.0f));
    if (centered) ImGui::PopStyleVar();
    if (options.active) ImGui::PopStyleColor(3);
    if (options.iconFont) ImGui::PopStyleColor(2);
    if ((options.iconFont || options.detail) && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        nameTooltip(name, options.detail, options.shortcut);
    return pressed;
}

std::string panelTitle(const char*, const char* text, const char* id) {
    return std::string(text) + "###" + id;
}

bool confirmPressed() { return ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false); }
bool cancelPressed() { return ImGui::IsKeyPressed(ImGuiKey_Escape); }

int digitPressed() {
    for (int i = 0; i < 9; ++i)
        if (ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false)) return i + 1;
    return 0;
}

bool searchField(const char* id, const char* hint, char* buffer, std::size_t size, const SearchOptions& options) {
    const std::string count = buffer[0] && options.total >= 0 ? std::to_string(options.shown) + " / " + std::to_string(options.total) : std::string();
    const float countWidth = count.empty() ? 0.0f : ImGui::CalcTextSize(count.c_str()).x + ImGui::GetStyle().ItemSpacing.x;
    const float width = options.width > 0.0f ? options.width : ImGui::GetContentRegionAvail().x;
    ImGui::SetNextItemWidth(std::max(ImGui::GetFrameHeight(), width - countWidth));
    if (options.focus) ImGui::SetKeyboardFocusHere();
    const bool changed = ImGui::InputTextWithHint(id, hint, buffer, size, ImGuiInputTextFlags_EscapeClearsAll);
    if (!count.empty()) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", count.c_str());
    }
    return changed;
}

void noMatches() { ImGui::TextDisabled("%s", kitText(trn("Nothing matches"))); }

void selectionBar(const ImVec2& min, const ImVec2& max) {
    const float width = std::max(2.0f, 2.0f * ImGui::GetStyle().FontScaleDpi);
    ImGui::GetWindowDrawList()->AddRectFilled(min, ImVec2(min.x + width, max.y), ImGui::GetColorU32(accent()));
}

namespace {
// A work screen's tight padding is too narrow for a labelled button: twice as wide there
float actionPadding() {
    const ImGuiStyle& style = ImGui::GetStyle();
    return style.FramePadding.x < 10.0f * style.FontScaleDpi ? style.FramePadding.x * 2.0f : style.FramePadding.x;
}
std::string actionText(const char* glyph, const char* label, bool iconFont) {
    return (iconFont && glyph ? std::string(glyph) + "  " : std::string()) + label;
}
} // namespace

float actionButtonWidth(const char* glyph, const char* label, const ActionButton& options) {
    const std::string text = actionText(glyph, label, options.iconFont);
    ImGui::PushFont(fonts().semibold, 0.0f);
    const float width = ImGui::CalcTextSize(text.c_str()).x;
    ImGui::PopFont();
    return width + actionPadding() * 2.0f;
}

bool actionButton(const char* glyph, const char* label, const ActionButton& options) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const float padding = actionPadding();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(padding, style.FramePadding.y));
    // Buttons are boxed explicitly: the style's Button color is clear so toolbar icons, chips and badges stay flat
    if (!options.primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, gray(4));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, gray(6));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, gray(7));
    }
    if (options.primary) {
        ImGui::PushStyleColor(ImGuiCol_Button, accent());
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, accentHover());
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, accentDown());
        ImGui::PushStyleColor(ImGuiCol_Text, onAccent());
    }
    const std::string text = actionText(glyph, label, options.iconFont) + "##" + label;
    ImGui::PushFont(fonts().semibold, 0.0f);
    const bool pressed = ImGui::Button(text.c_str());
    ImGui::PopFont();
    ImGui::PopStyleColor(options.primary ? 4 : 3);
    ImGui::PopStyleVar(1);
    if (options.tooltip && *options.tooltip) ImGui::SetItemTooltip("%s", options.tooltip);
    return pressed;
}

void emptyState(const char* sentence, const std::function<void()>& buttons) {
    // Dear ImGui has no layout pass: the button row's width from the last frame centers it (kept in the window)
    ImGuiStorage* storage = ImGui::GetStateStorage();
    const ImGuiID key = ImGui::GetID(sentence);
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 start = ImGui::GetCursorPos();
    ImGui::PushFont(nullptr, tokens::kBodyLarge); // before the DPI scale
    const float wrap = std::min(avail.x, ImGui::GetFontSize() * 24.0f);
    const ImVec2 textSize = ImGui::CalcTextSize(sentence, nullptr, false, wrap);
    const float height = textSize.y + (buttons ? ImGui::GetStyle().ItemSpacing.y * 3.0f + ImGui::GetFrameHeight() : 0.0f);
    ImGui::SetCursorPos({start.x + std::max(0.0f, (avail.x - textSize.x) * 0.5f), start.y + std::max(0.0f, (avail.y - height) * 0.5f)});
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrap);
    ImGui::TextUnformatted(sentence);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
    if (!buttons) return;
    ImGui::Dummy({0.0f, ImGui::GetStyle().ItemSpacing.y * 2.0f});
    ImGui::SetCursorPosX(start.x + std::max(0.0f, (avail.x - storage->GetFloat(key)) * 0.5f));
    ImGui::BeginGroup();
    buttons();
    ImGui::EndGroup();
    storage->SetFloat(key, ImGui::GetItemRectSize().x);
}

LanguagePick languageButton(bool iconFont, const char* translatedName) {
    // The name in English too while another language is on, so someone who can't read it still knows the button
    const std::string name = std::strcmp(language(), "en") == 0 ? std::string("Language") : std::string(translatedName) + " (Language)";
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight()); // the right end, inside the padding
    if (iconButton(kIconLanguage, name.c_str(), {.iconFont = iconFont})) ImGui::OpenPopup("##language");
    LanguagePick pick = LanguagePick::None;
    if (ImGui::BeginPopup("##language")) {
        for (const Language& l : languages()) {
            if (ImGui::MenuItem(l.name.c_str(), nullptr, language() == l.code)) {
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
