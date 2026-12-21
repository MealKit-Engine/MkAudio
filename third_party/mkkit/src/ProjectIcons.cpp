#include "mkkit/ProjectIcons.h"

#include "mkkit/Projects.h"

namespace mkkit {

SDL_Texture* ProjectIcons::load(SDL_Surface* surface) {
    if (!surface) return nullptr;
    SDL_Texture* texture = SDL_CreateTextureFromSurface(m_renderer, surface);
    if (texture) SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    SDL_DestroySurface(surface);
    return texture;
}

ImTextureID ProjectIcons::get(const mkcontract::ProjectInfo& project) {
    if (!m_renderer) return ImTextureID{};
    auto found = m_icons.find(project.directory);
    if (found == m_icons.end()) {
        const std::string file = mkcontract::projectIconFile(project);
        found = m_icons.emplace(project.directory, file.empty() ? nullptr : load(SDL_LoadPNG(file.c_str()))).first;
    }
    if (found->second) return reinterpret_cast<ImTextureID>(found->second);
    if (!m_logoTried) {
        m_logoTried = true;
        const PngBytes logo = projectLogoPng();
        m_logo = load(SDL_LoadPNG_IO(SDL_IOFromConstMem(logo.data, logo.size), true));
    }
    return reinterpret_cast<ImTextureID>(m_logo);
}

void ProjectIcons::forget(const std::string& directory) {
    const auto found = m_icons.find(directory);
    if (found == m_icons.end()) return;
    if (found->second) SDL_DestroyTexture(found->second);
    m_icons.erase(found);
}

void ProjectIcons::clear() {
    for (auto& [directory, texture] : m_icons)
        if (texture) SDL_DestroyTexture(texture);
    m_icons.clear();
    if (m_logo) SDL_DestroyTexture(m_logo);
    m_logo = nullptr;
    m_logoTried = false;
}

} // namespace mkkit
