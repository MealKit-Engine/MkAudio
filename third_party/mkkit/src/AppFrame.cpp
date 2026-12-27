#include "mkkit/AppFrame.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

static_assert(SDL_VERSION == SDL_VERSIONNUM(3, 4, 18), "MkKit is pinned to SDL 3.4.18 (README \"Versions the host provides\")");

namespace mkkit {

bool CommonArgs::take(int& i, int argc, char** argv) {
    if (i + 1 >= argc) return false;
    if (std::strcmp(argv[i], "--frames") == 0) frames = std::strtol(argv[++i], nullptr, 10);
    else if (std::strcmp(argv[i], "--capture") == 0) capture = argv[++i];
    else if (std::strcmp(argv[i], "--size") == 0) std::sscanf(argv[++i], "%dx%d", &width, &height);
    else if (std::strcmp(argv[i], "--ui-scale") == 0) uiScale = clampUiScale(static_cast<float>(std::atof(argv[++i])) / 100.0f);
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
    ImGuiIO& io = ImGui::GetIO();
    float x = 0.0f, y = 0.0f;
    // Every frame, and on after the last one: the SDL backend reports where the real mouse is each frame
    for (std::size_t i = std::min(index + 1, inputs.size()); i-- > 0;)
        if (std::sscanf(inputs[i].c_str(), "%f,%f", &x, &y) == 2) {
            io.AddMousePosEvent(x, y);
            break;
        }
    if (index >= inputs.size()) return;
    const std::string& input = inputs[index];
    if (std::sscanf(input.c_str(), "%f,%f", &x, &y) == 2) {
        if (step == 3 || step == 5) io.AddMouseButtonEvent(0, step == 3);
        return;
    }
    if (step != 3 && step != 5) return;
    std::string name = input;
    for (const auto& [prefix, mod] : {std::pair{"Ctrl+", ImGuiMod_Ctrl}, {"Shift+", ImGuiMod_Shift}, {"Alt+", ImGuiMod_Alt}})
        if (name.rfind(prefix, 0) == 0) {
            io.AddKeyEvent(mod, step == 3);
            name.erase(0, std::strlen(prefix));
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
