#pragma once

// Screen text (engine docs/TOOL_DESIGN.md section 4 "Text"): English is in the code, the Korean in each app's table. The kit
// holds the current language (shared by everything in the process, see Language.h for the suite setting); an app declares its
// own tr()/trf()/hasTranslation() over its table:
//
//   // Strings.h                              // Strings.cpp
//   namespace mkfoo { MKKIT_APP_STRINGS }     namespace mkfoo { namespace { constexpr mkkit::Translation kKorean[] = {...}; }
//                                              const mkkit::Strings kStrings(kKorean); }
#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>

namespace mkkit {

struct Language {
    const char* code; // editor_settings.txt value
    const char* name; // in its own language, so anyone finds theirs in the list whatever the current language is
};
inline constexpr Language kLanguages[] = {{"ko", "\xED\x95\x9C\xEA\xB5\xAD\xEC\x96\xB4"}, {"en", "English"}}; // 한국어

void setLanguage(const std::string& code); // anything but "en" is Korean, like MealKit Manager
const char* language();                    // "ko" or "en"

// Marks text in a static table for the Korean table and its test; the code calls tr() on it where it is shown
constexpr const char* trn(const char* english) { return english; }
std::string format(const char* format, ...); // printf into a string (up to 2047 bytes)

struct Translation {
    const char* en;
    const char* ko;
};

class Strings {
public:
    template <std::size_t N>
    explicit Strings(const Translation (&korean)[N]) : Strings(korean, N) {}
    Strings(const Translation* korean, std::size_t count);

    const char* tr(const char* english) const;  // the text in the current language (the English itself when it has no line)
    bool has(const char* english) const;        // tests: whether the Korean table has this line

private:
    std::unordered_map<std::string_view, const char*> m_korean;
};

} // namespace mkkit

#define MKKIT_APP_STRINGS                                                                                      \
    using mkkit::Language;                                                                                     \
    using mkkit::kLanguages;                                                                                   \
    using mkkit::language;                                                                                     \
    using mkkit::setLanguage;                                                                                  \
    using mkkit::trn;                                                                                          \
    extern const mkkit::Strings kStrings;                                                                      \
    inline const char* tr(const char* english) { return kStrings.tr(english); }                                \
    template <class... Args>                                                                                   \
    std::string trf(const char* english, Args... args) { return mkkit::format(kStrings.tr(english), args...); } \
    inline bool hasTranslation(const char* english) { return kStrings.has(english); }
