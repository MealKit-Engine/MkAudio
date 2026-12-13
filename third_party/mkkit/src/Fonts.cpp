#include "mkkit/Fonts.h"

#include <filesystem>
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

bool exists(const std::string& utf8) {
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::path(std::u8string(utf8.begin(), utf8.end())), ec);
}

ImFont* addFirst(Candidates files, float size, bool merge) {
    for (const FontFile& file : files) {
        if (!exists(file.path)) continue;
        ImFontConfig config;
        config.MergeMode = merge;
        config.FontNo = static_cast<ImU32>(file.face);
        config.GlyphExcludeRanges = kPrivateUse;
        if (ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(file.path, size, &config)) return font;
    }
    return nullptr;
}

// Pretendard as the host ships it: beside the icon font (a tool's folder, beside the executable) or in
// third_party/pretendard next to the icon font's folder (the engine editor). Empty: not there
std::string bundled(const std::string& iconFont, const char* name) {
    if (iconFont.empty()) return {};
    const std::filesystem::path folder = std::filesystem::path(std::u8string(iconFont.begin(), iconFont.end())).parent_path();
    for (const std::filesystem::path& candidate : {folder / name, folder.parent_path() / "pretendard" / name}) {
        const std::u8string utf8 = candidate.u8string();
        std::string path(utf8.begin(), utf8.end());
        if (exists(path)) return path;
    }
    return {};
}

// The bundled font, else the system's Latin one. The system's Korean font is merged behind either (Hanja and the like)
ImFont* addText(const std::string& own, Candidates system, float size) {
    ImFont* font = nullptr;
    if (!own.empty()) font = addFirst({{own.c_str()}}, size, false);
    if (!font) font = addFirst(system, size, false);
    return font;
}

// Merged into the font added last
bool addIcons(const std::string& path, float size) {
    if (path.empty() || !exists(path)) return false;
    ImFontConfig config;
    config.MergeMode = true;
    config.GlyphOffset = ImVec2(0.0f, 2.0f); // centers the 20 px icon grid on Korean text lines
    return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size + 1.0f, &config) != nullptr;
}

} // namespace

const Fonts& loadFonts(const std::string& iconFont, float size) {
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
    // Debian/Ubuntu paths first, then Arch (noto-fonts: /usr/share/fonts/noto, noto-fonts-cjk: /usr/share/fonts/noto-cjk,
    // ttf-dejavu: /usr/share/fonts/TTF) and Fedora (/usr/share/fonts/google-noto*)
    const Candidates latin = {{"/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf"},
                              {"/usr/share/fonts/noto/NotoSans-Regular.ttf"},
                              {"/usr/share/fonts/google-noto/NotoSans-Regular.ttf"},
                              {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"},
                              {"/usr/share/fonts/TTF/DejaVuSans.ttf"}};
    const Candidates korean = {{"/usr/share/fonts/truetype/nanum/NanumGothic.ttf"},
                               {"/usr/share/fonts/nanum/NanumGothic.ttf"},
                               {"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", 1},
                               {"/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc", 1},
                               {"/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc", 1}};
    const Candidates latinStrong = {{"/usr/share/fonts/truetype/noto/NotoSans-SemiBold.ttf"},
                                    {"/usr/share/fonts/noto/NotoSans-SemiBold.ttf"},
                                    {"/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf"},
                                    {"/usr/share/fonts/noto/NotoSans-Bold.ttf"},
                                    {"/usr/share/fonts/google-noto/NotoSans-Bold.ttf"},
                                    {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"},
                                    {"/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"}};
    const Candidates koreanStrong = {{"/usr/share/fonts/truetype/nanum/NanumGothicBold.ttf"},
                                     {"/usr/share/fonts/nanum/NanumGothicBold.ttf"},
                                     {"/usr/share/fonts/opentype/noto/NotoSansCJK-Bold.ttc", 1},
                                     {"/usr/share/fonts/noto-cjk/NotoSansCJK-Bold.ttc", 1},
                                     {"/usr/share/fonts/google-noto-cjk/NotoSansCJK-Bold.ttc", 1}};
#endif
    g_fonts = {};
    g_fonts.regular = addText(bundled(iconFont, "Pretendard-Regular.ttf"), latin, size);
    if (!g_fonts.regular) {
        ImFontConfig config;
        config.SizePixels = size;
        g_fonts.regular = ImGui::GetIO().Fonts->AddFontDefaultVector(&config);
    }
    addFirst(korean, size, true);
    g_fonts.icons = addIcons(iconFont, size);
    g_fonts.semibold = addText(bundled(iconFont, "Pretendard-SemiBold.ttf"), latinStrong, size);
    if (g_fonts.semibold) {
        addFirst(koreanStrong, size, true);
        addIcons(iconFont, size);
    } else {
        g_fonts.semibold = g_fonts.regular;
    }
    return g_fonts;
}

const Fonts& fonts() { return g_fonts; }

} // namespace mkkit
