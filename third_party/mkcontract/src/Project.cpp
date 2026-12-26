#include "mkcontract/Project.h"

#include "mkcontract/Files.h"
#include "mkcontract/User.h"

#include <algorithm>
#include <chrono>
#include <filesystem>

namespace mkcontract {
namespace fs = std::filesystem;
namespace {

#if defined(_WIN32)
constexpr const char* kOs = "windows";
constexpr const char* kExe = ".exe";
#elif defined(__APPLE__)
constexpr const char* kOs = "macos";
constexpr const char* kExe = "";
#else
constexpr const char* kOs = "linux";
constexpr const char* kExe = "";
#endif

bool isFile(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool isEngine(const fs::path& directory) { return isFile(directory / "VERSION") && isFile(directory / "tools" / "new_project.ps1"); }

} // namespace

bool readProject(const std::string& directory, ProjectInfo& out) {
    out = ProjectInfo{};
    out.directory = normalizeDirectory(directory);
    const std::string file = joinPath(out.directory, kProjectFile);
    if (!pathExists(file)) return false;
    out.name = readKey(file, "name");
    out.engine = readKey(file, "engine");
    // A relative engine line is relative to the project folder (same as build.ps1, CMakeLists.txt and editor.bat), not to the
    // working folder. A Windows path in a file read on another OS stays as it is
    if (!out.engine.empty()) {
        const fs::path engine = pathOf(out.engine);
        const bool drive = out.engine.size() > 1 && out.engine[1] == ':';
        if (!engine.is_absolute() && !drive && out.engine.front() != '/' && out.engine.front() != '\\')
            out.engine = normalizeDirectory(utf8Of(pathOf(out.directory) / engine));
    }
    out.engineVersion = readKey(file, "engineVersion");
    out.created = readKey(file, "created");
    out.icon = readKey(file, "icon");
    out.valid = !out.name.empty();
    return out.valid;
}

std::string projectIconFile(const ProjectInfo& project) {
    if (project.directory.empty()) return {};
    std::string icon = project.icon.empty() ? std::string("icon.png") : project.icon;
    std::replace(icon.begin(), icon.end(), '\\', '/');
    const fs::path file = pathOf(project.directory) / pathOf(icon);
    return isFile(file) ? utf8Of(file) : std::string();
}

long long projectModified(const std::string& directory) {
    std::error_code ec;
    const fs::path root = pathOf(directory);
    fs::file_time_type newest = fs::file_time_type::min();
    const auto consider = [&](const fs::path& path) {
        const fs::file_time_type t = fs::last_write_time(path, ec);
        if (!ec && t > newest) newest = t;
    };
    const auto skipped = [](const fs::path& path) {
        const std::string name = utf8Of(path.filename());
        return name.empty() || name[0] == '.' || name == "build" || name == "export" || name == "out";
    };
    consider(root / kProjectFile);
    int budget = 4000; // a huge folder doesn't stall the list
    for (fs::directory_iterator it(root, ec), end; !ec && it != end && budget > 0; it.increment(ec), --budget) {
        if (skipped(it->path())) continue;
        consider(it->path());
        if (!it->is_directory(ec)) continue;
        for (fs::directory_iterator sub(it->path(), ec); !ec && sub != end && budget > 0; sub.increment(ec), --budget) consider(sub->path());
        ec.clear();
    }
    if (newest == fs::file_time_type::min()) return 0;
    const auto system = std::chrono::time_point_cast<std::chrono::seconds>(newest - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
    return static_cast<long long>(system.time_since_epoch().count());
}

std::vector<ProjectInfo> knownProjects(size_t most) {
    std::vector<ProjectInfo> out;
    std::vector<std::string> seen;
    for (const std::vector<std::string>& list : {favoriteProjects(), recentProjects()})
        for (const std::string& directory : list) {
            if (out.size() >= most) return out;
            if (containsDirectory(seen, directory)) continue;
            seen.push_back(directory);
            ProjectInfo p;
            if (readProject(directory, p)) out.push_back(std::move(p));
        }
    return out;
}

std::string engineEditor(const std::string& engineDirectory) {
    if (engineDirectory.empty()) return {};
    const fs::path build = pathOf(engineDirectory) / "build";
    for (const fs::path& tree : {build / kOs / "Editor", build / "Editor"})
        for (const char* name : {kEditorExe, kOldEditorExe})
            if (const fs::path exe = tree / "bin" / (std::string(name) + kExe); isFile(exe)) return utf8Of(exe);
    return {};
}

std::string installedManager() {
    const std::string folder = userPath("manager");
    if (folder.empty()) return {};
    for (const char* name : {kManagerExe, kOldManagerExe})
        if (const fs::path exe = pathOf(folder) / (std::string(name) + kExe); isFile(exe)) return utf8Of(exe);
    return {};
}

std::string projectEngine(const ProjectInfo& project) {
    if (!project.engine.empty()) return isEngine(pathOf(project.engine)) ? project.engine : std::string();
    for (fs::path dir = pathOf(project.directory); !dir.empty(); dir = dir.parent_path()) {
        if (isEngine(dir)) return utf8Of(dir);
        if (dir == dir.parent_path()) break;
    }
    return {};
}

} // namespace mkcontract
