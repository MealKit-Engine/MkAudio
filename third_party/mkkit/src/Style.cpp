#include "mkkit/Style.h"

#include <algorithm>
#include <cmath>

static_assert(IMGUI_VERSION_NUM == 19291, "MkKit is pinned to Dear ImGui 1.92.9b (README \"Versions the host provides\")");

namespace mkkit {
namespace {
Theme g_theme = Theme::Dark;
}

void setTheme(Theme theme) { g_theme = theme; }
Theme theme() { return g_theme; }
const tokens::Colors& colors() {
    return g_theme == Theme::Light ? tokens::kLight : g_theme == Theme::Contrast ? tokens::kContrast : tokens::kDark;
}

void setTextScale(float scale) { ImGui::GetStyle().FontScaleMain = std::clamp(scale, 0.75f, 2.0f); }
float textScale() { return ImGui::GetStyle().FontScaleMain; }

void applyStyle(float scale, Screen screen) {
    ImGuiStyle& s = ImGui::GetStyle();
    // From the defaults each time: ScaleAllSizes also scales sizes that aren't set here, and would do so again on a new scale
    ImGuiStyle fresh;
    fresh.FontSizeBase = s.FontSizeBase;
    fresh.FontScaleMain = s.FontScaleMain;
    fresh._NextFrameFontSizeBase = s._NextFrameFontSizeBase;
    s = fresh;
    ImGui::StyleColorsDark();
    // Shape (engine docs/TOOL_DESIGN.md 3.1): nearly square, 4 px fields, 3 px panels; tooltips and menus fully square.
    // Panels are separated by space and a darker gutter, not by lines
    s.WindowRounding = tokens::kCardRounding;
    s.ChildRounding = tokens::kCardRounding;
    s.PopupRounding = 0.0f;
    s.FrameRounding = tokens::kFieldRounding;
    s.GrabRounding = 2.0f;
    s.TabRounding = tokens::kFieldRounding;
    s.ScrollbarRounding = 6.0f;
    s.ScrollbarSize = 10.0f;
    s.WindowBorderSize = 0.0f; // layers are told apart by color, not outlines
    s.ChildBorderSize = 0.0f;
    s.FrameBorderSize = 0.0f;
    s.PopupBorderSize = 0.0f; // tooltips and menus stand out by their step, no outline
    s.TabBarBorderSize = 0.0f;
    s.TabBarOverlineSize = 0.0f; // no accent line over the front tab: it joins its panel by color
    s.IndentSpacing = 16.0f;
    // Tokens of TOOL_DESIGN 3.1. Pick a step by its job, never a color by eye
    const ImVec4 clear(0.0f, 0.0f, 0.0f, 0.0f);
    ImVec4* c = s.Colors;
    c[ImGuiCol_Text] = gray(12);
    c[ImGuiCol_TextDisabled] = gray(11); // secondary text: paths, dates, hints
    c[ImGuiCol_TextSelectedBg] = rgb(colors().accent, colors().light ? 0.30f : 0.45f);
    c[ImGuiCol_WindowBg] = gray(2);
    c[ImGuiCol_ChildBg] = clear;
    c[ImGuiCol_PopupBg] = gray(3);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.0f, 0.0f, 0.0f, 0.45f); // the ImGui default is a light gray that washes the screen out
    c[ImGuiCol_Border] = gray(6);
    c[ImGuiCol_BorderShadow] = clear;
    c[ImGuiCol_MenuBarBg] = gray(1);
    c[ImGuiCol_TitleBg] = gray(1);
    c[ImGuiCol_TitleBgActive] = gray(1);
    c[ImGuiCol_TitleBgCollapsed] = gray(1);
    // Hover is one neutral step up, pressed and selected one more; the accent never fills a hovered control
    c[ImGuiCol_FrameBg] = gray(4); // fields and buttons share a step, so a combo and its arrow read as one control
    c[ImGuiCol_FrameBgHovered] = gray(5);
    c[ImGuiCol_FrameBgActive] = gray(6);
    c[ImGuiCol_Header] = gray(5);
    c[ImGuiCol_HeaderHovered] = gray(4);
    c[ImGuiCol_HeaderActive] = gray(6);
    // Buttons have no box at rest (toolbar icons, chips, badges); hover and press fill. A real button fills itself (actionButton)
    c[ImGuiCol_Button] = clear;
    c[ImGuiCol_ButtonHovered] = gray(4);
    c[ImGuiCol_ButtonActive] = gray(5);
    c[ImGuiCol_CheckMark] = accent();
    c[ImGuiCol_SliderGrab] = gray(9);
    c[ImGuiCol_SliderGrabActive] = accent();
    c[ImGuiCol_Separator] = gray(5);
    // Splitters keep the gutter's color and only turn a light gray under the mouse
    c[ImGuiCol_SeparatorHovered] = gray(6);
    c[ImGuiCol_SeparatorActive] = gray(7);
    c[ImGuiCol_ResizeGrip] = clear;
    c[ImGuiCol_ResizeGripHovered] = gray(6);
    c[ImGuiCol_ResizeGripActive] = gray(7);
    c[ImGuiCol_ScrollbarBg] = clear;
    c[ImGuiCol_ScrollbarGrab] = gray(6);
    c[ImGuiCol_ScrollbarGrabHovered] = gray(7);
    c[ImGuiCol_ScrollbarGrabActive] = gray(8);
    // The selected tab joins its panel; the others sit on the strip
    c[ImGuiCol_Tab] = clear;
    c[ImGuiCol_TabHovered] = gray(4);
    c[ImGuiCol_TabSelected] = gray(2);
    c[ImGuiCol_TabSelectedOverline] = clear;
    c[ImGuiCol_TabDimmed] = clear;
    c[ImGuiCol_TabDimmedSelected] = gray(2);
    c[ImGuiCol_TabDimmedSelectedOverline] = clear;
    c[ImGuiCol_TableHeaderBg] = clear; // no header band: quiet header text over a line
    c[ImGuiCol_TableBorderStrong] = gray(6);
    c[ImGuiCol_TableBorderLight] = gray(5);
    c[ImGuiCol_TableRowBgAlt] = clear; // no zebra rows
    c[ImGuiCol_NavCursor] = focus();

    // A tooltip's padding is WindowPadding when it begins, so both screens keep it tight; a page or dialog that wants more
    // room pushes ImGuiStyleVar_WindowPadding around its own Begin
    if (screen == Screen::Work) {
        s.DockingNodeHasCloseButton = false; // each tab has its own close button
        s.TabCloseButtonMinWidthSelected = 0.0f; // tabs show it only while hovered
        s.TabCloseButtonMinWidthUnselected = 0.0f;
        s.TabMinWidthShrink = 44.0f; // tabs that don't fit get shorter ("Compos...") before any goes out of sight behind arrows
        s.WindowPadding = ImVec2(8.0f, 6.0f);
        s.FramePadding = ImVec2(7.0f, 4.0f);
        s.ItemSpacing = ImVec2(8.0f, 6.0f);
        s.ItemInnerSpacing = ImVec2(6.0f, 4.0f);
        s.CellPadding = ImVec2(6.0f, 3.0f);
        s.WindowMenuButtonPosition = ImGuiDir_None; // no triangle on every dock tab bar: tabs are all visible and can be dragged
        c[ImGuiCol_DockingPreview] = rgb(colors().light ? 0x000000 : 0xFFFFFF, colors().outlines ? 0.35f : 0.12f);
        c[ImGuiCol_DockingEmptyBg] = clear;
    } else {
        s.WindowPadding = ImVec2(8.0f, 5.0f);
        s.FramePadding = ImVec2(10.0f, 6.0f);
        s.ItemSpacing = ImVec2(8.0f, 8.0f);
        s.ItemInnerSpacing = ImVec2(8.0f, 4.0f);
        s.CellPadding = ImVec2(8.0f, 6.0f);
        s.SeparatorTextBorderSize = 1.0f;
        s.SeparatorTextPadding = ImVec2(0.0f, 4.0f);
        c[ImGuiCol_WindowBg] = gray(1); // the one window is the gutter; pages are drawn on layer-1 children
        c[ImGuiCol_ChildBg] = gray(2);
    }
    if (colors().outlines) { // steps of black are hard to tell apart: every layer and control has an edge
        s.WindowBorderSize = s.ChildBorderSize = s.PopupBorderSize = s.FrameBorderSize = 1.0f;
        c[ImGuiCol_Separator] = gray(6);
        c[ImGuiCol_TableBorderLight] = gray(6);
    }
    if (colors().light) s.WindowBorderSize = s.PopupBorderSize = 1.0f; // a menu over a panel is white on white
    s.ScaleAllSizes(scale);
    s.FontScaleDpi = scale;
    if (screen == Screen::Work) s.DockingSeparatorSize = std::max(1.0f, std::floor(scale)); // one-pixel gaps between docked panels
}

} // namespace mkkit
