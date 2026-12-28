#include "mkkit/Launch.h"

#include <mkcontract/Files.h>
#include <mkcontract/Tool.h>

#include <SDL3/SDL.h>

#include <algorithm>
#include <string_view>

namespace mkkit {

bool launch(const std::vector<std::string>& args, std::string& error) {
    std::vector<const char*> argv;
    for (const std::string& a : args) argv.push_back(a.c_str());
    argv.push_back(nullptr);
    SDL_Process* process = SDL_CreateProcess(argv.data(), false);
    if (!process) {
        error = SDL_GetError();
        return false;
    }
    SDL_DestroyProcess(process); // it keeps running
    return true;
}

bool openFile(const std::string& project, const std::string& file, std::string& error) {
    constexpr std::string_view assets = "assets/";
    const std::string extension = mkcontract::utf8Of(mkcontract::pathOf(file).extension());
    for (const mkcontract::ToolManifest& t : mkcontract::findTools(mkcontract::toolSearchRoots())) {
        if (extension.empty() || std::find(t.opens.begin(), t.opens.end(), extension) == t.opens.end()) continue;
        const std::string asset = file.starts_with(assets) ? file.substr(assets.size()) : file;
        if (launch({t.exe, "--project", project, "--file", asset}, error)) return true;
    }
    const std::string path = mkcontract::joinPath(project, file);
    if (SDL_OpenURL(((path[0] != '/' ? "file:///" : "file://") + path).c_str())) return true;
    error = SDL_GetError();
    return false;
}

} // namespace mkkit
