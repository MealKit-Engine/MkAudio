#pragma once

// The suite's Dear ImGui theme (engine docs/TOOL_DESIGN.md section 3): token colors as ImVec4 and applyStyle. The values come
// from MkEditor's applyStyle (module-debug src/mealkit/debug/ImGuiLayer.cpp); keep the two in step until the editor
// uses this kit.
#include "Tokens.h"

#include <imgui.h>

namespace mkkit {

inline ImVec4 rgb(unsigned v, float a = 1.0f) {
    return ImVec4(((v >> 16) & 0xFF) / 255.0f, ((v >> 8) & 0xFF) / 255.0f, (v & 0xFF) / 255.0f, a);
}

// The look the user picked (Appearance.h keeps it): dark is the suite's default
enum class Theme { Dark, Light, Contrast };
void setTheme(Theme theme); // the colors below at once; Dear ImGui's own with the next applyStyle
Theme theme();
const tokens::Colors& colors(); // of the current theme

inline ImVec4 gray(int step) { return rgb(colors().gray[step < 1 ? 1 : step > 12 ? 12 : step]); }
inline ImVec4 textStrong() { return rgb(colors().textStrong); } // active tab, selected row, panel title
inline ImVec4 onAccent() { return rgb(colors().onAccent); }     // text and marks on the accent
inline ImVec4 accent() { return rgb(colors().accent); }
inline ImVec4 accentHover() { return rgb(colors().accentHover); }
inline ImVec4 accentDown() { return rgb(colors().accentDown); }
inline ImVec4 focus() { return rgb(colors().focus); }
inline ImVec4 warning() { return rgb(colors().warning); }
inline ImVec4 danger() { return rgb(colors().danger); }
inline ImVec4 good() { return rgb(colors().good); }

// The two kinds of screens of TOOL_DESIGN section 1
enum class Screen {
    Work,       // the editor and the tools: docked panels over the gutter, tight spacing
    Occasional, // MkManager: one window that is the gutter, pages on panel-colored children, roomier frames; pages and
                // dialogs push their own WindowPadding (the style keeps it tooltip-tight)
};

// Resets the style to the suite theme at the given scale (the display's times the user's). Between two frames it can change at any time
void applyStyle(float scale, Screen screen = Screen::Work);

// The user's text size (Appearance.h) on top of the scale: 1 is the type ramp as it is. Kept by applyStyle. Rows and boxes whose height is
// given in pixels and hold text multiply it by this
void setTextScale(float scale); // clamped to 0.75 .. 2
float textScale();

} // namespace mkkit
