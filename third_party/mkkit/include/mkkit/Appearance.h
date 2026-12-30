#pragma once

// How the suite looks for this user (engine docs/TOOL_DESIGN.md section 4 "Appearance"): the theme, the size of everything and of text.
// Lines of editor_settings.txt in the MealKit user folder like the language (Language.h), so a change in one program shows in every open one.
//   theme light          dark (default), light, contrast, system
//   interfaceScale 125   percent, on top of the display's own scale: text, controls and the space between them
//   uiScale 1.2          a factor for text alone ([Preferences] > "Text size" in the editor wrote this line first, hence the name)
//   wayland on           Linux: a native Wayland window where there is one, from the next start (off: X11 or XWayland)
#include "Style.h"

#include <string>
#include <vector>

namespace mkkit {

struct Appearance {
    enum class Pick { Dark, Light, Contrast, System } theme = Pick::Dark;
    float scale = 1.0f;     // 0.75 .. 2
    float textScale = 1.0f; // 0.75 .. 2
    bool wayland = false;
    bool operator==(const Appearance&) const = default;
};
const char* themeCode(Appearance::Pick pick);                  // "dark", as in the file and after --theme
bool themeFromCode(const std::string& code, Appearance::Pick& pick); // false: no such theme

const Appearance& appearance(); // what is on now
// For this process only (tests, --theme, --text-size): sets the theme and the text size; the host calls applyStyle when it changed
void setAppearance(const Appearance& look);
Appearance readAppearance();  // from the file; its defaults without one
void loadAppearance();        // setAppearance(readAppearance())
bool saveAppearance(const Appearance& look); // sets it and writes the lines that changed; false when the folder can't be written
// Once a frame: takes over what another program wrote, looking once a second. True when something changed
bool followAppearance();
// What the system prefers, for Pick::System: the window code tells (SdlApp.cpp); dark until then
void setSystemLight(bool light);

} // namespace mkkit
