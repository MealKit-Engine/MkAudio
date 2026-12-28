#pragma once

// Screen text (engine docs/TOOL_DESIGN.md section 4 "Text"): English is in the code, every other language is a file
// strings/<code>.txt, read at start. A file added to the folder is a language more; nothing in code lists them.
//
//   # MkFoo's screen text in Korean
//   #name = 한국어                      the language's name, in that language
//   Save = 저장                         "English text = translation"; \n new line, \t tab, \\ backslash, \= an equals sign after a space
//   %d files = 파일 %d개                printf formats in the order of the English (a line where they differ is left out)
//
// It is the format of the engine's engine/res/strings/<code>.txt. Read, first one wins line by line:
//   <program's folder>/strings          the app's own (CMake mkkit_app_strings copies and installs them)
//   <program's folder>/strings/mkkit    the kit's own text
//   <user folder>/languages             language packs MkManager installed, for the editor and all tools
// The current language is one for everything in the process; see Language.h for the suite setting. An app takes tr()/trf()/
// trn() into its namespace: namespace mkfoo { MKKIT_APP_STRINGS }
#include <string>
#include <string_view>
#include <vector>

namespace mkkit {

struct Language {
    std::string code; // file name and editor_settings.txt value: "ko", "pt-BR"
    std::string name; // in its own language, so anyone finds theirs in the list whatever the current language is
};
const std::vector<Language>& languages(); // the files found, by code, then English

bool setLanguage(const std::string& code); // a code there is no file for: English and false
const char* language();                    // the current one's code; English before the first setLanguage
// The language for someone who reads these ("ko-KR", "en-US"), most wanted first; English when there is none of them
std::string matchLanguage(const std::vector<std::string>& wanted);

// The folders above are read on the first use of any of these. loadStrings reads other ones (tests, the engine editor);
// reloadStrings the same ones again (a pack was installed). Text that tr() returned stays valid
void loadStrings(const std::vector<std::string>& folders);
void reloadStrings();
// Language files inside the program (mkkit_embed_file), for lines no folder has: MkManager, whose older versions update it
// without the strings folder. The text has to stay valid
struct EmbeddedStrings {
    std::string code;
    std::string_view text;
};
void embedStrings(const std::vector<EmbeddedStrings>& files);
const std::vector<std::string>& stringProblems(); // lines left out, "ko.txt:12: ..." (the strings test)

const char* tr(const char* english);          // the text in the current language (the English itself when it has no line)
bool hasTranslation(const char* english);     // tests: whether every language has this line
// Marks text in a static table for the language files and their test; the code calls tr() on it where it is shown
constexpr const char* trn(const char* english) { return english; }
std::string format(const char* format, ...);  // printf into a string (up to 2047 bytes)
template <class... Args>
std::string trf(const char* english, Args... args) { return format(tr(english), args...); }

} // namespace mkkit

#define MKKIT_APP_STRINGS         \
    using mkkit::hasTranslation;  \
    using mkkit::language;        \
    using mkkit::setLanguage;     \
    using mkkit::tr;              \
    using mkkit::trf;             \
    using mkkit::trn;
