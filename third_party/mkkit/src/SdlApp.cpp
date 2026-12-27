#include "mkkit/SdlApp.h"

#include "mkkit/Caption.h"
#include "mkkit/Crash.h"
#include "mkkit/Tokens.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

namespace mkkit {

int runSdlApp(const SdlAppDesc& desc, const CommonArgs& args, const SdlAppHooks& hooks) {
    const std::string crashReport = desc.layoutName ? installCrashReports(desc.title, desc.version, args.userDir(desc.layoutName)) : std::string();
#if defined(__linux__)
    // Prefer X11/XWayland on Linux, matching MkRender's Vulkan surface and giving window
    // managers a consistent native decoration path on Wayland desktops, while keeping Wayland fallback.
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    const float scale = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    const int width = args.width > 0 ? args.width : desc.width, height = args.height > 0 ? args.height : desc.height;
    SDL_Window* window = SDL_CreateWindow(desc.title, static_cast<int>(width * scale), static_cast<int>(height * scale),
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        SDL_Log("Cannot create the window: %s", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    setWindowIcon(window, desc.iconPng, desc.iconPngSize);
    if (hooks.beforeShow) hooks.beforeShow(window);
    applyDarkCaption(window);
    SDL_ShowWindow(window);
    if (hooks.shown) hooks.shown(window);

    ContextDesc context;
    context.screen = desc.screen;
    context.docking = desc.docking;
    context.keepLayout = desc.layoutName && args.frames == 0;
    if (context.keepLayout) context.layoutDir = prefDir(desc.layoutName);
    context.scale = scale;
    const Fonts& fonts = createContext(context);
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
    if (hooks.start) hooks.start({window, renderer, fonts.icons, crashReport});

    ImGuiIO& io = ImGui::GetIO();
    constexpr unsigned gutter = tokens::kGray[1];
    Uint64 last = SDL_GetPerformanceCounter();
    std::string shownTitle;
    float shownScale = scale; // createContext applied it
    long frame = 0;
    bool running = true;
    const auto quit = [&] {
        if (hooks.requestQuit) hooks.requestQuit();
        else running = false;
    };
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (hooks.event) hooks.event(event);
            if (event.type == SDL_EVENT_QUIT) quit();
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) quit();
        }
        if (!running) break;
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(10);
            continue;
        }
        const Uint64 now = SDL_GetPerformanceCounter();
        const double dt = static_cast<double>(now - last) / static_cast<double>(SDL_GetPerformanceFrequency());
        last = now;

        const float wanted = scale * (args.uiScale > 0.0f ? args.uiScale : hooks.uiScale ? clampUiScale(hooks.uiScale()) : 1.0f);
        if (wanted != shownScale) {
            applyStyle(wanted, desc.screen);
            shownScale = wanted;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        args.sendInputs(frame);
        ImGui::NewFrame();
        hooks.frame(dt);
        ImGui::Render();
        if (hooks.done && hooks.done()) running = false;

        if (hooks.title) {
            const std::string title = hooks.title();
            if (title != shownTitle) {
                SDL_SetWindowTitle(window, title.c_str());
                shownTitle = title;
            }
        }
        SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        SDL_SetRenderDrawColor(renderer, (gutter >> 16) & 0xFF, (gutter >> 8) & 0xFF, gutter & 0xFF, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        if (args.frames > 0 && ++frame >= args.frames) {
            if (!args.capture.empty()) {
                SDL_Surface* shot = SDL_RenderReadPixels(renderer, nullptr);
                if (!shot || !SDL_SavePNG(shot, args.capture.c_str())) SDL_Log("Cannot save %s: %s", args.capture.c_str(), SDL_GetError());
                SDL_DestroySurface(shot);
            }
            running = false;
        }
        SDL_RenderPresent(renderer);
    }

    if (hooks.stop) hooks.stop();
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

} // namespace mkkit
