#pragma once

// What every suite app does around its screen: the command line options they share, the window layout file and the Dear
// ImGui context with the suite theme and fonts. Apps on SDL_Renderer run their whole window through SdlApp.h.
#include "Fonts.h"
#include "Style.h"

#include <string>

namespace mkkit {

// --frames N          quit after N frames (docs and tests); the saved window layout is then neither read nor written
// --capture <png>     with --frames: save the last frame
// --lang ko|en        the language of this run only, the suite setting stays as it is
// --select <name>     what to select on start (each app decides what a name is)
struct CommonArgs {
    long frames = 0;
    std::string capture, lang, select;
    // True when argv[i] was one of these (i then points at its value)
    bool take(int& i, int argc, char** argv);
};

// The app's folder for per-user files (SDL_GetPrefPath("MealKit", app), ends with a separator); empty when there is none
std::string prefDir(const char* app);

struct ContextDesc {
    Screen screen = Screen::Work;
    bool docking = false;
    bool keepLayout = true; // false: windows start in their default places and nothing is saved
    std::string layoutDir;  // imgui.ini goes here (prefDir); empty: Dear ImGui's default, the working folder
    float scale = 1.0f;     // the display's content scale
};

// Creates the Dear ImGui context: keyboard navigation, docking, the layout file, applyStyle and loadFonts. The caller
// initializes the platform and renderer backends afterwards and destroys the context
const Fonts& createContext(const ContextDesc& desc);

} // namespace mkkit
