#include "mkkit/Launch.h"

#include <SDL3/SDL.h>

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

} // namespace mkkit
