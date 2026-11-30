#include "mkkit/Fonts.h"

#include <SDL3/SDL.h>

#include <initializer_list>
#include <string>

namespace mkkit {
namespace {

struct FontFile {
    const char* path;
    int face = 0;
};
using Candidates = std::initializer_list<FontFile>;

Fonts g_fonts;

// The text fonts leave the Private Use Area to the icon font: system fonts (DejaVu, Nanum) have their own glyphs there that
// would win the merge
constexpr ImWchar kPrivateUse[] = {0xE000, 0xF8FF, 0};

ImFont* addFirst(Candidates files, float size, bool merge) {
    for (const FontFile& file : files) {
        if (!SDL_GetPathInfo(file.path, nullptr)) continue;
        ImFontConfig config;
        config.MergeMode = merge;
        config.FontNo = static_cast<ImU32>(file.face);
        config.GlyphExcludeRanges = kPrivateUse;
        if (ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(file.path, size, &config)) return font;
    }
    return nullptr;
}

// Merged into the font added last
bool addIcons(float size) {
    const char* base = SDL_GetBasePath();
    const std::string path = std::string(base ? base : "") + "FluentSystemIcons-Regular.ttf";
    if (!SDL_GetPathInfo(path.c_str(), nullptr)) return false;
    ImFontConfig config;
    config.MergeMode = true;
    config.GlyphOffset = ImVec2(0.0f, 2.0f); // centers the 20 px icon grid on Korean text lines
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size + 1.0f, &config) != nullptr;
}

} // namespace

const Fonts& loadFonts(float size) {
#if defined(_WIN32)
    const Candidates latin = {{"C:\\Windows\\Fonts\\segoeui.ttf"}};
    const Candidates korean = {{"C:\\Windows\\Fonts\\malgun.ttf"}};
    const Candidates latinStrong = {{"C:\\Windows\\Fonts\\seguisb.ttf"}};
    const Candidates koreanStrong = {{"C:\\Windows\\Fonts\\malgunbd.ttf"}};
#elif defined(__APPLE__)
    const Candidates latin = {{"/System/Library/Fonts/Supplemental/Arial.ttf"}};
    const Candidates korean = {{"/System/Library/Fonts/AppleSDGothicNeo.ttc"}};
    const Candidates latinStrong = {{"/System/Library/Fonts/Supplemental/Arial Bold.ttf"}};
    const Candidates koreanStrong = {{"/System/Library/Fonts/AppleSDGothicNeo.ttc"}};
#else
    // Noto Sans CJK is a collection: face 1 is its Korean one
    const Candidates latin = {{"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf"}, {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"}};
    const Candidates korean = {{"/usr/share/fonts/truetype/nanum/NanumGothic.ttf"}, {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 1}};
    const Candidates latinStrong = {{"/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf"},
                                    {"/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"},
                                    {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"}};
    const Candidates koreanStrong = {{"/usr/share/fonts/truetype/nanum/NanumGothicBold.ttf"}, {"/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc", 1}};
#endif
    g_fonts = {};
    g_fonts.regular = addFirst(latin, size, false);
    if (!g_fonts.regular) {
        ImFontConfig config;
        config.SizePixels = size;
        g_fonts.regular = ImGui::GetIO().Fonts->AddFontDefaultVector(&config);
    }
    addFirst(korean, size, true);
    g_fonts.icons = addIcons(size);
    g_fonts.semibold = addFirst(latinStrong, size, false);
    if (g_fonts.semibold) {
        addFirst(koreanStrong, size, true);
        addIcons(size);
    } else {
        g_fonts.semibold = g_fonts.regular;
    }
    return g_fonts;
}

const Fonts& fonts() { return g_fonts; }

} // namespace mkkit
