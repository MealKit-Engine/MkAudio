#pragma once

// Project icons as SDL_Renderer textures (mkkit_sdl_app), for ProjectPicker::icon.
#include "Launch.h"

#include <mkcontract/Project.h>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <map>
#include <string>
#include <vector>

namespace mkkit {

// Each project's PNG (mkcontract::projectIconFile), loaded once; the MealKit logo for a project without one
class ProjectIcons {
public:
    ProjectIcons() = default;
    ProjectIcons(const ProjectIcons&) = delete;
    ProjectIcons& operator=(const ProjectIcons&) = delete;
    ~ProjectIcons() { clear(); }
    void setRenderer(SDL_Renderer* renderer) { m_renderer = renderer; }
    ImTextureID get(const mkcontract::ProjectInfo& project); // 0: neither could be loaded
    void forget(const std::string& directory);               // the icon changed: load it again
    void clear();                                            // before the renderer goes

private:
    SDL_Texture* load(SDL_Surface* surface);
    SDL_Renderer* m_renderer = nullptr;
    std::map<std::string, SDL_Texture*> m_icons; // by directory; null: the logo
    SDL_Texture* m_logo = nullptr;
    bool m_logoTried = false;
};

} // namespace mkkit
