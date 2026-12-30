// mkkit_golden_compare <approved.png> <now.png> <difference.png> <percent>   (Golden.cmake)
// A pixel differs when no pixel of the other picture within one step has nearly its color: edges of letters may move a little between
// compilers and systems, a missing button or another color may not. Exit code 0: at most <percent> of the pixels differ
#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr int kNear = 40; // of 255, the channel that differs most

SDL_Surface* load(const char* file) {
    SDL_Surface* read = SDL_LoadPNG(file);
    SDL_Surface* out = read ? SDL_ConvertSurface(read, SDL_PIXELFORMAT_RGBA32) : nullptr;
    SDL_DestroySurface(read);
    if (!out) std::printf("Cannot read %s: %s\n", file, SDL_GetError());
    return out;
}
const Uint8* at(const SDL_Surface* s, int x, int y) { return static_cast<const Uint8*>(s->pixels) + static_cast<size_t>(y) * static_cast<size_t>(s->pitch) + static_cast<size_t>(x) * 4; }
bool near(const Uint8* a, const Uint8* b) { return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])}) <= kNear; }
bool found(const SDL_Surface* in, const Uint8* color, int x, int y) {
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (x + dx >= 0 && y + dy >= 0 && x + dx < in->w && y + dy < in->h && near(color, at(in, x + dx, y + dy))) return true;
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 5) return std::printf("usage: %s <approved.png> <now.png> <difference.png> <percent>\n", argv[0]), 2;
    SDL_Surface *a = load(argv[1]), *b = load(argv[2]);
    if (!a || !b) return 2;
    if (a->w != b->w || a->h != b->h) return std::printf("Another size: approved %d x %d, now %d x %d\n", a->w, a->h, b->w, b->h), 1;
    long long differ = 0;
    SDL_Surface* out = SDL_DuplicateSurface(b);
    for (int y = 0; y < a->h; ++y)
        for (int x = 0; x < a->w; ++x) {
            const bool same = found(b, at(a, x, y), x, y) && found(a, at(b, x, y), x, y);
            differ += same ? 0 : 1;
            Uint8* p = const_cast<Uint8*>(at(out, x, y));
            if (same) p[0] = static_cast<Uint8>(p[0] / 3), p[1] = static_cast<Uint8>(p[1] / 3), p[2] = static_cast<Uint8>(p[2] / 3);
            else p[0] = 255, p[1] = 40, p[2] = 40;
        }
    const double percent = 100.0 * static_cast<double>(differ) / (static_cast<double>(a->w) * a->h);
    std::printf("%.3f%% of the pixels differ (%s%% allowed)\n", percent, argv[4]);
    const bool ok = percent <= std::atof(argv[4]);
    if (!ok) SDL_SavePNG(out, argv[3]);
    return ok ? 0 : 1;
}
