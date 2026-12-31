#pragma once

// The window of a suite app that draws with SDL_Renderer: SDL, the window (dark title bar, centered), the Dear ImGui
// context (AppFrame.h) and backends, the event and frame loop, --frames/--capture, and shutdown in order. Link
// mkkit_sdl_app; the host's Dear ImGui library has backends/imgui_impl_sdlrenderer3.cpp. SDL_main stays in the app's main.
#include "AppFrame.h"

#include <SDL3/SDL.h>

#include <functional>
#include <string>

namespace mkkit {

struct SdlAppDesc {
    const char* title = "";
    int width = 1280, height = 800;    // at 100% display scale
    Screen screen = Screen::Work;
    bool docking = false;
    const char* layoutName = nullptr;  // prefDir folder of the saved window layout; nullptr: no layout to save
    const void* iconPng = nullptr;     // app icon PNG for the window outside Windows (Caption.h setWindowIcon); nullptr: none
    size_t iconPngSize = 0;
    const char* version = "";          // of the app, for its crash reports (Crash.h), which need layoutName too
};

struct SdlAppHost {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    bool iconFont = false;
    std::string crashReport; // of a crash since the last start, for crashNotice (CrashNotice.h); empty: none
};

// All optional except frame
struct SdlAppHooks {
    std::function<void(SDL_Window*)> beforeShow;      // window placement
    std::function<void(SDL_Window*)> shown;
    std::function<void(const SdlAppHost&)> start;     // fonts and backends are ready
    std::function<void(const SDL_Event&)> event;      // every event, after Dear ImGui saw it; assets dragged here from another tool come as SDL_EVENT_DROP_FILE
    std::function<void()> requestQuit;                // close button or quit event; default: leave
    std::function<bool()> done;                       // asked after each frame was built; true: leave
    std::function<void(double)> frame;                // builds the screen; the argument is seconds since the last one
    std::function<float()> uiScale;                   // a scale of the app's own instead of the user's (Appearance.h); usually left empty
    std::function<std::string()> title;               // the window title when it changes
    std::function<bool()> still;                      // true: nothing goes on that the Dear ImGui drawing wouldn't show (a preview in a texture of its own, a sound):
                                                      // while the picture stays the same the window then makes 10 frames a second instead of all (IdleLoop.h)
    std::function<void()> stop;                       // before the backends shut down
};

// Returns the process exit code
int runSdlApp(const SdlAppDesc& desc, const CommonArgs& args, const SdlAppHooks& hooks);

} // namespace mkkit
