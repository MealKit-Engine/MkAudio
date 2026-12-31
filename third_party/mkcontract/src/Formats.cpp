#include "mkcontract/Formats.h"

#include "mkcontract/Files.h"
#include "mkcontract/Text.h"

#include <algorithm>
#include <system_error>

namespace mkcontract {
namespace fs = std::filesystem;

namespace {

constexpr const char* kRecordingMagic = "MKINPUT1";

bool startsWith(std::string_view s, std::string_view start) { return s.substr(0, start.size()) == start; }

// "modules/<name>/assets/x" as "assets/x"
std::string_view inProject(std::string_view path) {
    if (!startsWith(path, "modules/")) return path;
    const size_t end = path.find('/', 8);
    return end == std::string_view::npos || !startsWith(path.substr(end + 1), "assets/") ? path : path.substr(end + 1);
}

// Of git: "<<<<<<< ours", "=======" and ">>>>>>> theirs", each on a line of its own
bool mergeMarker(std::string_view line) { return startsWith(line, "<<<<<<< ") || startsWith(line, ">>>>>>> ") || startsWith(line, "||||||| "); }

} // namespace

const std::vector<Format>& formats() {
    static const std::vector<Format> all = {
        {"mealkit.project", "", "project", 1, "", "Name, engine and settings of the project"},
        {"*.events", "assets", "audio-events", 3, "MkAudio", "Sound events, buses, snapshots and music"},
        {"*.ui", "assets/ui", "ui", 1, "MkUI", "Screens, components and the theme"},
        {"*.uitest", "art/ui/tests", "ui-test", 1, "MkUI", "Screen tests"},
        {"*.fx", "assets/effects", "effect", 2, "MkFx", "Particle effects"},
        {"*.scene", "assets", "scene", 6, "MkRender", "Scenes"},
        {"*.prefab", "assets", "prefab", 2, "MkRender", "Objects placed together"},
        {"*.scatter", "assets", "scatter", 1, "MkRender", "Things scattered over a terrain"},
        {"*.table", "assets", "table", 1, "MkEditor", "Rows of game data"},
        {"*.tuning", "assets", "tuning", 1, "MkEditor", "Values of the game's tuning struct"},
        {"*.bindings", "assets", "bindings", 1, "", "Input actions and their keys"},
        {"*.feedback", "assets", "feedback", 1, "", "What events of the game look and sound like"},
        {"*.anim", "assets", "anim", 1, "", "Animation tables"},
        {"*.cutscene", "assets", "cutscene", 1, "", "Cutscenes"},
        {"*.compose", "assets", "compose", 1, "", "Module composition"},
        {"*.dialogue", "assets", "dialogue", 1, "", "Dialogue of the dialogue module"},
        {"*.quest", "assets", "quest", 1, "", "Quests of the quest module"},
        {"*.txt", "assets/strings", "strings", 1, "", "Texts of one language"},
        {"*.scenario", "tests", "", 1, "MkQA", "Scenario tests"},
        {"*.rec", "tests", "", 3, "MkQA", "Input recordings", kRecordingMagic},
        {"*.profile", "profiles", "profile", 1, "", "Build profiles"},
        {"settings.txt", "qa", "qa-settings", 1, "MkQA", "Settings of MkQA"},
    };
    return all;
}

const Format* formatOf(std::string_view path) {
    path = inProject(path);
    for (const Format& f : formats()) {
        const std::string_view folder = f.folder, files = f.files;
        std::string_view name = path;
        if (!folder.empty()) {
            if (!startsWith(path, folder) || path.size() <= folder.size() || path[folder.size()] != '/') continue;
            name = path.substr(folder.size() + 1);
        }
        if (files[0] != '*') {
            if (name == files) return &f;
        } else if (const std::string_view ending = files.substr(1); name.size() > ending.size() && name.substr(name.size() - ending.size()) == ending) return &f;
    }
    return nullptr;
}

std::vector<Finding> checkFormat(const Format& format, std::string_view bytes) {
    if (format.binary()) {
        if (!startsWith(bytes, format.magic)) return {{true, 0, std::string("it doesn't start with ") + format.magic}};
        const size_t at = std::string_view(format.magic).size();
        if (bytes.size() < at + 4) return {{true, 0, "it ends in its header"}};
        uint32_t version = 0;
        for (size_t i = 0; i < 4; ++i) version |= static_cast<uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
        if (version == 0) return {{true, 0, "version 0"}};
        if (version > format.version) return {{false, 0, "version " + std::to_string(version) + " is newer than this check knows (" + std::to_string(format.version) + ")"}};
        return {};
    }
    if (!validUtf8(bytes)) return {{true, 0, "it isn't UTF-8 text"}};
    if (startsWith(bytes, "\xEF\xBB\xBF")) bytes.remove_prefix(3);
    std::vector<Finding> out;
    bool content = false, had = false; // a line that isn't a comment, a format line
    int number = 0;
    while (!bytes.empty()) {
        const size_t end = bytes.find('\n');
        const std::string_view raw = bytes.substr(0, end);
        bytes.remove_prefix(end == std::string_view::npos ? bytes.size() : end + 1);
        ++number;
        if (mergeMarker(raw)) out.push_back({true, number, "a merge that wasn't finished: choose what stays and take the marker lines out"});
        if (*format.kind == '\0') continue;
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        if (startsWith(line, "@format")) {
            FormatLine f;
            if (parseFormatLine(line, f) != FormatParse::Ok) out.push_back({true, number, "expected \"@format " + std::string(format.kind) + " <version>\""});
            else if (f.kind != format.kind) out.push_back({true, number, "this is a '" + f.kind + "' file, expected '" + format.kind + "'"});
            else if (had) out.push_back({true, number, "a second format line"});
            else if (content) out.push_back({true, number, "the format line comes before everything but comments"});
            else if (f.version > format.version)
                out.push_back({false, number, "version " + std::to_string(f.version) + " is newer than this check knows (" + std::to_string(format.version) + ")"});
            had = true;
        } else content = true;
    }
    return out;
}

std::vector<CheckedFile> checkFormats(const std::string& project) {
    const fs::path root = pathOf(project);
    std::vector<std::string> files;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code ignored;
        const std::string name = utf8Of(it->path().filename());
        if (it->is_directory(ignored)) {
            if (name[0] == '.' || (it.depth() == 0 && (name == "build" || name == "export"))) it.disable_recursion_pending();
            continue;
        }
        std::string file = utf8Of(it->path().lexically_relative(root));
        std::replace(file.begin(), file.end(), '\\', '/');
        if (formatOf(file)) files.push_back(std::move(file));
    }
    std::sort(files.begin(), files.end());
    std::vector<CheckedFile> out;
    for (std::string& file : files) {
        std::string bytes;
        std::vector<Finding> findings;
        if (!readFile(joinPath(project, file), bytes)) findings.push_back({true, 0, "cannot read it"});
        else findings = checkFormat(*formatOf(file), bytes);
        out.push_back({std::move(file), std::move(findings)});
    }
    return out;
}

} // namespace mkcontract
