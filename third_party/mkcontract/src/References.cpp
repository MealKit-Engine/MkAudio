#include "mkcontract/References.h"

#include "mkcontract/Files.h"
#include "mkcontract/Text.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <unordered_map>

namespace mkcontract {
namespace fs = std::filesystem;

namespace {

constexpr int kKeptRenames = 20;                     // for undoRename
constexpr size_t kLargestText = 32u * 1024u * 1024u; // a larger file isn't searched
constexpr std::string_view kAssets = "assets/", kModules = "modules/", kVoices = "voices/", kShaders = "shaders/";
constexpr std::string_view kSurface = ".surface.hlsl", kParticle = ".particle.hlsl", kGraph = ".matgraph";

bool startsWith(std::string_view s, std::string_view start) { return s.substr(0, start.size()) == start; }
bool endsWith(std::string_view s, std::string_view end) { return s.size() >= end.size() && s.substr(s.size() - end.size()) == end; }
bool endsWithAny(std::string_view s, std::initializer_list<std::string_view> ends) {
    return std::any_of(ends.begin(), ends.end(), [&](std::string_view e) { return endsWith(s, e); });
}
std::string folderOf(const std::string& path) { return path.substr(0, path.rfind('/') == std::string::npos ? 0 : path.rfind('/')); }
std::string fileOf(const std::string& path) { return path.substr(path.rfind('/') + 1); } // npos + 1: all of it
std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// ---------------------------------------------------------------- Kinds with a short name

// "effects/fire/torch.fx" is the effect fire/torch
struct NameKind {
    std::string_view folder;
    std::vector<std::string_view> endings;
    std::string_view what;
};
const std::vector<NameKind>& nameKinds() {
    static const std::vector<NameKind> kinds = {
        {"effects/", {".fx"}, "effect"},
        {"fonts/", {".ttf", ".otf", ".ttc"}, "font"},
        {kShaders, {kSurface}, "surface shader"},
        {kShaders, {kParticle}, "particle shader"},
        {"strings/", {".txt"}, "language"},
        // Named by the game's code alone
        {"animation/", {".anim"}, "animation set"},
        {"cutscenes/", {".cutscene"}, "cutscene"},
        {"dialogue/", {".dialogue"}, "dialogue"},
        {"ui/", {".ui"}, "screen"},
        {"scenes/", {".scene"}, "scene"},
    };
    return kinds;
}
struct ShortName {
    std::string_view what; // "effect"
    std::string name;
};
std::optional<ShortName> shortName(std::string_view asset) {
    for (const NameKind& k : nameKinds())
        for (const std::string_view ending : k.endings)
            if (startsWith(asset, k.folder) && endsWith(asset, ending) && asset.size() > k.folder.size() + ending.size()) {
                asset.remove_prefix(k.folder.size());
                std::string name(asset.substr(0, asset.size() - ending.size()));
                // These two go by the file name, wherever it is in the folder (platform/Paths.h fileStem)
                if (k.what == "animation set" || k.what == "cutscene") name = fileOf(name);
                return ShortName{k.what, std::move(name)};
            }
    return std::nullopt;
}

// Opened by the engine under this name, so another one would only hide it
bool fixedName(std::string_view asset) {
    if (asset.find('/') == std::string_view::npos) return true; // game.tuning, sounds.events, input.bindings, ...
    for (const std::string_view fixed : {"ui/theme.ui", "ui/settings.ui", "ui/subtitles.ui", "tables/sprite_clips.table", "tables/ik.table", "voices/placeholders.txt"})
        if (asset == fixed) return true;
    return false;
}

// ---------------------------------------------------------------- The project's files

// What isn't text, or only numbers
bool binaryName(const std::string& name) {
    return endsWithAny(lower(name), {".glb", ".bin", ".png", ".jpg", ".jpeg", ".tga", ".dds", ".ktx", ".ktx2", ".hdr", ".exr", ".wav", ".ogg", ".mp3", ".flac", ".opus", ".ttf", ".otf", ".ttc",
                                     ".mkprobe", ".scatter", ".cube", ".efk", ".efkefc", ".sofa", ".wasm", ".rec", ".blend", ".psd", ".kra", ".zip", ".7z", ".exe", ".dll", ".so", ".mp4", ".webm"});
}
bool codeName(const std::string& name) { return endsWithAny(name, {".cpp", ".h", ".hpp", ".inl", ".cc", ".c"}); }
// What can name an asset outside of assets/
bool otherName(const std::string& name) {
    return codeName(name) || name == "mealkit.project" || endsWithAny(name, {".scenario", ".hlsl", ".hlsli", ".values", ".md", ".txt", ".cmake", ".json", ".csv", ".ps1", ".py", ".sh", ".bat"});
}

struct ProjectFile {
    std::string path;   // from the project folder
    std::string asset;  // as texts name it. Empty: not an asset
    std::string module; // the source module it belongs to
};

// Every file below a folder with '/', links to folders not followed, .git and the like left out
void walk(const fs::path& folder, const std::string& prefix, const std::function<bool(const std::string& name)>& into, const std::function<void(const std::string& path)>& file) {
    std::error_code ec;
    std::vector<std::pair<std::string, bool>> found;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        const bool directory = it->is_directory(ignored);
        if (directory && it->is_symlink(ignored)) continue;
        found.emplace_back(utf8Of(it->path().filename()), directory);
    }
    std::sort(found.begin(), found.end());
    for (const auto& [name, directory] : found) {
        if (!directory) file(prefix + name);
        else if (name[0] != '.' && (!into || into(name))) walk(folder / pathOf(name), prefix + name + "/", {}, file);
    }
}

std::vector<ProjectFile> projectFiles(const std::string& project) {
    std::vector<ProjectFile> out;
    const fs::path root = pathOf(project);
    walk(root / "assets", std::string(kAssets), {}, [&](const std::string& p) { out.push_back({p, p.substr(kAssets.size()), {}}); });
    std::error_code ec;
    std::vector<std::string> modules;
    for (fs::directory_iterator it(root / "modules", ec), end; !ec && it != end; it.increment(ec)) { // links too: a module worked on beside the project
        std::error_code ignored;
        if (it->is_directory(ignored)) modules.push_back(utf8Of(it->path().filename()));
    }
    std::sort(modules.begin(), modules.end());
    const auto notBuilt = [](const std::string& name) { return name != "build" && name != "export" && name != "third_party" && name != "node_modules"; };
    for (const std::string& m : modules) {
        const std::string folder = std::string(kModules) + m + "/", assets = folder + std::string(kAssets);
        walk(root / "modules" / pathOf(m), folder, notBuilt, [&](const std::string& p) {
            const bool asset = startsWith(p, assets);
            if (asset || otherName(p)) out.push_back({p, asset ? folder + p.substr(assets.size()) : std::string(), m});
        });
    }
    walk(root, {}, [&](const std::string& name) { return notBuilt(name) && name != "assets" && name != "modules"; },
         [&](const std::string& p) {
             if (otherName(fileOf(p))) out.push_back({p, {}, {}});
         });
    return out;
}

// false: can't be read, too large or not text
bool readText(const std::string& project, const std::string& path, std::string& out) {
    const std::string full = joinPath(project, path);
    std::error_code ec;
    const auto size = fs::file_size(pathOf(full), ec);
    if (ec || size > kLargestText || !readFile(full, out)) return false;
    return std::memchr(out.data(), 0, std::min<size_t>(out.size(), 4096)) == nullptr;
}

// The JSON part of a .glb
bool readGlb(const std::string& path, std::string& json) {
    std::ifstream in(pathOf(path), std::ios::binary);
    std::array<unsigned char, 20> head{};
    if (!in.read(reinterpret_cast<char*>(head.data()), static_cast<std::streamsize>(head.size())) || std::memcmp(head.data(), "glTF", 4) != 0 || std::memcmp(head.data() + 16, "JSON", 4) != 0) return false;
    const size_t size = head[12] | static_cast<size_t>(head[13]) << 8 | static_cast<size_t>(head[14]) << 16 | static_cast<size_t>(head[15]) << 24;
    if (size > kLargestText) return false;
    json.resize(size);
    return static_cast<bool>(in.read(json.data(), static_cast<std::streamsize>(size)));
}

// ---------------------------------------------------------------- Searching a text

// What is looked for: assets by the name texts use, and what each becomes ("" while only looking)
struct Targets {
    struct To {
        std::string asset; // the real one: voices/hurt.wav is voices/en/hurt.wav
        std::string next;
    };
    std::unordered_map<std::string, To> paths;
    std::unordered_map<std::string, To> folders;
    std::map<std::pair<std::string, std::string>, To> names; // kind and short name; next is a short name

    void finish() {
        std::set<size_t> sizes;
        std::set<std::string> starts;
        for (const auto* of : {&paths, &folders})
            for (const auto& [path, to] : *of) {
                sizes.insert(path.size());
                starts.insert(path.substr(0, path.find('/') == std::string::npos ? path.size() : path.find('/') + 1));
            }
        lengths.assign(sizes.rbegin(), sizes.rend());
        anchors.assign(starts.begin(), starts.end());
    }
    std::vector<size_t> lengths;      // of the paths, longest first
    std::vector<std::string> anchors; // "models/"
    const To* name(std::string_view kind, std::string_view of) const {
        const auto at = names.find({std::string(kind), std::string(of)});
        return at == names.end() ? nullptr : &at->second;
    }
};

struct Hit {
    size_t at = 0, size = 0; // in the text
    std::string next;
    std::string asset;
    AssetUse::Kind kind = AssetUse::Kind::Path;
};

bool pathByte(char c) {
    const auto u = static_cast<unsigned char>(c);
    return u >= 0x80 || std::isalnum(u) || c == '_' || c == '-' || c == '.' || c == '/';
}
// A path ends here: "a.glb." at the end of a sentence too, and before Korean that follows without a space
bool endsAt(std::string_view text, size_t at) {
    if (at >= text.size() || !pathByte(text[at]) || static_cast<unsigned char>(text[at]) >= 0x80) return true;
    return text[at] == '.' && (at + 1 >= text.size() || !pathByte(text[at + 1]));
}
// A path starts here, with "assets/" and "../" allowed before it
bool startsAt(std::string_view text, size_t at) {
    if (at >= kAssets.size() && text.substr(at - kAssets.size(), kAssets.size()) == kAssets) at -= kAssets.size();
    while (at >= 2 && text.substr(at - 2, 2) == "./" && (at == 2 || !pathByte(text[at - 3]) || text[at - 3] == '.')) at -= at >= 3 && text[at - 3] == '.' ? 3 : 2;
    return at == 0 || !pathByte(text[at - 1]);
}

struct Line {
    size_t at = 0;
    std::string_view text;
};
size_t afterBom(std::string_view text) { return startsWith(text, "\xEF\xBB\xBF") ? 3 : 0; }
template <class F>
void eachLine(std::string_view text, F&& f) {
    for (size_t at = afterBom(text); at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        f(Line{at, text.substr(at, end - at)});
        at = end + 1;
    }
}
Line lineAt(std::string_view text, size_t at) {
    const size_t before = at == 0 ? std::string_view::npos : text.rfind('\n', at - 1);
    const size_t start = before == std::string_view::npos ? std::min(afterBom(text), at) : before + 1;
    return {start, text.substr(start, std::min(text.find('\n', at), text.size()) - start)};
}

struct Words {
    std::vector<std::pair<size_t, std::string_view>> list; // where in the text
    explicit Words(const Line& line) {
        constexpr std::string_view kSpace = " \t\r";
        for (size_t at = line.text.find_first_not_of(kSpace); at != std::string_view::npos;) {
            const size_t end = std::min(line.text.find_first_of(kSpace, at), line.text.size());
            list.emplace_back(line.at + at, line.text.substr(at, end - at));
            at = line.text.find_first_not_of(kSpace, end);
        }
    }
};

// In code: between the quotes of a string or after //
bool inCodeComment(std::string_view line, size_t at) {
    bool quoted = false;
    for (size_t i = 0; i < at && i < line.size(); ++i) {
        if (line[i] == '\\' && quoted) ++i;
        else if (line[i] == '"') quoted = !quoted;
        else if (!quoted && line[i] == '/' && i + 1 < line.size() && (line[i + 1] == '/' || line[i + 1] == '*')) return true;
    }
    const size_t first = line.find_first_not_of(" \t");
    return !quoted && first != std::string_view::npos && line[first] == '*';
}

AssetUse::Kind kindAt(const std::string& file, std::string_view text, size_t at) {
    const Line line = lineAt(text, at);
    const std::string_view start = line.text.substr(std::min(line.text.find_first_not_of(" \t"), line.text.size()));
    bool comment = false;
    if (codeName(file)) comment = inCodeComment(line.text, at - line.at);
    else if (endsWithAny(file, {".hlsl", ".hlsli"})) comment = inCodeComment(line.text, at - line.at) && !startsWith(start, "//@"); // "//@param data x textures/x.png" is read
    else if (endsWith(file, ".md")) comment = true;
    else comment = startsWith(start, "#");
    return comment ? AssetUse::Kind::Comment : AssetUse::Kind::Path;
}

void findPaths(const std::string& file, std::string_view text, const Targets& targets, std::vector<Hit>& hits) {
    std::string slashes;
    std::string_view in = text;
    if (text.find('\\') != std::string_view::npos) { // paths written the Windows way
        slashes = text;
        std::replace(slashes.begin(), slashes.end(), '\\', '/');
        in = slashes;
    }
    const bool settings = file == "mealkit.project", code = codeName(file);
    for (const std::string& anchor : targets.anchors) {
        for (size_t at = in.find(anchor); at != std::string_view::npos; at = in.find(anchor, at + 1)) {
            if (!startsAt(in, at)) continue;
            // An installed module's own files are "modules/<module>/ui/x.ui", not assets/modules/...
            for (const size_t size : targets.lengths) {
                if (size > in.size() - at) continue;
                const std::string path(in.substr(at, size));
                if (const auto found = targets.paths.find(path); found != targets.paths.end() && endsAt(in, at + size)) {
                    hits.push_back({at, size, found->second.next, found->second.asset, kindAt(file, text, at)});
                    break;
                }
                const auto folder = targets.folders.find(path);
                if (folder == targets.folders.end()) continue;
                // "packInclude models/props", "webChunks textures/*". In code a folder is the start of a path put together there
                const size_t after = at + size + (at + size < in.size() && in[at + size] == '/');
                if (settings && (after >= in.size() || std::isspace(static_cast<unsigned char>(in[after])) || in[after] == '*')) {
                    hits.push_back({at, size, folder->second.next, folder->second.asset, kindAt(file, text, at)});
                    break;
                }
                if (code && after < in.size() && in[after] == '"') {
                    hits.push_back({at, size, {}, folder->second.asset, AssetUse::Kind::Maybe});
                    break;
                }
            }
        }
    }
}

// "effect spark" lines: the short names of effects, cutscenes, shaders, fonts and languages
void findNames(const std::string& file, std::string_view text, const Targets& targets, std::vector<Hit>& hits) {
    if (targets.names.empty()) return;
    const auto add = [&](std::string_view kind, size_t at, std::string_view name) {
        const Targets::To* to = targets.name(kind, name);
        if (to) hits.push_back({at, name.size(), to->next, to->asset, AssetUse::Kind::Name});
        return to != nullptr;
    };
    if (codeName(file)) { // any word in quotes that is the same
        for (size_t at = text.find('"'); at != std::string_view::npos;) {
            const size_t end = text.find_first_of("\"\n", at + 1);
            if (end == std::string_view::npos) break;
            if (text[end] == '"') {
                const std::string_view word = text.substr(at + 1, end - at - 1);
                for (const NameKind& k : nameKinds())
                    if (const Targets::To* to = targets.name(k.what, word); to && k.what != "language" && k.what != "font" && !inCodeComment(lineAt(text, at).text, at - lineAt(text, at).at)) {
                        hits.push_back({at + 1, word.size(), {}, to->asset, AssetUse::Kind::Maybe});
                        break;
                    }
            }
            at = text.find('"', end + (text[end] == '"'));
        }
        return;
    }
    const bool fx = endsWith(file, ".fx"), feedback = endsWith(file, ".feedback"), ui = endsWith(file, ".ui");
    const bool values = endsWithAny(file, {".table", ".tuning", ".scene", ".prefab"});
    if (file == "mealkit.project" || fx || feedback || ui || values)
        eachLine(text, [&](const Line& line) {
            const Words words(line);
            const auto& w = words.list;
            if (w.size() < 2 || w[0].second[0] == '#') return;
            const std::string_view key = w[0].second;
            if (file == "mealkit.project") {
                if (key == "language") add("language", w[1].first, w[1].second);
            } else if (fx) {
                if (key == "base") add("effect", w[1].first, w[1].second);
                else if (key == "shader") add("particle shader", w[1].first, w[1].second);
            } else if (feedback) {
                if (key == "effect") add("effect", w[1].first, w[1].second);
            } else if (ui) { // "font Name", also inside the line of a text style
                for (size_t i = 0; i + 1 < w.size(); ++i)
                    if (w[i].second == "font")
                        for (size_t k = i + 1; k < std::min(w.size(), i + 3); ++k) // "font body Name" in the theme
                            if (add("font", w[k].first, w[k].second)) break;
            } else { // "hitEffect spark", "field look.effect spark": what the game's fields mean is in its code, their names tell
                const bool field = key == "field" && w.size() > 2;
                if (w.size() != (field ? 3u : 2u)) return;
                const auto& [at, value] = w.back();
                const std::string_view path = field ? w[1].second : key, last = path.substr(path.rfind('.') + 1);
                if (last == "effect" || endsWith(last, "Effect")) add("effect", at, value);
                else if (last == "cutscene" || endsWith(last, "Cutscene")) add("cutscene", at, value);
                else if (last != "name" && last != "row" && last != "id" && last != "kind")
                    for (const NameKind& k : nameKinds())
                        if (const Targets::To* to = targets.name(k.what, value); to && k.what != "language") {
                            hits.push_back({at, value.size(), {}, to->asset, AssetUse::Kind::Maybe});
                            break;
                        }
            }
        });
}

// ---------------------------------------------------------------- Names relative to the file they are in

std::string percentDecoded(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        unsigned value = 0;
        if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) && std::isxdigit(static_cast<unsigned char>(s[i + 2])) && std::sscanf(std::string(s.substr(i + 1, 2)).c_str(), "%x", &value) == 1) {
            out += static_cast<char>(value);
            i += 2;
        } else out += s[i];
    }
    return out;
}
std::string percentEncoded(const std::string& s) {
    std::string out;
    for (const char c : s) {
        if (c == ' ') out += "%20";
        else if (c == '%') out += "%25";
        else out += c;
    }
    return out;
}
std::string resolved(const std::string& folder, const std::string& relative) {
    std::string path = utf8Of((pathOf(folder) / pathOf(relative)).lexically_normal());
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
}
std::string relativeTo(const std::string& folder, const std::string& path) {
    std::string out = utf8Of(pathOf(path).lexically_relative(folder.empty() ? fs::path(".") : pathOf(folder)));
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

// The string values of a key in JSON: use(where, value). Values with a backslash are left out: no file name has one
template <class F>
void eachJsonValue(std::string_view json, std::string_view key, F&& use) {
    const std::string quoted = "\"" + std::string(key) + "\"";
    constexpr std::string_view kSpace = " \t\r\n";
    for (size_t at = json.find(quoted); at != std::string_view::npos; at = json.find(quoted, at + 1)) {
        size_t next = json.find_first_not_of(kSpace, at + quoted.size());
        if (next == std::string_view::npos || json[next] != ':') continue;
        next = json.find_first_not_of(kSpace, next + 1);
        if (next == std::string_view::npos || json[next] != '"') continue;
        const size_t end = json.find_first_of("\"\\", next + 1);
        if (end != std::string_view::npos && json[end] == '"') use(next + 1, json.substr(next + 1, end - next - 1));
    }
}

struct Search {
    const Targets& targets;
    const std::set<std::string>& assets; // all there are
    bool renames = false;                // files that move to another folder have their relative names written anew

    // value: a file name relative to `asset`, a file that may move itself
    void relative(const std::string& asset, size_t at, std::string_view written, const std::string& value, bool encode, std::vector<Hit>& hits) const {
        const std::string path = resolved(folderOf(asset), value);
        const auto to = targets.paths.find(path);
        const bool target = to != targets.paths.end();
        std::string next;
        if (renames) {
            const auto self = targets.paths.find(asset);
            const std::string folder = folderOf(self == targets.paths.end() ? asset : self->second.next);
            if (!target && (folder == folderOf(asset) || !assets.count(path))) return;
            next = relativeTo(folder, target ? to->second.next : path);
            if (encode) next = percentEncoded(next);
            if (next == written) return; // both moved together
        } else if (!target) return;
        hits.push_back({at, written.size(), next, target ? to->second.asset : path, AssetUse::Kind::Path});
    }

    void gltf(const std::string& asset, std::string_view json, std::vector<Hit>& hits) const {
        eachJsonValue(json, "uri", [&](size_t at, std::string_view uri) {
            if (!startsWith(uri, "data:")) relative(asset, at, uri, percentDecoded(uri), true, hits);
        });
        eachJsonValue(json, "mealkit_surface", [&](size_t at, std::string_view name) {
            if (const Targets::To* to = targets.name("surface shader", name)) hits.push_back({at, name.size(), to->next, to->asset, AssetUse::Kind::Name});
        });
    }

    std::vector<Hit> text(const ProjectFile& file, std::string_view of) const {
        std::vector<Hit> hits;
        const std::string& name = file.asset.empty() ? file.path : file.asset;
        if (endsWith(lower(name), ".gltf")) gltf(file.asset, of, hits);
        else {
            findPaths(name, of, targets, hits);
            findNames(name, of, targets, hits);
        }
        if (!file.asset.empty() && endsWith(name, ".hlsl")) {
            eachLine(of, [&](const Line& line) { // #include "noise.hlsl"
                const Words words(line);
                if (words.list.size() < 2 || words.list[0].second != "#include" || words.list[1].second.size() < 3 || words.list[1].second.front() != '"' || words.list[1].second.back() != '"') return;
                const std::string_view value = words.list[1].second.substr(1, words.list[1].second.size() - 2);
                relative(file.asset, words.list[1].first + 1, value, std::string(value), false, hits);
            });
            constexpr std::string_view kMade = "// Generated by MkRender from "; // <name>.matgraph: MkRender only writes over a shader that says so
            if (startsWith(of, kMade)) {
                const std::string_view rest = of.substr(kMade.size());
                const std::string_view graph = rest.substr(0, std::min(rest.find(':'), rest.size()));
                if (const auto to = targets.paths.find(std::string(kShaders) + std::string(graph)); to != targets.paths.end())
                    hits.push_back({kMade.size(), graph.size(), fileOf(to->second.next), to->second.asset, AssetUse::Kind::Path});
            }
        }
        if (name == "voices/placeholders.txt") // "<hash> en/guard/hurt.wav"
            eachLine(of, [&](const Line& line) {
                const size_t blank = line.text.find(' ');
                if (blank == std::string_view::npos || line.text[0] == '#') return;
                const std::string value = trim(line.text.substr(blank));
                const auto to = targets.paths.find(std::string(kVoices) + value);
                if (to == targets.paths.end()) return;
                hits.push_back({line.at + line.text.find(value, blank), value.size(), to->second.next.substr(std::min(kVoices.size(), to->second.next.size())), to->second.asset, AssetUse::Kind::Path});
            });
        std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.at != b.at ? a.at < b.at : a.size > b.size; });
        std::vector<Hit> out; // one place counts once
        for (Hit& h : hits)
            if (out.empty() || h.at >= out.back().at + out.back().size) out.push_back(std::move(h));
        return out;
    }
};

// Calls use(file, its text, hits) for every file that names a target
void search(const std::string& project, const std::vector<ProjectFile>& files, const Search& with, const std::function<void(const ProjectFile&, const std::string& text, std::vector<Hit>& hits)>& use) {
    std::string text;
    for (const ProjectFile& f : files) {
        std::vector<Hit> hits;
        if (endsWith(lower(f.asset), ".glb")) {
            if (readGlb(joinPath(project, f.path), text)) with.gltf(f.asset, text, hits);
        } else if (!binaryName(f.path) && readText(project, f.path, text)) hits = with.text(f, text);
        if (!hits.empty()) use(f, text, hits);
    }
}

void addUses(const ProjectFile& file, const std::string& text, const std::vector<Hit>& hits, std::vector<AssetUse>& out) {
    const bool glb = endsWith(lower(file.path), ".glb");
    size_t at = 0;
    int line = 1;
    for (const Hit& h : hits) {
        AssetUse use{h.kind, file.path, 0, {}, h.asset, {}};
        if (glb) {
            use.text = text.substr(h.at, h.size);
            use.byHand = "a .glb is exported: change the name in Blender and export it again";
        } else {
            line += static_cast<int>(std::count(text.begin() + static_cast<std::ptrdiff_t>(at), text.begin() + static_cast<std::ptrdiff_t>(h.at), '\n'));
            at = h.at;
            use.line = line;
            use.text = trim(lineAt(text, h.at).text);
            if (use.text.size() > 200) use.text = use.text.substr(0, 200);
            while (!use.text.empty() && (static_cast<unsigned char>(use.text.back()) & 0xC0) == 0x80 && use.text.size() >= 197) use.text.pop_back(); // not half a character
        }
        if (h.kind == AssetUse::Kind::Maybe) use.byHand = "the same word, which may mean something else";
        else if (!file.module.empty()) use.byHand = "a file of the module " + file.module + ": modules are changed in their own repositories";
        out.push_back(std::move(use));
    }
}

// ---------------------------------------------------------------- What is renamed

std::string cleanAsset(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    if (startsWith(path, kAssets)) path.erase(0, kAssets.size());
    while (!path.empty() && path.back() == '/') path.pop_back();
    return path;
}

// "voices/en/guard/hurt.wav": en and guard/hurt.wav
bool voice(const std::string& asset, std::string& language, std::string& rest) {
    if (!startsWith(asset, kVoices)) return false;
    const size_t slash = asset.find('/', kVoices.size());
    if (slash == std::string::npos) return false;
    language = asset.substr(kVoices.size(), slash - kVoices.size());
    rest = asset.substr(slash + 1);
    return !rest.empty();
}

// The assets that `asset` stands for: itself, the files of a folder, or a voice as events name it ("voices/hurt.wav")
std::vector<std::string> assetsOf(const std::vector<ProjectFile>& files, const std::string& asset, bool* folder = nullptr, bool* anyLanguage = nullptr) {
    std::vector<std::string> out;
    for (const ProjectFile& f : files)
        if (!f.asset.empty() && f.asset == asset) return {asset};
    for (const ProjectFile& f : files)
        if (startsWith(f.asset, asset + "/")) out.push_back(f.asset);
    if (!out.empty()) {
        if (folder) *folder = true;
        return out;
    }
    std::string language, rest;
    if (startsWith(asset, kVoices))
        for (const ProjectFile& f : files)
            if (voice(f.asset, language, rest) && rest == asset.substr(kVoices.size())) out.push_back(f.asset);
    if (!out.empty() && anyLanguage) *anyLanguage = true;
    return out;
}

void addTarget(Targets& targets, const std::string& asset, const std::string& next) {
    targets.paths[asset] = {asset, next};
    std::string language, rest, nextLanguage, nextRest;
    if (voice(asset, language, rest)) { // events leave the language out
        const bool same = voice(next, nextLanguage, nextRest) && nextRest == rest;
        if (next.empty() || !same) targets.paths.insert({std::string(kVoices) + rest, {asset, next.empty() ? std::string() : std::string(kVoices) + nextRest}});
    }
    if (const auto name = shortName(asset)) {
        const auto to = shortName(next);
        targets.names[{std::string(name->what), name->name}] = {asset, to ? to->name : std::string()};
    }
}

std::set<std::string> assetSet(const std::vector<ProjectFile>& files) {
    std::set<std::string> out;
    for (const ProjectFile& f : files)
        if (!f.asset.empty()) out.insert(f.asset);
    return out;
}

// "" when this can be a path under assets
std::string badPath(const std::string& path) {
    if (path.empty() || path.front() == '/') return "give a path under assets, with /";
    for (const char c : path)
        if (static_cast<unsigned char>(c) < 0x20 || std::strchr("\\:*?\"<>|#", c)) return "a name can't have control characters or any of \\ : * ? \" < > | #";
    for (size_t from = 0; from <= path.size();) {
        const size_t end = std::min(path.find('/', from), path.size());
        const std::string part = path.substr(from, end - from);
        if (part.empty() || part == "." || part == "..") return "give a path under assets, without . and ..";
        if (part.back() == '.' || part.back() == ' ' || part.front() == ' ') return "a name can't start with a space or end with a space or a dot"; // Windows drops them
        from = end + 1;
    }
    return {};
}

// What the kind of a file goes by: ".surface.hlsl", ".glb"
std::string endingOf(const std::string& asset) {
    const std::string file = fileOf(asset);
    for (const std::string_view two : {kSurface, kParticle})
        if (endsWith(file, two)) return std::string(two);
    const size_t dot = file.rfind('.');
    return dot == std::string::npos ? std::string() : lower(file.substr(dot));
}

// MkUI's files of a screen: art/ui/<folder>/shop_item.<...> for ui/shop/item.ui (samples, approved pictures, Penpot boxes)
std::string screenStem(const std::string& asset) {
    std::string stem = asset.substr(3, asset.size() - 6);
    std::replace(stem.begin(), stem.end(), '/', '_');
    return stem;
}
bool isScreen(const std::string& asset) { return startsWith(asset, "ui/") && endsWith(asset, ".ui") && asset.size() > 6; }

bool samePlace(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec) && !ec;
}

// A folder that has nothing left in it goes, and those above it, up to assets/<kind> (or art/ui)
void removeEmpty(const fs::path& project, std::string folder) {
    while (std::count(folder.begin(), folder.end(), '/') > 1) {
        std::error_code ec;
        const fs::path path = project / pathOf(folder);
        if (!fs::is_empty(path, ec) || ec || !fs::remove(path, ec)) return;
        folder = folderOf(folder);
    }
}

std::string moveFile(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    if (fs::exists(to, ec) && !samePlace(from, to)) return utf8Of(to) + " is there already";
    fs::create_directories(to.parent_path(), ec);
    fs::rename(from, to, ec);
    return ec ? "cannot move " + utf8Of(from) + ": " + ec.message() : std::string();
}

// Moves and writes, and puts everything back when one of them fails
struct Step {
    std::vector<AssetRename::Move> moves;
    std::vector<AssetRename::Change> changes; // file: where it is once moved
};
std::string run(const std::string& project, const Step& step) {
    const fs::path root = pathOf(project);
    size_t moved = 0, written = 0;
    std::string error;
    for (; moved < step.moves.size(); ++moved)
        if (error = moveFile(root / pathOf(step.moves[moved].from), root / pathOf(step.moves[moved].to)); !error.empty()) break;
    if (error.empty())
        for (; written < step.changes.size(); ++written)
            if (!writeFile(joinPath(project, step.changes[written].file), step.changes[written].after)) {
                error = "cannot write " + step.changes[written].file;
                break;
            }
    if (error.empty()) return {};
    for (size_t i = 0; i < written; ++i) writeFile(joinPath(project, step.changes[i].file), step.changes[i].before);
    for (size_t i = moved; i-- > 0;) {
        moveFile(root / pathOf(step.moves[i].to), root / pathOf(step.moves[i].from));
        removeEmpty(root, folderOf(step.moves[i].to));
    }
    return error;
}

// ---------------------------------------------------------------- What was renamed: build/undo-rename/<n>/

struct RenameHistory {
    fs::path folder;
    std::vector<int> numbers; // oldest first
    explicit RenameHistory(const std::string& project) : folder(pathOf(project) / "build" / "undo-rename") {
        std::error_code ec;
        for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
            const std::string name = utf8Of(it->path().filename());
            if (!name.empty() && name.size() < 10 && name.find_first_not_of("0123456789") == std::string::npos) numbers.push_back(std::stoi(name));
        }
        std::sort(numbers.begin(), numbers.end());
    }
    std::string path(int n, const std::string& name) const { return utf8Of(folder / std::to_string(n) / pathOf(name)); }
    void remove(int n) const {
        std::error_code ec;
        fs::remove_all(folder / std::to_string(n), ec);
    }
    // list.txt: "asset", "move" and "text" lines with tabs; <i>.before and <i>.after are the texts
    bool add(const AssetRename& plan, const Step& step) {
        const int n = numbers.empty() ? 1 : numbers.back() + 1;
        remove(n);
        std::string list = "asset\t" + plan.from + "\t" + plan.to + "\n";
        for (const AssetRename::Move& m : step.moves) list += "move\t" + m.from + "\t" + m.to + "\n";
        bool ok = true;
        for (size_t i = 0; i < step.changes.size(); ++i) {
            const std::string name = std::to_string(i);
            list += "text\t" + step.changes[i].file + "\t" + std::to_string(step.changes[i].places) + "\n";
            ok = ok && writeFile(path(n, name + ".before"), step.changes[i].before) && writeFile(path(n, name + ".after"), step.changes[i].after);
        }
        if (!ok || !writeFile(path(n, "list.txt"), list)) {
            remove(n);
            return false;
        }
        numbers.push_back(n);
        return true;
    }
    bool read(int n, AssetRename& plan, Step& step) const {
        std::string list;
        if (!readFile(path(n, "list.txt"), list)) return false;
        bool ok = true;
        eachLine(list, [&](const Line& line) {
            const size_t first = line.text.find('\t'), second = first == std::string_view::npos ? first : line.text.find('\t', first + 1);
            if (second == std::string_view::npos) return;
            const std::string kind(line.text.substr(0, first)), a(line.text.substr(first + 1, second - first - 1)), b(line.text.substr(second + 1));
            if (kind == "asset") plan.from = a, plan.to = b;
            else if (kind == "move") step.moves.push_back({a, b});
            else if (kind == "text") {
                const std::string name = std::to_string(step.changes.size());
                AssetRename::Change c{a, {}, {}, std::atoi(b.c_str())};
                ok = ok && readFile(path(n, name + ".before"), c.before) && readFile(path(n, name + ".after"), c.after);
                step.changes.push_back(std::move(c));
            }
        });
        return ok && !plan.from.empty();
    }
};

} // namespace

// ---------------------------------------------------------------- Finding

std::vector<AssetUse> assetUses(const std::string& project, const std::string& assetName) {
    std::vector<AssetUse> out;
    const std::string asset = cleanAsset(assetName);
    if (asset.empty()) return out;
    const std::vector<ProjectFile> files = projectFiles(project);
    Targets targets;
    bool folder = false;
    std::vector<std::string> wanted = assetsOf(files, asset, &folder);
    if (wanted.empty()) wanted.push_back(asset); // gone: who still names it?
    for (const std::string& a : wanted) addTarget(targets, a, {});
    if (folder) targets.folders[asset] = {asset, {}};
    targets.finish();
    const std::set<std::string> all, own(wanted.begin(), wanted.end());
    search(project, files, {targets, all}, [&](const ProjectFile& f, const std::string& text, std::vector<Hit>& hits) {
        if (!folder) std::erase_if(hits, [&](const Hit& h) { return h.asset == f.asset; }); // its own name in its first comment
        addUses(f, text, hits, out);
    });
    return out;
}

std::vector<std::string> assetsNamedBy(const std::string& project, const std::string& assetName) {
    const std::string asset = cleanAsset(assetName);
    const std::vector<ProjectFile> files = projectFiles(project);
    const auto file = std::find_if(files.begin(), files.end(), [&](const ProjectFile& f) { return !f.asset.empty() && f.asset == asset; });
    if (file == files.end()) return {};
    Targets targets;
    for (const ProjectFile& f : files)
        if (!f.asset.empty()) addTarget(targets, f.asset, {});
    targets.finish();
    std::set<std::string> out;
    const std::set<std::string> all;
    search(project, {*file}, {targets, all}, [&](const ProjectFile&, const std::string&, std::vector<Hit>& hits) {
        for (const Hit& h : hits)
            if (h.asset != asset && (h.kind == AssetUse::Kind::Path || h.kind == AssetUse::Kind::Name)) out.insert(h.asset);
    });
    return {out.begin(), out.end()};
}

// ---------------------------------------------------------------- Renaming

int AssetRename::places() const {
    int n = 0;
    for (const Change& c : changes) n += c.places;
    return n;
}

std::vector<AssetUse> AssetRename::left() const {
    std::vector<AssetUse> out;
    for (const AssetUse& u : uses)
        if (!u.byHand.empty() && (u.kind == AssetUse::Kind::Path || u.kind == AssetUse::Kind::Name)) out.push_back(u);
    return out;
}

AssetRename planRename(const std::string& project, const std::string& fromName, const std::string& toName) {
    AssetRename plan;
    plan.project = project;
    const std::string from = plan.from = cleanAsset(fromName), to = plan.to = cleanAsset(toName);
    const auto fail = [&](const std::string& why) {
        plan.error = why;
        plan.moves.clear();
        plan.changes.clear();
        return plan;
    };
    if (!pathExists(joinPath(project, "mealkit.project"))) return fail("no project (mealkit.project) in " + project);
    if (from.empty()) return fail("give the asset, as a path under assets");
    if (const std::string why = badPath(to); !why.empty()) return fail(why);
    if (from == to) return fail("this is its name already");
    if (startsWith(from, kModules) || startsWith(to, kModules)) return fail("a module's files are changed in the module's own repository");

    const std::vector<ProjectFile> files = projectFiles(project);
    const std::set<std::string> all = assetSet(files);
    bool folder = false, anyLanguage = false;
    const std::vector<std::string> wanted = assetsOf(files, from, &folder, &anyLanguage);
    if (wanted.empty()) return fail("no such file or folder under assets: " + from);
    if (folder && from.find('/') == std::string::npos) return fail("the engine looks for this kind of file in " + from + ", so the folder keeps its name");
    if (folder && startsWith(to, from + "/")) return fail("a folder can't move into itself");
    if (folder && lower(from) == lower(to) && samePlace(pathOf(project) / "assets" / pathOf(from), pathOf(project) / "assets" / pathOf(to)))
        return fail("this disk doesn't tell capital from small letters in the name of a folder: rename it to something else first");
    if (to.find('/') == std::string::npos) return fail("give the folder of its kind too, such as " + from.substr(0, from.find('/') + 1) + to);
    if (from.find(' ') == std::string::npos && to.find(' ') != std::string::npos) return fail("a name with a space can't be written in lists of files, such as the clips of a sound event");

    // What moves. Voices move in every language, because events name them without one
    std::map<std::string, std::string> moves;
    for (const std::string& a : wanted) {
        if (!folder && fixedName(a)) return fail("the engine opens it by this name");
        if (anyLanguage) {
            std::string language, rest;
            voice(a, language, rest);
            if (!startsWith(to, kVoices)) return fail("voices stay in " + std::string(kVoices));
            moves[a] = std::string(kVoices) + language + "/" + to.substr(kVoices.size());
        } else moves[a] = folder ? to + a.substr(from.size()) : to;
    }
    for (const auto& [a, next] : std::map<std::string, std::string>(moves)) {
        std::string language, rest, nextLanguage, nextRest;
        if (!voice(a, language, rest)) continue;
        if (!voice(next, nextLanguage, nextRest)) return fail("a voice stays in the folder of a language, " + std::string(kVoices) + language + "/...");
        if (rest == nextRest) continue; // the language itself
        if (language != nextLanguage) return fail("a voice keeps its language: rename it below " + std::string(kVoices) + language + "/");
        std::string otherLanguage, otherRest;
        for (const std::string& other : all)
            if (voice(other, otherLanguage, otherRest) && otherRest == rest) moves[other] = std::string(kVoices) + otherLanguage + "/" + nextRest;
    }
    // A shader made from a material graph, and the graph, have one name
    for (const auto& [a, next] : std::map<std::string, std::string>(moves)) {
        const bool surface = endsWith(a, kSurface), graph = endsWith(a, kGraph);
        if (!startsWith(a, kShaders) || (!surface && !graph)) continue;
        const std::string_view mine = surface ? kSurface : kGraph, others = surface ? kGraph : kSurface;
        const std::string other = a.substr(0, a.size() - mine.size()) + std::string(others);
        std::string text;
        if (all.count(other) && !moves.count(other) && endsWith(next, mine) && readText(project, std::string(kAssets) + (surface ? a : other), text) && startsWith(text, "// Generated by MkRender from "))
            moves[other] = next.substr(0, next.size() - mine.size()) + std::string(others);
    }

    Targets targets;
    for (const auto& [a, next] : moves) {
        if (endingOf(a) != endingOf(next)) return fail(endingOf(a).empty() ? "it has no ending, and the new name has one" : "the ending stays " + endingOf(a));
        if (all.count(next) && !moves.count(next) && !samePlace(pathOf(project) / "assets" / pathOf(a), pathOf(project) / "assets" / pathOf(next))) return fail(next + " is there already");
        if (const auto name = shortName(a)) {
            const auto nextName = shortName(next);
            if (!nextName || nextName->what != name->what) return fail("the game finds a" + std::string(std::strchr("aeiou", name->what[0]) ? "n " : " ") + std::string(name->what) + " only in " + a.substr(0, a.find('/') + 1));
        }
        addTarget(targets, a, next);
        plan.moves.push_back({std::string(kAssets) + a, std::string(kAssets) + next});
    }
    if (folder) {
        targets.folders[from] = {from, to};
        for (const auto& [a, next] : moves)
            for (std::string sub = folderOf(a), nextSub = folderOf(next); sub.size() > from.size() && startsWith(sub, from + "/"); sub = folderOf(sub), nextSub = folderOf(nextSub))
                targets.folders[sub] = {sub, nextSub};
    }
    targets.finish();

    // MkUI's files of a screen
    std::set<std::string> stems;
    for (const std::string& a : all)
        if (isScreen(a)) stems.insert(screenStem(a));
    walk(pathOf(project) / "art" / "ui", "art/ui/", {}, [&](const std::string& p) {
        const std::string name = fileOf(p);
        std::string mine;
        for (size_t end = name.find_first_of(".@"); end != std::string::npos; end = name.find_first_of(".@", end + 1))
            if (stems.count(name.substr(0, end))) mine = name.substr(0, end); // the longest: hud.small is a screen too
        if (mine.empty()) return;
        for (const auto& [a, next] : moves)
            if (isScreen(a) && isScreen(next) && screenStem(a) == mine && screenStem(next) != mine) {
                plan.moves.push_back({p, folderOf(p) + "/" + screenStem(next) + name.substr(mine.size())});
                break;
            }
    });
    for (const AssetRename::Move& m : plan.moves)
        if (!startsWith(m.to, kAssets) && pathExists(joinPath(project, m.to)) && !samePlace(pathOf(project) / pathOf(m.from), pathOf(project) / pathOf(m.to))) return fail(m.to + " is there already");

    search(project, files, {targets, all, true}, [&](const ProjectFile& f, const std::string& text, std::vector<Hit>& hits) {
        std::vector<AssetUse> found;
        addUses(f, text, hits, found);
        AssetRename::Change change{f.path, text, {}, 0};
        size_t at = 0;
        for (size_t i = 0; i < hits.size(); ++i) {
            if (!found[i].byHand.empty()) continue;
            change.after.append(text, at, hits[i].at - at);
            change.after += hits[i].next;
            at = hits[i].at + hits[i].size;
            ++change.places;
        }
        change.after.append(text, at);
        if (change.places && change.after != text) plan.changes.push_back(std::move(change));
        plan.uses.insert(plan.uses.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
    });
    return plan;
}

std::string applyRename(const AssetRename& plan, bool anyway) {
    if (!plan.error.empty()) return plan.error;
    if (plan.moves.empty()) return "nothing to rename";
    if (const size_t left = plan.left().size(); left && !anyway) return std::to_string(left) + " use(s) can't be changed here and would lead nowhere";
    Step step{plan.moves, plan.changes};
    std::string now;
    for (AssetRename::Change& c : step.changes) {
        if (!readFile(joinPath(plan.project, c.file), now) || now != c.before) return c.file + " was changed in the meantime: try again";
        for (const AssetRename::Move& m : step.moves)
            if (m.from == c.file) {
                c.file = m.to;
                break;
            }
    }
    RenameHistory history(plan.project);
    if (!history.add(plan, step)) return "cannot write " + utf8Of(history.folder) + ", where the files for undo go";
    if (const std::string error = run(plan.project, step); !error.empty()) {
        history.remove(history.numbers.back());
        return error;
    }
    for (const AssetRename::Move& m : step.moves)
        if (folderOf(plan.from) != folderOf(m.from).substr(std::min(kAssets.size(), folderOf(m.from).size()))) removeEmpty(pathOf(plan.project), folderOf(m.from)); // a folder that moved
    while (static_cast<int>(history.numbers.size()) > kKeptRenames) {
        history.remove(history.numbers.front());
        history.numbers.erase(history.numbers.begin());
    }
    return {};
}

std::string undoRename(const std::string& project, AssetRename* done, bool dryRun) {
    const RenameHistory history(project);
    if (history.numbers.empty()) return "no rename is left to take back";
    const int n = history.numbers.back();
    AssetRename plan;
    plan.project = project;
    Step step, back;
    if (!history.read(n, plan, step)) return "cannot read " + history.path(n, "list.txt");
    plan.moves = step.moves;
    plan.changes = step.changes;
    std::string now;
    for (const AssetRename::Move& m : step.moves) {
        if (!pathExists(joinPath(project, m.to))) return m.to + " isn't there anymore";
        if (pathExists(joinPath(project, m.from)) && !samePlace(pathOf(project) / pathOf(m.from), pathOf(project) / pathOf(m.to))) return m.from + " is there again";
    }
    // Written once moved back, so where they were before
    for (const AssetRename::Change& c : step.changes) {
        if (!readFile(joinPath(project, c.file), now) || now != c.after) return c.file + " was changed after the rename, so taking it back would lose the change";
        std::string file = c.file;
        for (const AssetRename::Move& m : step.moves)
            if (m.to == file) {
                file = m.from;
                break;
            }
        back.changes.push_back({file, c.after, c.before, c.places});
    }
    for (size_t i = step.moves.size(); i-- > 0;) back.moves.push_back({step.moves[i].to, step.moves[i].from});
    if (!dryRun) {
        if (const std::string error = run(project, back); !error.empty()) return error;
        for (const AssetRename::Move& m : back.moves) removeEmpty(pathOf(project), folderOf(m.from));
        history.remove(n);
    }
    if (done) *done = std::move(plan);
    return {};
}

// ---------------------------------------------------------------- Command line

namespace {

void print(const AssetUse& u, const char* mark) {
    std::printf("  %s%s", mark, u.file.c_str());
    if (u.line > 0) std::printf(":%d", u.line);
    std::printf(": %s\n", u.text.c_str());
}

// The places that count, then the others
void printUses(const std::vector<AssetUse>& uses) {
    using Kind = AssetUse::Kind;
    for (const AssetUse& u : uses)
        if ((u.kind == Kind::Path || u.kind == Kind::Name) && u.byHand.empty()) print(u, "");
    std::string why;
    for (const AssetUse& u : uses)
        if ((u.kind == Kind::Path || u.kind == Kind::Name) && !u.byHand.empty()) {
            if (u.byHand != why) std::printf("  by hand, %s:\n", (why = u.byHand).c_str());
            print(u, "  ");
        }
    for (const AssetUse& u : uses)
        if (u.kind == Kind::Comment) print(u, "comment ");
    for (const AssetUse& u : uses)
        if (u.kind == Kind::Maybe) print(u, "maybe ");
}

} // namespace

int runReferences(int argc, char** argv) {
    std::string project, uses, from, to;
    bool undo = false, dryRun = false, anyway = false;
    for (int i = 1; i < argc; ++i) {
        const auto value = [&](const char* name, std::string& out) {
            if (std::strcmp(argv[i], name) != 0 || i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (value("--project", project) || value("--uses", uses) || value("--rename-asset", from) || value("--to", to)) continue;
        if (std::strcmp(argv[i], "--undo-rename") == 0) undo = true;
        else if (std::strcmp(argv[i], "--dry-run") == 0) dryRun = true;
        else if (std::strcmp(argv[i], "--anyway") == 0) anyway = true;
    }
    if (uses.empty() && from.empty() && !undo) return -1;
    const bool open = !project.empty() && pathExists(joinPath(project, "mealkit.project"));
    constexpr const char* kNoProject = "--project <folder with mealkit.project> is missing";
    if (!uses.empty()) {
        if (!open) return std::printf("USES FAIL %s: %s\n", uses.c_str(), kNoProject), 1;
        const std::vector<AssetUse> found = assetUses(project, uses);
        std::set<std::string> files;
        int count = 0;
        for (const AssetUse& u : found)
            if (u.kind == AssetUse::Kind::Path || u.kind == AssetUse::Kind::Name) ++count, files.insert(u.file);
        const std::string path = joinPath(project, std::string(kAssets) + cleanAsset(uses));
        std::printf("USES ok %s: %d use(s) in %zu file(s)%s\n", cleanAsset(uses).c_str(), count, files.size(),
                    pathExists(path) || startsWith(cleanAsset(uses), kModules) || startsWith(cleanAsset(uses), kVoices) ? "" : ", but there is no such file");
        printUses(found);
        return 0;
    }
    if (undo) {
        AssetRename done;
        const std::string error = open ? undoRename(project, &done, dryRun) : kNoProject;
        if (!error.empty()) return std::printf("UNDO FAIL rename: %s\n", error.c_str()), 1;
        std::printf("UNDO %s %s %s %s again, %d place(s) in %zu file(s)\n", dryRun ? "preview" : "ok", done.to.c_str(), dryRun ? "would be" : "is", done.from.c_str(), done.places(), done.changes.size());
        return 0;
    }
    AssetRename plan;
    if (!open) plan.error = kNoProject;
    else if (to.empty()) plan.error = "--to <new path> is missing";
    else plan = planRename(project, from, to);
    const std::string title = (plan.from.empty() ? from : plan.from) + " -> " + (plan.to.empty() ? to : plan.to);
    const std::string error = !plan.error.empty() ? plan.error : dryRun ? std::string() : applyRename(plan, anyway);
    if (!error.empty()) {
        std::printf("RENAME FAIL %s: %s\n", title.c_str(), error.c_str());
        if (plan.error.empty() && !plan.left().empty()) {
            printUses(plan.left());
            std::printf("  --anyway renames and leaves them\n");
        }
        return 1;
    }
    std::printf("RENAME %s %s: %d place(s) in %zu file(s)%s\n", dryRun ? "preview" : "ok", title.c_str(), plan.places(), plan.changes.size(), dryRun ? ", nothing is written yet" : "");
    if (plan.moves.size() > 1)
        for (const AssetRename::Move& m : plan.moves) std::printf("  moves %s -> %s\n", m.from.c_str(), m.to.c_str());
    printUses(plan.uses);
    return 0;
}

} // namespace mkcontract
