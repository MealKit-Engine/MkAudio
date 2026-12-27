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
inline ImVec4 gray(int step) { return rgb(tokens::kGray[step < 1 ? 1 : step > 12 ? 12 : step]); }
inline ImVec4 textStrong() { return rgb(tokens::kTextStrong); } // active tab, selected row, panel title
inline ImVec4 accent() { return rgb(tokens::kAccent); }
inline ImVec4 accentHover() { return rgb(tokens::kAccentHover); }
inline ImVec4 accentDown() { return rgb(tokens::kAccentDown); }
inline ImVec4 focus() { return rgb(tokens::kFocus); }
inline ImVec4 warning() { return rgb(tokens::kWarning); }
inline ImVec4 danger() { return rgb(tokens::kDanger); }
inline ImVec4 good() { return rgb(tokens::kGood); }

// The two kinds of screens of TOOL_DESIGN section 1
enum class Screen {
    Work,       // the editor and the tools: docked panels over the gutter, tight spacing
    Occasional, // MkManager: one window that is the gutter, pages on panel-colored children, roomier frames; pages and
                // dialogs push their own WindowPadding (the style keeps it tooltip-tight)
};

// Resets the style to the suite theme at the given scale (the display's times the user's). Between two frames it can change at any time
void applyStyle(float scale, Screen screen = Screen::Work);

} // namespace mkkit
