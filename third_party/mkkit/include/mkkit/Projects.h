#pragma once

// Choosing a project, the same in every app that opens one (engine docs/TOOL_DESIGN.md section 4 "Projects"): the picture of
// a project, the start screen of an app without one, the project menu in the menu bar and "Open in". The list is the user's own
// (mkcontract recent and favorite projects), so a project opened in one app is offered by all.
#include "List.h"

#include <mkcontract/Project.h>
#include <mkcontract/Tool.h>

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace mkkit {

// Dear ImGui texture of a project's icon, 0 when there is none yet. Apps on SDL_Renderer use ProjectIcons (ProjectIcons.h)
using ProjectIcon = std::function<ImTextureID(const mkcontract::ProjectInfo&)>;

// The icon with the suite's rounded corners; without a texture a gray tile with the first letter ("?" for no name)
void projectPicture(ImDrawList& draw, ImVec2 min, float size, ImTextureID icon, const std::string& name);

enum class ProjectPick {
    None,
    Open,   // directory() was picked
    Browse, // "Open folder...": the app shows its folder dialog
};

// The PNG of the MealKit logo, the icon of a project without its own (mkcontract::projectIconFile is empty)
struct PngBytes {
    const unsigned char* data;
    std::size_t size;
};
PngBytes projectLogoPng();

class ProjectPicker {
public:
    ProjectIcon icon;
    bool iconFont = true;
    // Starts a program and says when it can't (mkkit::launch in Launch.h for tools). args[0] is the exe. Empty: no "Open in"
    std::function<void(const std::string& name, const std::vector<std::string>& args)> launch;
    std::string self; // this app's name in its manifest, left out of "Open in"

    // The whole content region of a window: what the app is for, the recent projects and [Open folder...]
    ProjectPick startScreen(const char* title, const char* sentence);
    // In a menu bar, right-aligned and ending `fromRight` before the bar's end: the current project's name, a menu with the
    // other projects, [Open folder...] and "Open in". current: empty when none is open
    ProjectPick menu(const mkcontract::ProjectInfo& current, float fromRight);
    // The menu items of "Open in" alone (a context menu): the editor, the other installed tools
    void openInItems(const mkcontract::ProjectInfo& project);

    const std::string& directory() const { return m_directory; }

private:
    void refresh();
    bool rows(const char* skip, float width, bool large);
    std::vector<mkcontract::ProjectInfo> m_projects;
    std::vector<mkcontract::ToolManifest> m_tools;
    std::string m_editorFor, m_editor;
    std::string m_directory;
    int m_frame = -10; // last frame a list was drawn: files are read again when one appears
};

} // namespace mkkit
