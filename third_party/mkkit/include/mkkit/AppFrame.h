#pragma once

// What every suite app does around its screen: the command line options they share, the window layout file and the Dear
// ImGui context with the suite theme and fonts. Apps on SDL_Renderer run their whole window through SdlApp.h.
#include "Fonts.h"
#include "Style.h"

#include <optional>
#include <string>
#include <vector>

namespace mkkit {

// The user's own scale of text and controls, on top of the display's: 75 % to 200 %
inline float clampUiScale(float scale) { return scale < 0.75f ? 0.75f : scale > 2.0f ? 2.0f : scale; }

// --frames N          quit after N frames (docs and tests); the saved window layout is then neither read nor written
// --capture <png>     with --frames: save the last frame
// --size <w>x<h>      the window's size at 100% display scale (screen checks of narrow windows)
// --ui-scale <percent> the size of text and controls for this run, whatever the app's setting says
// --lang ko|en        the language of this run only, the suite setting stays as it is
// --select <name>     what to select on start (each app decides what a name is)
// --command <name>    run the named command (Commands.h) once the screen is up; may repeat
// --click <x>,<y>     with --frames: click there, --press <key> ("Enter", "Ctrl+Z"): press it; one after another, 12 frames
//                     apart from frame 8 on (screen checks of menus, popups and dialogs)
// --palette <text>    open the command palette with this text (screen checks)
struct CommonArgs {
    long frames = 0;
    std::string capture, lang, select;
    int width = 0, height = 0; // --size; 0: the app's own
    float uiScale = 0.0f;      // --ui-scale as a factor; 0: the app's own
    std::vector<std::string> commands;
    std::optional<std::string> palette;
    std::vector<std::string> inputs; // "x,y" or a key, in order
    void sendInputs(long frame) const; // before ImGui::NewFrame (runSdlApp does)
    // True when argv[i] was one of these (i then points at its value)
    bool take(int& i, int argc, char** argv);
    // Where the app keeps the user's files (shortcuts, recent picks): prefDir, empty in a --frames run, which reads none
    std::string userDir(const char* app) const;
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
