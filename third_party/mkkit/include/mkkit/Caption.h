#pragma once

struct SDL_Window;

namespace mkkit {

// Dark title bar in gray 1, the gutter color (engine docs/TOOL_DESIGN.md section 5). Windows only; ignored where unsupported
void applyDarkCaption(SDL_Window* window);

} // namespace mkkit
