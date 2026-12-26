#pragma once

#include <string>
#include <vector>

// A game project folder (docs/CONTRACT.md "Project file"): what hosts and tools show of it and how they open it.
namespace mkcontract {

inline constexpr const char* kProjectFile = "mealkit.project";
// Program names without the extension. Engines before 0.9.63 and Managers before 0.8 have the old ones
inline constexpr const char* kEditorExe = "MkEditor";
inline constexpr const char* kOldEditorExe = "MealKitEditor";
inline constexpr const char* kManagerExe = "MkManager";
inline constexpr const char* kOldManagerExe = "MealKitManager";

struct ProjectInfo {
    std::string directory;     // normalizeDirectory form
    std::string name;
    std::string engine;        // the engine line as an absolute folder (blank if absent: the engine repo itself or a sample inside it)
    std::string engineVersion; // engine version that created or upgraded the project
    std::string created;
    std::string icon;          // "icon" line (relative path; blank: icon.png)
    bool valid = false;        // the folder has mealkit.project with a name
};

// Reads <directory>/mealkit.project. out.directory is set even when it returns false (no file or no name)
bool readProject(const std::string& directory, ProjectInfo& out);
// The icon's file: the "icon" line, else icon.png. Blank when there is no such file (hosts draw the MealKit logo)
std::string projectIconFile(const ProjectInfo& project);
// Newest write time among mealkit.project and the files two levels down (build/, export/, out/ and dot folders skipped), unix
// seconds; 0 if unknown. Reads at most a few thousand entries
long long projectModified(const std::string& directory);

// Existing projects for a start screen or a switcher: favorites first, then recently opened ones, at most `most`. Reads files:
// call it when the list opens, not every frame
std::vector<ProjectInfo> knownProjects(size_t most);

// The built editor of an engine folder (build/<os>/Editor since engine 0.9.13, build/Editor before; under either name), blank if none
std::string engineEditor(const std::string& engineDirectory);
// The installed MkManager (<user folder>/manager, under either name), blank if none
std::string installedManager();
// The engine folder a project opens with: its engine line, else the nearest engine at or above its folder (samples inside the
// engine repo have no engine line). Blank when that folder isn't an engine on this PC
std::string projectEngine(const ProjectInfo& project);

} // namespace mkcontract
