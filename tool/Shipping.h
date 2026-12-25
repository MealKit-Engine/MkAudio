#pragma once

// What a game does with the events outside of this tool: the names its code and data play (for mkaudio/Check.h), and how its export packs clips.
// No drawing here.
#include "Dialogue.h" // files
#include "mkaudio/Check.h"
#include "mkaudio/Names.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// ---------------------------------------------------------------- Names that are played

// The first word of a line, and the rest without spaces around it
inline std::pair<std::string_view, std::string_view> keyAndValue(std::string_view line) {
    line = trimmed(line);
    const size_t end = std::min(line.find_first_of(" \t"), line.size());
    return {line.substr(0, end), trimmed(line.substr(end))};
}

// Files of a project, beside its code, that can name sounds: scenes and tables, and the sources of view scripts
inline bool namesSounds(std::string_view kind) {
    static const std::set<std::string, std::less<>> kText = {".scene", ".prefab", ".table", ".ui", ".feedback", ".cutscene", ".tuning", ".fx", ".bindings", ".dialogue", ".scenario",
                                                             ".profile", ".compose", ".graph", ".script", ".json", ".csv", ".anim", ".animation", ".effect",
                                                             ".c", ".cc", ".cpp", ".h", ".hpp", ".rs", ".ts", ".js", ".zig", ".lua"};
    return kText.contains(kind);
}

// A feedback table: `sound NAME` plays it
inline void feedbackNames(std::string_view text, const std::string& file, std::vector<PlayedName>& out) {
    uint32_t number = 0;
    eachLine(text, [&](std::string_view, std::string_view line) {
        ++number;
        const auto [key, value] = keyAndValue(line);
        if (key != "sound" || value.empty()) return;
        PlayedName n;
        n.name = std::string(value.substr(0, value.find_first_of(" \t")));
        n.line = number;
        n.call = true;
        n.file = file;
        out.push_back(std::move(n));
    });
}
// Scenes, prefabs, tables, screens: a word that is an event counts as used. What isn't one can be anything
inline void dataNames(std::string_view text, const std::string& file, const std::set<std::string, std::less<>>& events, std::set<std::string>& found, std::vector<PlayedName>& out) {
    const auto part = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'; };
    for (size_t at = 0; at < text.size();) {
        if (!part(text[at])) {
            ++at;
            continue;
        }
        size_t end = at;
        while (end < text.size() && part(text[end])) ++end;
        if (const auto e = events.find(text.substr(at, end - at)); e != events.end() && found.insert(*e).second) {
            PlayedName n;
            n.name = *e;
            n.call = false;
            n.file = file;
            out.push_back(std::move(n));
        }
        at = end;
    }
}

// The folders of a project that hold its code, empty: it has none (a project without a CMakeLists.txt)
inline std::vector<std::filesystem::path> codeFolders(const std::filesystem::path& project) {
    std::vector<std::filesystem::path> out;
    std::error_code ec;
    if (!std::filesystem::exists(project / "CMakeLists.txt", ec)) return out;
    for (const char* folder : {"app", "src", "sim", "view", "modules"})
        if (std::filesystem::is_directory(project / folder, ec)) out.push_back(project / folder);
    return out;
}
// Fills CheckOptions::code and ::played. Without code nothing is said about names: they would all look unused. kinds: for playedKind
inline void codeOptions(const std::filesystem::path& project, const std::vector<std::filesystem::path>& folders, const EventFile& file, CheckOptions& out,
                        std::map<std::string, PlayedKind>* kinds = nullptr) {
    std::error_code ec;
    bool any = false;
    const auto files = [&](const std::filesystem::path& root, const auto& visit) {
        for (auto it = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code is;
            const std::string name = utf8Text(it->path().filename());
            if (it->is_directory(is)) {
                if (name.starts_with('.') || name == "build" || name == "third_party") it.disable_recursion_pending();
                continue;
            }
            std::string kind = utf8Text(it->path().extension());
            std::transform(kind.begin(), kind.end(), kind.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
            visit(it->path(), name, kind);
        }
        ec.clear();
    };
    const auto shown = [&](const std::filesystem::path& p) {
        const std::string inside = utf8Text(p.lexically_relative(project));
        return inside.empty() || inside.starts_with("..") ? utf8Text(p) : inside;
    };
    for (const std::filesystem::path& folder : folders)
        files(folder, [&](const std::filesystem::path& p, const std::string&, const std::string& kind) {
            if (kind != ".cpp" && kind != ".h" && kind != ".hpp" && kind != ".cc" && kind != ".cxx" && kind != ".inl") return;
            const auto text = fileText(p);
            if (!text) return;
            any = true;
            for (PlayedName& n : playedNames(*text)) {
                n.file = shown(p);
                if (kinds && n.call && !n.prefix && !n.constant) {
                    kinds->emplace(n.name, n.kind); // the first one counts, as in checkPlayed
                    kinds->emplace(n.name + " (" + n.file + ":" + std::to_string(n.line) + ")", n.kind); // a track and an event can have the same name
                }
                out.played.push_back(std::move(n));
            }
        });
    if (!any) return;
    out.code = true;
    std::set<std::string, std::less<>> events;
    for (const EventDef& e : file.events) events.insert(e.name);
    for (const EventDef& e : file.events)
        if (!e.dialogue.empty()) events.insert(e.dialogue);
    for (const MusicDef& d : file.music) events.insert(d.name);
    std::set<std::string> found;
    const auto data = [&](const std::filesystem::path& p, const std::string&, const std::string& kind) {
        if (!namesSounds(kind)) return;
        const auto text = fileText(p);
        if (!text) return;
        if (kind == ".feedback") feedbackNames(*text, shown(p), out.played);
        else dataNames(*text, shown(p), events, found, out.played);
    };
    files(project / "assets", data);
    files(project / "scripts", data); // the sources of assets/scripts/*.wasm
}
// "push (src/Push.cpp:41)" of Issue::UnknownPlayed: the name
inline std::string playedIn(std::string_view detail) { return std::string(detail.substr(0, detail.find(" ("))); }
// What it would have to be there as
inline PlayedKind playedKind(const std::map<std::string, PlayedKind>& kinds, const std::string& detail) {
    const auto exact = kinds.find(detail), named = exact != kinds.end() ? exact : kinds.find(playedIn(detail));
    return named == kinds.end() ? PlayedKind::Event : named->second;
}

// ---------------------------------------------------------------- How clips are packed

struct ShippedAs {
    std::string desktop, android, web; // "none", "vorbis 5", "opus 64", "adpcm"
};
// settings: the text of mealkit.project. compress: of the event, empty = the project's setting
inline ShippedAs shippedAs(std::string_view settings, const std::string& compress) {
    if (!compress.empty() && compress != "auto") return {compress, compress, compress};
    std::map<std::string, std::string, std::less<>> values;
    eachLine(settings, [&](std::string_view, std::string_view line) {
        const auto [key, value] = keyAndValue(line);
        values.emplace(std::string(key), std::string(value));
    });
    const auto of = [&](const char* key, const std::string& other) {
        const auto at = values.find(key);
        return at == values.end() || at->second.empty() || at->second == "\"\"" ? other : at->second;
    };
    const std::string quality = of("shippedSoundQuality", "5");
    ShippedAs out;
    out.desktop = of("soundCodecDesktop", quality == "0" ? "none" : "vorbis " + quality);
    out.android = of("soundCodecAndroid", out.desktop);
    out.web = of("soundCodecWeb", "adpcm");
    return out;
}

// False: not base64
inline bool fromBase64(std::string_view text, std::string& out) {
    out.clear();
    out.reserve(text.size() / 4 * 3);
    uint32_t bits = 0, count = 0;
    while (!text.empty() && text.back() == '=') text.remove_suffix(1);
    for (const char c : text) {
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0) return false;
        bits = bits << 6 | static_cast<uint32_t>(v);
        count += 6;
        if (count < 8) continue;
        count -= 8;
        out += static_cast<char>(bits >> count & 0xFF);
    }
    return text.size() % 4 != 1;
}

} // namespace mkaudio::tool
