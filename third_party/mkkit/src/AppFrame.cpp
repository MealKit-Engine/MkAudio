#include "mkkit/AppFrame.h"

#include <SDL3/SDL.h>

#include <cstdlib>
#include <cstring>

static_assert(SDL_VERSION == SDL_VERSIONNUM(3, 4, 18), "MkKit is pinned to SDL 3.4.18 (README \"Versions the host provides\")");

namespace mkkit {

bool CommonArgs::take(int& i, int argc, char** argv) {
    if (i + 1 >= argc) return false;
    if (std::strcmp(argv[i], "--frames") == 0) frames = std::strtol(argv[++i], nullptr, 10);
    else if (std::strcmp(argv[i], "--capture") == 0) capture = argv[++i];
    else if (std::strcmp(argv[i], "--lang") == 0) lang = argv[++i];
    else if (std::strcmp(argv[i], "--select") == 0) select = argv[++i];
    else if (std::strcmp(argv[i], "--command") == 0) commands.emplace_back(argv[++i]);
    else if (std::strcmp(argv[i], "--palette") == 0) palette = argv[++i];
    else return false;
    return true;
}

std::string CommonArgs::userDir(const char* app) const { return frames == 0 ? prefDir(app) : std::string(); }

std::string prefDir(const char* app) {
    std::string dir;
    if (char* pref = SDL_GetPrefPath("MealKit", app)) {
        dir = pref;
        SDL_free(pref);
    }
    return dir;
}

const Fonts& createContext(const ContextDesc& desc) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (desc.docking) io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    static std::string ini; // Dear ImGui keeps the pointer
    if (!desc.keepLayout) {
        io.IniFilename = nullptr;
    } else if (!desc.layoutDir.empty()) {
        ini = desc.layoutDir + "imgui.ini";
        io.IniFilename = ini.c_str();
    }
    applyStyle(desc.scale, desc.screen);
    const char* base = SDL_GetBasePath(); // the host copies the icon font beside the executable
    return loadFonts(std::string(base ? base : "") + "FluentSystemIcons-Regular.ttf");
}

} // namespace mkkit
