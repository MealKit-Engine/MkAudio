#pragma once

// Small pictures of files, read on another thread and kept (AssetPicker.h). Works with every Dear ImGui backend that has textures of
// 1.92 (ImGuiBackendFlags_RendererHasTextures): SDL_Renderer and mkrhi both do.
#include <imgui.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mkkit {

struct Pixels {
    int width = 0, height = 0;
    std::vector<unsigned char> rgba; // 4 bytes a pixel, not premultiplied
};

class Thumbnails {
public:
    // Reads a file into pixels, false when it can't; called on the other thread. Set it before the first get. The kit has one for PNG and BMP
    // (FileDialog.h sdlDecodePicture); a tool with stb_image gives its own for JPG and TGA
    std::function<bool(const std::string& file, Pixels& out)> decode;
    int size = 192; // the longer side; larger pictures are made smaller

    Thumbnails();
    ~Thumbnails();
    Thumbnails(const Thumbnails&) = delete;
    Thumbnails& operator=(const Thumbnails&) = delete;

    // The picture, or an empty reference while it is read and when it can't be. A file that changed on disk is read again.
    // pixels: its size here. Call only for what is on screen: the ones not asked for the longest go when there are too many
    ImTextureRef get(const std::string& file, ImVec2* pixels = nullptr);
    void clear(); // another project was opened

private:
    struct State;
    std::unique_ptr<State> m;
};
// Averages down to at most `size` on the longer side; smaller pictures stay
void shrink(Pixels& picture, int size);

} // namespace mkkit
