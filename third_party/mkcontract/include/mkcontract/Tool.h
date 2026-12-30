#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Tool manifests (docs/CONTRACT.md "Tool manifest"). Each tool folder has mealkit-tool.txt:
//   # MealKit tool manifest
//   @format tool 1
//   name Audio
//   exe MealKitAudio.exe        (relative to the manifest folder, or absolute)
//   version 0.2.0
//   protocol 1                  (live connection contract version, live::kProtocol)
//   opens .events .wav          (optional: file extensions this tool opens)
//   summary Game sound events   (optional: one line hosts show under the name)
//   icon audio                  (optional: one keyword hosts pick a picture for, like module icons)
//   kind mcp                    (optional: "app" when missing, a window hosts open; "mcp" is an MCP server an AI client starts, so hosts don't)
//   runtime node                (optional: the program that runs exe, looked for in PATH: <runtime> "<exe>" ...)
//   checks 1                    (optional: it takes --check-files, mkcontract/Write.h)
// A tool is opened with: "<exe>" --project "<project folder>"
namespace mkcontract {

inline constexpr const char* kToolManifest = "mealkit-tool.txt";
inline constexpr const char* kToolFormat = "tool";
inline constexpr uint32_t kToolFormatVersion = 1;

struct ToolManifest {
    std::string folder; // folder holding the manifest
    std::string name, version;
    std::string exe; // absolute path
    uint32_t protocol = 0;
    std::vector<std::string> opens;    // ".events", ".wav"
    std::string summary, icon;         // optional: one line, one keyword
    std::string kind = "app", runtime; // optional: see above
    bool checks = false;               // optional: see above
    bool hasWindow() const { return kind == "app"; } // false: not in the Open menus of hosts (also a kind this reader doesn't know)
    std::vector<std::string> warnings; // unknown keys, newer format version (readers log them)
};

// Reads <folder>/mealkit-tool.txt. false with a reason if it can't be read or name, exe or protocol is missing
bool readToolManifest(const std::string& folder, ToolManifest& out, std::string* error = nullptr);

// Folders searched for tools, in order: extra (command line), <user folder>/tools, toolPath lines of editor settings
std::vector<std::string> toolSearchRoots(const std::vector<std::string>& extra = {});

// A root that has a manifest is one tool; otherwise each folder directly under it is checked.
// For the same name the first found wins. Sorted by name. Unreadable manifests go to errors ("<folder>: <reason>").
// Only the tools a host can open; all: the others too (kind "mcp"), for a host that lists or installs them
std::vector<ToolManifest> findTools(const std::vector<std::string>& roots, std::vector<std::string>* errors = nullptr, bool all = false);

// How an AI client starts a kind "mcp" tool for a project: {<runtime>, <exe>, "--project", <folder>} (no runtime: from <exe> on; no project: without it)
std::vector<std::string> toolCommand(const ToolManifest& tool, const std::string& project = {});

// Tools MkManager can install for this PC (its release index, filtered to the installed engines and this protocol), so other
// hosts can offer them too: <user folder>/available_tools.txt, "@format available-tools 1" then "name<TAB>version<TAB>summary<TAB>icon" lines.
// Written by the Manager whenever it reads the index; installed tools may be listed too (hosts skip names they found installed)
inline constexpr const char* kAvailableTools = "available_tools.txt";
struct AvailableTool {
    std::string name, version, summary, icon;
};
std::vector<AvailableTool> readAvailableTools();
bool writeAvailableTools(const std::vector<AvailableTool>& tools);

} // namespace mkcontract
