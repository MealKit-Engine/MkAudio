#pragma once

// The settings every program of the suite shares (language, theme, sizes) and the window that shows them (engine docs/TOOL_DESIGN.md
// section 4 "Settings"). Shell.h owns a SettingsWindow and adds its command; a program with a settings screen of its own (MkManager, the
// editor) puts sharedSettings() on it.
#include <functional>
#include <string>
#include <vector>

namespace mkkit {

class Commands;

enum class SettingChange { None, Saved, NotSaved }; // NotSaved: on for this run, the user folder can't be written
// Rows (Form.h) for the language, the theme, the size of everything, the size of text and, on Linux, the kind of window. A change is
// written at once and every open program follows
SettingChange sharedSettings();
const char* settingsWriteProblem(); // what to say for NotSaved

class SettingsWindow {
public:
    struct Page {
        const char* name;            // English source text (trn)
        std::function<void()> draw;  // rows
    };
    // The app's own pages, after "General". extra: more rows at the end of General
    std::vector<Page> pages;
    std::function<void()> extra;

    void open(const char* page = nullptr); // nullptr: the page shown last
    void close() { m_open = false; }
    bool isOpen() const { return m_open; }
    void draw(Commands& commands, const std::function<void()>& showShortcuts);

private:
    bool m_open = false, m_focus = false, m_failed = false;
    std::size_t m_page = 0;
};

} // namespace mkkit
