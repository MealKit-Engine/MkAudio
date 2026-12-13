#pragma once

// The suite's fonts (engine docs/TOOL_DESIGN.md sections 2 and 3.1): Pretendard Regular and SemiBold, which the host ships
// (third_party/pretendard), in the two weights of the type ramp, and Fluent UI System Icons merged into both. Without the
// files (and behind them, for characters they lack) the system's fonts, one list per OS for every app:
//   Windows   Segoe UI + Malgun Gothic (Semibold: Segoe UI Semibold + Malgun Gothic Bold)
//   macOS     Arial + Apple SD Gothic Neo
//   Linux     Noto Sans, else DejaVu Sans + Nanum Gothic, else Noto Sans CJK KR (Semibold: their bold faces)
#include "Tokens.h"

#include <imgui.h>

#include <string>

namespace mkkit {

struct Fonts {
    ImFont* regular = nullptr;
    ImFont* semibold = nullptr; // the regular font where the system has no heavier one
    bool icons = false;         // the icon font loaded: without it icon buttons show their names
};

// Loads them into the current context; the regular one becomes the default font. iconFont: the path of
// FluentSystemIcons-Regular.ttf (createContext reads it from beside the executable, where the host copies it from its
// third_party/fluent-icons; empty: no icons). size is before the DPI scale
const Fonts& loadFonts(const std::string& iconFont, float size = tokens::kBody);
const Fonts& fonts(); // what loadFonts loaded

// A size of the type ramp (and the semibold weight) for the lines it is alive for
struct FontScope {
    explicit FontScope(float size, bool strong = false) { ImGui::PushFont(strong ? fonts().semibold : fonts().regular, size); }
    ~FontScope() { ImGui::PopFont(); }
    FontScope(const FontScope&) = delete;
    FontScope& operator=(const FontScope&) = delete;
};

} // namespace mkkit
