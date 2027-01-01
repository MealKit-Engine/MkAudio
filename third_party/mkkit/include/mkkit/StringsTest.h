#pragma once

// A tool's strings test (engine docs/TOOL_DESIGN.md section 4: every visible string goes through tr() and has its line in
// ko.txt): every tr("...")/trf("...")/trn("...") text and panelTitle(glyph, "...") title in the .cpp files of a folder has
// its line in ko.txt, and no file of the strings folder has a line that would be left out. The other languages may follow
// later (a text without a line is shown in English): the engine's tools/translation_status.ps1 lists what they lack.
//
//   int main() { return mkkit::checkStrings(TOOL_SOURCE_DIR, STRINGS_DIR); }
#include "Strings.h"

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace mkkit {
namespace stringstest {

// Reads a C string literal starting at the opening quote; n and t escapes become newline and tab, others the escaped character
inline std::string literal(const std::string& text, std::size_t quote) {
    std::string s;
    for (std::size_t i = quote + 1; i < text.size() && text[i] != '"'; ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            const char c = text[++i];
            s += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            s += text[i];
        }
    }
    return s;
}

inline bool word(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

} // namespace stringstest

// The languages that need a line for every text
inline bool completeLanguage(const std::string& code) { return code == "ko"; }

// The complete languages without a line for this text, one message each; the number of them. For text the scan can't see
// (names a library gives), after loadStrings({stringsDir})
inline int checkText(const char* english, const char* where) {
    if (hasTranslation(english)) return 0;
    const std::string before = language();
    int missing = 0;
    for (const Language& l : languages()) {
        if (!completeLanguage(l.code)) continue;
        setLanguage(l.code);
        if (tr(english) != english) continue;
        std::printf("  FAIL %s: no %s for \"%s\"\n", where, l.code.c_str(), english);
        ++missing;
    }
    setLanguage(before);
    return missing;
}

// Returns the process exit code. Fewer than `atLeast` texts fails too (the folder or the pattern is wrong)
inline int checkStrings(const char* sourceDir, const char* stringsDir, int atLeast = 20) {
    loadStrings({stringsDir});
    if (languages().size() < 2) { // English alone
        std::printf("FAIL: no language files in %s\n", stringsDir);
        return 1;
    }
    namespace fs = std::filesystem;
    int count = 0, missing = 0;
    for (const auto& entry : fs::directory_iterator(fs::path(sourceDir))) {
        if (entry.path().extension() != ".cpp") continue;
        std::ifstream in(entry.path(), std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        for (std::size_t pos = 0; pos < text.size(); ++pos) {
            if (pos > 0 && stringstest::word(text[pos - 1])) continue;
            std::size_t quote = std::string::npos;
            if (text.compare(pos, 3, "tr(") == 0) quote = pos + 3;
            else if (text.compare(pos, 4, "trf(") == 0 || text.compare(pos, 4, "trn(") == 0) quote = pos + 4;
            else if (text.compare(pos, 11, "panelTitle(") == 0) {
                const std::size_t comma = text.find(',', pos);
                quote = comma == std::string::npos ? comma : comma + 1;
                while (quote < text.size() && text[quote] == ' ') ++quote;
            }
            if (quote == std::string::npos || quote >= text.size() || text[quote] != '"') continue;
            const std::string s = stringstest::literal(text, quote);
            ++count;
            missing += checkText(s.c_str(), entry.path().filename().string().c_str());
        }
    }
    for (const std::string& problem : stringProblems()) std::printf("  FAIL %s\n", problem.c_str());
    if (count < atLeast) {
        std::printf("FAIL: only %d tr() texts found in %s\n", count, sourceDir);
        return 1;
    }
    if (missing || !stringProblems().empty()) {
        std::printf("FAIL (%d missing, %d bad lines, %d texts)\n", missing, static_cast<int>(stringProblems().size()), count);
        return 1;
    }
    std::printf("PASS (%d texts)\n", count);
    return 0;
}

} // namespace mkkit
