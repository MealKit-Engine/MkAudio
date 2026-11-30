#pragma once

// The commands of a whole suite tool: its table (Commands.h) plus the command palette (Ctrl+P) and the shortcuts window
// (F1) every app has. The app fills the table, calls frame() once a frame and draws its menus with commands.menuItem().
#include "Commands.h"
#include "Palette.h"

#include <string>
#include <vector>

namespace mkkit {

class Shell {
public:
    Commands commands;
    Palette palette;
    ShortcutList shortcuts; // headings and fixed keys of the shortcuts window

    // translate: the app's tr(). userDir: where the user's shortcuts and recent palette picks are kept (prefDir, ends with
    // a separator; empty: nothing is read or written). "Command Palette" and "Keyboard Shortcuts" are added to the table
    void setup(Translate translate, const std::string& userDir, bool iconFont, std::vector<Command> table);
    // Command line: --command (queued) and --palette
    void commandLine(const std::vector<std::string>& queued, const char* paletteQuery);
    // Once a frame, after ImGui::NewFrame: runs the shortcuts and draws the palette and the shortcuts window
    void frame(const Palette::Source& source = {}, bool blocked = false);
    void showShortcuts() { m_showShortcuts = m_focus = true; }

private:
    void drawShortcutWindow();
    bool m_showShortcuts = false, m_focus = false;
};

} // namespace mkkit
