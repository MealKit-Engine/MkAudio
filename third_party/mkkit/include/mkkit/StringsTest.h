#pragma once

// A tool's strings test (engine docs/TOOL_DESIGN.md section 4: every visible string goes through tr() and has its Korean
// line): every tr("...")/trf("...")/trn("...") text and panelTitle(glyph, "...") title in the .cpp files of a folder.
//
//   int main() { return mkkit::checkStrings(TOOL_SOURCE_DIR, &hasTranslation); }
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

// Returns the process exit code. Fewer than `atLeast` texts fails too (the folder or the pattern is wrong)
inline int checkStrings(const char* sourceDir, bool (*has)(const char*), int atLeast = 20) {
    namespace fs = std::filesystem;
    int count = 0, missing = 0;
    for (const auto& entry : fs::directory_iterator(fs::path(sourceDir))) {
        if (entry.path().extension() != ".cpp" || entry.path().filename() == "Strings.cpp") continue;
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
            if (!has(s.c_str())) {
                std::printf("  FAIL %s: no Korean for \"%s\"\n", entry.path().filename().string().c_str(), s.c_str());
                ++missing;
            }
        }
    }
    if (count < atLeast) {
        std::printf("FAIL: only %d tr() texts found in %s\n", count, sourceDir);
        return 1;
    }
    if (missing) {
        std::printf("FAIL (%d of %d texts)\n", missing, count);
        return 1;
    }
    std::printf("PASS (%d texts)\n", count);
    return 0;
}

} // namespace mkkit
