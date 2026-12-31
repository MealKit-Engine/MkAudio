#include "mkkit/SdlApp.h"

#include "mkkit/AssetDrag.h"
#include "mkkit/Caption.h"
#include "mkkit/Crash.h"
#include "mkkit/IdleLoop.h"
#include "mkkit/KitText.h"
#include "mkkit/Style.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>

namespace mkkit {

int runSdlApp(const SdlAppDesc& desc, const CommonArgs& args, const SdlAppHooks& hooks) {
    const std::string crashReport = desc.layoutName ? installCrashReports(desc.title, desc.version, args.userDir(desc.layoutName)) : std::string();
    preferVideoDriver(args);
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return 1;
    }
    startLook(args);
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
    Uint64 last = SDL_GetPerformanceCounter();
    std::string shownTitle;
    long frame = 0;
    bool running = true;
    const auto quit = [&] {
        if (hooks.requestQuit) hooks.requestQuit();
        else running = false;
    };
    IdleLoop idle;
    const bool rests = args.frames == 0 && !goldenRun(); // automated runs draw as fast as they can
    while (running) {
        if (rests)
            if (const int ms = idle.pause(static_cast<double>(SDL_GetTicks()) / 1000.0, (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0))
                SDL_WaitEventTimeout(nullptr, ms);
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            idle.input();
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_WINDOW_MOUSE_ENTER) expectAssetDrop();
            if (hooks.event) hooks.event(event);
            if (event.type == SDL_EVENT_QUIT) quit();
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == SDL_GetWindowID(window)) quit();
        }
        if (!running) break;
        if (const std::vector<std::string> files = takeAssetDrop(); !files.empty() && hooks.event) { // as if the file manager had dropped them
            SDL_Event drop{};
            drop.drop.windowID = SDL_GetWindowID(window);
            SDL_GetMouseState(&drop.drop.x, &drop.drop.y);
            const auto send = [&](Uint32 type, const char* data) {
                drop.type = type;
                drop.drop.data = data;
                hooks.event(drop);
            };
            send(SDL_EVENT_DROP_BEGIN, nullptr);
            for (const std::string& file : files) send(SDL_EVENT_DROP_FILE, file.c_str());
            send(SDL_EVENT_DROP_COMPLETE, nullptr);
        }
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) {
            SDL_Delay(50);
            continue;
        }
        const Uint64 now = SDL_GetPerformanceCounter();
        const double dt = goldenRun() ? 1.0 / 60.0 : static_cast<double>(now - last) / static_cast<double>(SDL_GetPerformanceFrequency());
        last = now;

        updateLook(window, args, desc.screen, hooks.uiScale ? hooks.uiScale() : 0.0f);
        if (goldenRun()) ImGui::GetStyle().AntiAliasedLinesUseTex = false; // the software renderer loses thin textured quads
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        if (goldenRun()) io.DeltaTime = static_cast<float>(dt);
        args.sendInputs(frame);
        ImGui::NewFrame();
        updateAssetDrag();
        hooks.frame(dt);
        ImGui::Render();
        if (rests) idle.drawn(drawDataHash(*ImGui::GetDrawData()), hooks.still && hooks.still());
        if (hooks.done && hooks.done()) running = false;

        if (hooks.title) {
            const std::string title = hooks.title();
            if (title != shownTitle) {
                SDL_SetWindowTitle(window, title.c_str());
                shownTitle = title;
            }
        }
        SDL_SetRenderScale(renderer, io.DisplayFramebufferScale.x, io.DisplayFramebufferScale.y);
        const unsigned gutter = colors().gray[1];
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
