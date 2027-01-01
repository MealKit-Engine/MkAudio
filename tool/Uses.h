#pragma once

// Where a project names an event, a track, a snapshot or a bus by its name, and renaming it there (without any drawing). Data files that the
// engine reads (.feedback, .ui, values of fields such as "look.sound") are changed; game code is only listed, since the same word may mean
// something else there. assets/sounds.events isn't searched: the editor follows a rename in it itself.
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mkaudio::tool {

enum class UseKind : unsigned char { Event, Music, Snapshot, Bus };

struct NameUse {
    std::string file; // from the project folder
    int line = 0;
    size_t at = 0;    // of the name in the file, in bytes
    std::string text; // the line, without the spaces around it
    bool data = false; // a rename changes it
};

namespace uses {

inline bool endsWith(std::string_view s, std::string_view end) { return s.size() >= end.size() && s.substr(s.size() - end.size()) == end; }
inline bool codeFile(std::string_view p) {
    return endsWith(p, ".cpp") || endsWith(p, ".h") || endsWith(p, ".hpp") || endsWith(p, ".cc") || endsWith(p, ".inl") || endsWith(p, ".c");
}
inline bool read(const std::filesystem::path& file, std::string& out) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size > 16u * 1024u * 1024u) return false;
    std::ifstream in(file, std::ios::binary);
    std::ostringstream all;
    all << in.rdbuf();
    out = all.str();
    return static_cast<bool>(in);
}
inline std::string trimmed(std::string_view s) {
    const size_t from = s.find_first_not_of(" \t\r"), to = s.find_last_not_of(" \t\r");
    return from == std::string_view::npos ? std::string() : std::string(s.substr(from, to - from + 1));
}

// Places of one file. event: data files name events
inline void search(const std::string& path, std::string_view text, UseKind kind, const std::string& name, std::vector<NameUse>& out) {
    const bool code = codeFile(path);
    const bool feedback = endsWith(path, ".feedback"), ui = endsWith(path, ".ui");
    const bool values = endsWith(path, ".tuning") || endsWith(path, ".table") || endsWith(path, ".scene") || endsWith(path, ".prefab");
    if (!code && !(kind == UseKind::Event && (feedback || ui || values))) return;
    const bool module = path.rfind("modules/", 0) == 0; // changed in its own repository
    int number = 0;
    for (size_t start = 0; start < text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size());
        const std::string_view line = text.substr(start, end - start);
        const size_t lineAt = start;
        start = end + 1;
        ++number;
        const auto add = [&](size_t column, bool data) { out.push_back({path, number, lineAt + column, trimmed(line).substr(0, 160), data}); };
        if (code) {
            const std::string quoted = "\"" + name + "\"";
            if (trimmed(line).rfind("//", 0) == 0) continue;
            for (size_t at = line.find(quoted); at != std::string_view::npos; at = line.find(quoted, at + quoted.size())) add(at + 1, false);
            continue;
        }
        std::vector<std::pair<size_t, std::string_view>> words;
        for (size_t at = line.find_first_not_of(" \t\r"); at != std::string_view::npos;) {
            const size_t stop = std::min(line.find_first_of(" \t\r", at), line.size());
            words.emplace_back(at, line.substr(at, stop - at));
            at = line.find_first_not_of(" \t\r", stop);
        }
        if (words.size() < 2 || words[0].second[0] == '#') continue;
        size_t value = 0; // the word that names the sound
        if (feedback) {
            if (words.size() == 2 && words[0].second == "sound") value = 1;
        } else if (ui) { // "sound press ui_click" of a theme
            if (words.size() == 3 && words[0].second == "sound") value = 2;
        } else { // "look.sound hit" and "field look.sound hit"
            const bool field = words[0].second == "field";
            if (words.size() == (field ? 3u : 2u)) {
                const std::string_view key = words[field ? 1 : 0].second, last = key.substr(key.rfind('.') + 1);
                if (last == "sound" || endsWith(last, "Sound")) value = words.size() - 1;
            }
        }
        if (value && words[value].second == name) add(words[value].first, !module);
    }
}

} // namespace uses

// Every place in the project's files that names it
inline std::vector<NameUse> findNameUses(const std::string& project, UseKind kind, const std::string& name) {
    namespace fs = std::filesystem;
    std::vector<NameUse> out;
    if (project.empty() || name.empty()) return out;
    const fs::path root(std::u8string(project.begin(), project.end()));
    std::error_code ec;
    std::string text;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        const std::u8string u = it->path().filename().u8string();
        const std::string file(u.begin(), u.end());
        std::error_code e;
        if (it->is_directory(e)) {
            if (file.empty() || file[0] == '.' || file == "build" || file == "export" || file == "third_party" || file == "node_modules") it.disable_recursion_pending();
            continue;
        }
        const std::u8string r = it->path().lexically_relative(root).generic_u8string();
        const std::string path(r.begin(), r.end());
        if (uses::read(it->path(), text)) uses::search(path, text, kind, name, out);
    }
    std::sort(out.begin(), out.end(), [](const NameUse& a, const NameUse& b) { return a.data != b.data ? a.data : a.file != b.file ? a.file < b.file : a.at < b.at; });
    return out;
}

// Writes the new name at the data places of `found`. Empty: done, else why not (and no file was changed)
inline std::string renameNameUses(const std::string& project, const std::vector<NameUse>& found, const std::string& from, const std::string& to) {
    namespace fs = std::filesystem;
    const fs::path root(std::u8string(project.begin(), project.end()));
    std::map<std::string, std::vector<size_t>> places;
    for (const NameUse& u : found)
        if (u.data) places[u.file].push_back(u.at);
    std::map<std::string, std::string> next;
    for (auto& [file, at] : places) {
        std::string text;
        if (!uses::read(root / fs::path(std::u8string(file.begin(), file.end())), text)) return file;
        std::sort(at.rbegin(), at.rend());
        for (const size_t a : at) {
            if (text.compare(a, from.size(), from) != 0) return file; // changed since it was searched
            text.replace(a, from.size(), to);
        }
        next[file] = std::move(text);
    }
    for (const auto& [file, text] : next) {
        const fs::path target = root / fs::path(std::u8string(file.begin(), file.end()));
        fs::path temp = target;
        temp += ".new";
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        std::error_code ec;
        if (out) fs::rename(temp, target, ec);
        if (!out || ec) {
            std::error_code gone;
            fs::remove(temp, gone);
            return file;
        }
    }
    return {};
}

} // namespace mkaudio::tool
