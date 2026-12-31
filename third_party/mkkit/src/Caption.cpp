#include "mkkit/Caption.h"

#include "mkkit/Style.h"

#include <SDL3/SDL.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#endif

namespace mkkit {

bool setWindowIcon(SDL_Window* window, const void* png, size_t size) {
#if defined(_WIN32)
    (void)window, (void)png, (void)size;
    return false;
#else
    if (!window || !png || size == 0) return false;
    SDL_Surface* surface = SDL_LoadPNG_IO(SDL_IOFromConstMem(png, size), true);
    if (!surface) return false;
    const bool ok = SDL_SetWindowIcon(window, surface);
    SDL_DestroySurface(surface);
    return ok;
#endif
}

void applyDarkCaption(SDL_Window* window) {
#if defined(_WIN32)
    HWND hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) return;
    const BOOL dark = colors().light ? FALSE : TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    const unsigned gutter = colors().gray[1];
    const COLORREF caption = RGB((gutter >> 16) & 0xFF, (gutter >> 8) & 0xFF, gutter & 0xFF);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
#else
    (void)window;
#endif
}

} // namespace mkkit
