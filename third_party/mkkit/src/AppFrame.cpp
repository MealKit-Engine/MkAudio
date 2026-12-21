#include "mkkit/AppFrame.h"

#include <SDL3/SDL.h>

#include <cstdio>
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
    else if (std::strcmp(argv[i], "--click") == 0 || std::strcmp(argv[i], "--press") == 0) inputs.emplace_back(argv[++i]);
    else if (std::strcmp(argv[i], "--palette") == 0) palette = argv[++i];
    else return false;
    return true;
}

void CommonArgs::sendInputs(long frame) const {
    constexpr long kFirst = 8, kEach = 12;
    if (frames <= 0 || frame < kFirst) return;
    const long step = (frame - kFirst) % kEach;
    const std::size_t index = static_cast<std::size_t>((frame - kFirst) / kEach);
    if (index >= inputs.size()) return;
    ImGuiIO& io = ImGui::GetIO();
    const std::string& input = inputs[index];
    float x = 0.0f, y = 0.0f;
    if (std::sscanf(input.c_str(), "%f,%f", &x, &y) == 2) {
        if (step == 0) io.AddMousePosEvent(x, y);
        else if (step == 3 || step == 5) io.AddMouseButtonEvent(0, step == 3);
        return;
    }
    if (step != 3 && step != 5) return;
    std::string name = input;
    if (name.rfind("Ctrl+", 0) == 0) {
        io.AddKeyEvent(ImGuiMod_Ctrl, step == 3);
        name.erase(0, 5);
    }
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key)
        if (name == ImGui::GetKeyName(static_cast<ImGuiKey>(key))) io.AddKeyEvent(static_cast<ImGuiKey>(key), step == 3);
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
