#include "mkkit/Strings.h"

#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <memory>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace mkkit {
namespace {

struct Table {
    Language language;
    std::deque<std::string> text; // what lines points into
    std::unordered_map<std::string_view, const char*> lines;
};

struct State {
    std::vector<std::string> folders;
    std::vector<EmbeddedStrings> embedded;
    std::vector<std::unique_ptr<Table>> tables;
    std::vector<std::unique_ptr<Table>> old; // of the loads before: pointers from tr() stay valid
    std::vector<Language> languages;
    std::vector<std::string> problems;
    const Table* current = nullptr; // null: English
    std::string code = "en";
};

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

std::string programFolder() {
    std::filesystem::path program;
#if defined(_WIN32)
    std::wstring name(32768, L'\0');
    name.resize(GetModuleFileNameW(nullptr, name.data(), static_cast<DWORD>(name.size())));
    program = name;
#elif defined(__APPLE__)
    char name[4096];
    uint32_t size = sizeof(name);
    if (_NSGetExecutablePath(name, &size) == 0) program = name;
#else
    std::error_code ec;
    program = std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
    return mkcontract::utf8Of(program.parent_path());
}

std::string unescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char c = s[++i];
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
        } else {
            out += s[i];
        }
    }
    return out;
}

// The printf conversions of a text, in order: a translation with other ones would make format() read arguments that aren't there.
// plain (of the English): "over 100 % it crackles" is no format, though printf would take "% i" for one
std::string conversions(const std::string& s, bool* plain = nullptr) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '%') continue;
        std::size_t end = s.find_first_not_of("-+ #0123456789.*hlLzjtqI$", i + 1);
        if (end == std::string::npos) end = s.size() - 1;
        if (std::string_view("diouxXeEfFgGaAcspn").find(s[end]) != std::string_view::npos) {
            // Width and precision may differ ("%-8s", "%.1f"), what is read may not
            for (std::size_t k = i + 1; k < end; ++k)
                if (std::string_view("*hlLzjtqI$").find(s[k]) != std::string_view::npos) out += s[k];
            out += s[end];
            out += ' ';
            if (plain && s.find(' ', i) < end) *plain = true;
        }
        i = end;
    }
    return out;
}

// A file name that is a language code: letters, digits, "_" and "-", starting with a letter. English is in the code
bool validCode(const std::string& code) {
    if (code.empty() || code == "en" || !std::isalpha(static_cast<unsigned char>(code[0]))) return false;
    return std::all_of(code.begin(), code.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-'; });
}

void readTable(std::string_view file, Table& table, std::vector<std::string>& problems) {
    std::unordered_set<std::string> here; // a line twice in one file is a mistake, in two folders it isn't
    bool header = true;                   // "#name = " only in the comment block at the top
    int number = 0;
    for (std::size_t pos = 0; pos < file.size();) {
        const std::size_t end = std::min(file.find('\n', pos), file.size());
        std::string_view line(file.data() + pos, end - pos);
        pos = end + 1;
        if (++number == 1 && line.substr(0, 3) == "\xEF\xBB\xBF") line.remove_prefix(3);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') {
            header = header && !line.empty();
            if (header && line.substr(0, 8) == "#name = " && table.language.name.empty()) table.language.name = line.substr(8);
            continue;
        }
        header = false;
        const auto problem = [&](const std::string& what) { problems.push_back(table.language.code + ".txt:" + std::to_string(number) + ": " + what); };
        const std::size_t equals = line.find(" = ");
        if (equals == std::string_view::npos) {
            problem("no \" = \"");
            continue;
        }
        std::string english = unescape(line.substr(0, equals)), text = unescape(line.substr(equals + 3));
        bool plain = false;
        const std::string read = conversions(english, &plain);
        if (!here.insert(english).second) problem("a second line for \"" + english + "\"");
        else if (text.empty()) problem("no translation of \"" + english + "\"");
        else if (!plain && read != conversions(text)) problem("other printf formats than \"" + english + "\"");
        else if (!table.lines.count(english)) {
            const std::string& key = table.text.emplace_back(std::move(english));
            table.lines.emplace(key, table.text.emplace_back(std::move(text)).c_str());
        }
    }
}

void use(State& s, const std::string& code) {
    s.current = nullptr;
    for (const auto& t : s.tables)
        if (t->language.code == code) s.current = t.get();
    s.code = s.current ? code : "en";
}

Table& tableOf(State& s, const std::string& code) {
    for (const auto& t : s.tables)
        if (t->language.code == code) return *t;
    s.tables.push_back(std::make_unique<Table>());
    s.tables.back()->language.code = code;
    return *s.tables.back();
}

void read(State& s) {
    for (auto& t : s.tables) s.old.push_back(std::move(t));
    s.tables.clear();
    s.languages.clear();
    s.problems.clear();
    for (const std::string& folder : s.folders) {
        if (folder.empty()) continue;
        std::vector<std::string> codes;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(pathOf(folder), ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code type;
            if (it->path().extension() != ".txt" || !it->is_regular_file(type)) continue;
            const std::string code = mkcontract::utf8Of(it->path().stem());
            if (validCode(code)) codes.push_back(code);
        }
        std::sort(codes.begin(), codes.end());
        for (const std::string& code : codes) {
            std::string file;
            if (mkcontract::readFile(mkcontract::joinPath(folder, code + ".txt"), file)) readTable(file, tableOf(s, code), s.problems);
        }
    }
    for (const EmbeddedStrings& file : s.embedded) readTable(file.text, tableOf(s, file.code), s.problems);
    for (const auto& t : s.tables) s.languages.push_back({t->language.code, t->language.name.empty() ? t->language.code : t->language.name});
    std::sort(s.languages.begin(), s.languages.end(), [](const Language& a, const Language& b) { return a.code < b.code; });
    s.languages.push_back({"en", "English"});
    use(s, s.code);
}

State& state() {
    static State s = [] {
        State first;
        const std::string program = programFolder();
        if (!program.empty()) first.folders = {mkcontract::joinPath(program, "strings"), mkcontract::joinPath(program, "strings/mkkit")};
        first.folders.push_back(mkcontract::userPath("languages"));
        read(first);
        return first;
    }();
    return s;
}

// "ko_KR" and "KO-kr" are one language
std::string normal(std::string code) {
    for (char& c : code) c = c == '_' ? '-' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return code;
}

} // namespace

const std::vector<Language>& languages() { return state().languages; }

bool setLanguage(const std::string& code) {
    use(state(), code);
    return state().code == code;
}

const char* language() { return state().code.c_str(); }

std::string matchLanguage(const std::vector<std::string>& wanted) {
    for (const std::string& w : wanted) {
        // "zh-Hant-TW", then "zh-Hant", then "zh"
        const std::string full = normal(w);
        for (std::string code = full; !code.empty(); code.resize(code.find('-') == std::string::npos ? 0 : code.rfind('-')))
            for (const Language& l : languages())
                if (normal(l.code) == code) return l.code;
        // "pt" is served by "pt-BR"
        if (full.empty() || full.find('-') != std::string::npos) continue;
        for (const Language& l : languages())
            if (normal(l.code).rfind(full + "-", 0) == 0) return l.code;
    }
    return "en";
}

void loadStrings(const std::vector<std::string>& folders) {
    state().folders = folders;
    read(state());
}

void reloadStrings() { read(state()); }

void embedStrings(const std::vector<EmbeddedStrings>& files) {
    state().embedded = files;
    read(state());
}

const std::vector<std::string>& stringProblems() { return state().problems; }

std::string format(const char* format, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

const char* tr(const char* english) {
    const Table* table = state().current;
    if (!table) return english;
    const auto it = table->lines.find(english);
    return it == table->lines.end() ? english : it->second;
}

bool hasTranslation(const char* english) {
    const State& s = state();
    return !s.tables.empty() && std::all_of(s.tables.begin(), s.tables.end(), [&](const auto& t) { return t->lines.count(english) != 0; });
}

} // namespace mkkit
