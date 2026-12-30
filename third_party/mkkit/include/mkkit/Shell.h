#pragma once

// The commands of a whole suite tool: its table (Commands.h) plus the command palette (Ctrl+P) and the shortcuts window
// (F1) every app has. The app fills the table, calls frame() once a frame and draws its menus with commands.menuItem().
#include "Commands.h"
#include "Dock.h"
#include "Palette.h"
#include "Settings.h"

#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace mkkit {

// Where the manual (MealKit-Docs, online in English and Korean) says something about the app
struct Help {
    std::string page;    // "manual/sound.html"; empty: no Help menu
    std::string section; // the app's place on it, a label of the page
    std::vector<std::pair<const char*, const char*>> panels; // a panel's id (Dock.h) and its "page.html#label", or "#label" on the page above
    std::string about;   // "MkFx 0.9.0": the last line of the Help menu
};
// https://mealkit.readthedocs.io/<language>/latest/<page>#<section>: Korean, or English for every other language
std::string manualUrl(const std::string& page, const std::string& section = {});

class Shell {
public:
    Commands commands;
    Palette palette;
    DockArea dock;          // docked apps: dock.overViewport() each frame; adds "Maximize Panel" to the table
    ShortcutList shortcuts; // headings and fixed keys of the shortcuts window
    SettingsWindow settings; // "Settings" (Ctrl+,), in the table unless the app's own table has a command of that name
    Help help;              // set before setup: "Manual" (Shift+F1), which opens the part about the panel with the focus

    // translate: the app's tr(). userDir: where the user's shortcuts and recent palette picks are kept (prefDir, ends with
    // a separator; empty: nothing is read or written). "Command Palette", "Keyboard Shortcuts" and
    // "Maximize Panel" (apps with a dock space) are added to the table
    void setup(Translate translate, const std::string& userDir, bool iconFont, std::vector<Command> table);
    // Command line: --command (queued) and --palette
    void commandLine(const std::vector<std::string>& queued, const char* paletteQuery);
    // Once a frame, after ImGui::NewFrame: runs the shortcuts and draws the palette and the shortcuts window
    void frame(const Palette::Source& source = {}, bool blocked = false);
    // Items of the open menu for the panels that can be closed (Dock.h), a check mark on the open ones: opens and brings to the
    // front, or closes. Each name is a command that calls dock.show(name)
    void panelItems(std::initializer_list<const char*> names);
    // The end of the View menu: the "Layouts" submenu (saved arrangements of the panels, in <userDir>/layouts) and "Settings"
    void viewItems();
    // The whole Help menu, last in the menu bar: the manual and the shortcuts
    void helpMenu();
    // Saved layouts by name, for a host with menus of its own. save: "" or why not
    std::vector<std::string> layouts() const;
    std::string saveLayout(const std::string& name);
    bool loadLayout(const std::string& name);
    void deleteLayout(const std::string& name);
    void openManual();

    void showShortcuts() { m_showShortcuts = m_focus = true; }

private:
    void drawShortcutWindow();
    void drawLayoutName();
    std::string m_layoutFolder;       // empty: nothing is kept
    bool m_askLayout = false;         // "Save Layout As..." was picked
    char m_layoutName[64] = {};
    std::string m_layoutProblem;
    std::string m_manualFailed;       // the address no browser opened for
    bool m_showShortcuts = false, m_focus = false;
};

} // namespace mkkit
