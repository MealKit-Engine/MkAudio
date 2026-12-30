#pragma once

#include <cstddef>

struct SDL_Window;

namespace mkkit {

// The title bar in gray 1 of the current theme, the gutter color: dark, except in the light theme (engine docs/TOOL_DESIGN.md section 5). Windows only; ignored where unsupported
void applyDarkCaption(SDL_Window* window);

// The app icon on the window (engine docs/TOOL_DESIGN.md section 5): a PNG, usually the app's tool/res/<App>.png embedded with
// mkkit_embed_file. Not on Windows, where the window takes the exe's icon resource 1 at every size; false if it isn't set
bool setWindowIcon(SDL_Window* window, const void* png, size_t size);

} // namespace mkkit
