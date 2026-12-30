#pragma once

// The command table of a suite app (engine docs/TOOL_DESIGN.md section 4 "Commands"): menus, shortcuts, the command
// palette (Palette.h) and the shortcuts list (F1) all read this one table, so a shortcut shown in a menu is the one that
// works. The editor's table moved here. An app with nothing special uses Shell.h, which owns the table and the windows.
#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace mkkit {

// The suite's shortcuts: the same job has the same key in every app
namespace keys {
inline constexpr ImGuiKeyChord kSave = ImGuiMod_Ctrl | ImGuiKey_S;
inline constexpr ImGuiKeyChord kOpen = ImGuiMod_Ctrl | ImGuiKey_O;
inline constexpr ImGuiKeyChord kNew = ImGuiMod_Ctrl | ImGuiKey_N;
inline constexpr ImGuiKeyChord kUndo = ImGuiMod_Ctrl | ImGuiKey_Z;
inline constexpr ImGuiKeyChord kRedo = ImGuiMod_Ctrl | ImGuiKey_Y;
inline constexpr ImGuiKeyChord kRedoAlt = ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z;
inline constexpr ImGuiKeyChord kFind = ImGuiMod_Ctrl | ImGuiKey_F;
inline constexpr ImGuiKeyChord kPalette = ImGuiMod_Ctrl | ImGuiKey_P;
inline constexpr ImGuiKeyChord kSettings = ImGuiMod_Ctrl | ImGuiKey_Comma;
inline constexpr ImGuiKeyChord kShortcuts = ImGuiKey_F1;
inline constexpr ImGuiKeyChord kManual = ImGuiMod_Shift | ImGuiKey_F1;
inline constexpr ImGuiKeyChord kRefresh = ImGuiKey_F5; // occasional screens; work screens play with F5
inline constexpr ImGuiKeyChord kDuplicate = ImGuiMod_Ctrl | ImGuiKey_D;
inline constexpr ImGuiKeyChord kDelete = ImGuiKey_Delete;
inline constexpr ImGuiKeyChord kRename = ImGuiKey_F2;
inline constexpr ImGuiKeyChord kMaximize = ImGuiMod_Shift | ImGuiKey_Space;
} // namespace keys

// The app's tr(): command and section names in the table are the English source texts (mark them with trn())
using Translate = const char* (*)(const char*);

enum CommandFlags : int {
    kRepeat = 1,      // holding the keys runs it again (undo, redo)
    kWhileTyping = 2, // also while a text field has the keyboard (save)
    kNotInPalette = 4,
    kSharesKey = 8,   // has the same key as a command that is enabled at other times (play and stop): not a conflict
};

struct Command {
    const char* name = "";         // English source text: shown through tr(), and the line's name in the shortcuts file
    ImGuiKeyChord chord = 0;       // 0: no shortcut
    ImGuiKeyChord chord2 = 0;      // a second shortcut doing the same thing
    std::function<bool()> enabled{}; // empty: always
    std::function<void()> run{};
    const char* section = nullptr; // heading in the shortcuts list; nullptr: the last heading
    int flags = 0;                 // CommandFlags
    std::function<bool()> available{}; // empty: always; false: in no menu, palette or list (a part the project doesn't have)
    // The shortcut applies only while this says so (Delete in the focused list); menus and the palette don't ask it
    std::function<bool()> keysApply{};
    ImGuiKeyChord defaultChord = 0, defaultChord2 = 0; // set by Commands::set (the user's file overrides chord and chord2)
};

class Commands {
public:
    Commands() = default;
    ~Commands();
    Commands(const Commands&) = delete; // tooltips look shortcuts up in the table set last (Controls.h nameTooltip)
    Commands& operator=(const Commands&) = delete;

    Translate translate = nullptr; // nullptr: the kit's text, else the English name

    void set(std::vector<Command> commands);
    std::vector<Command>& all() { return m_commands; }
    const std::vector<Command>& all() const { return m_commands; }
    Command* find(const char* name);

    // The name on screen: the app's translation, else the kit's
    const char* label(const char* english) const;
    static bool available(const Command& c) { return !c.available || c.available(); }
    static bool enabled(const Command& c) { return available(c) && (!c.enabled || c.enabled()); }
    static std::string chordText(ImGuiKeyChord chord); // "Ctrl+Shift+S", empty for 0
    // "Ctrl+Z" of the named command (tooltips); empty when it has none
    std::string shortcutOf(const char* name);
    // Runs the named command if it is enabled now
    bool run(const char* name);

    // A menu item of the open menu: name, shortcut and enabled state come from the table, glyph (the icon font's) before
    // the name. A name that isn't in the table asserts
    bool menuItem(const char* name, bool selected = false, const char* glyph = nullptr);

    // Once a frame, after ImGui::NewFrame. Nothing runs while blocked, while a modal dialog is open or while a key is
    // being picked in the shortcuts list. True when a shortcut ran its command
    bool runShortcuts(bool blocked = false);
    // Command line --command: runs one queued command per frame from the third one, like a person pressing keys
    void queue(const std::string& name) { m_queued.push_back(name); }
    std::function<void(const std::string& name, bool ran)> onQueued; // log; default: stdout

    // The user's own shortcuts: lines "<command> = <keys>" (empty keys: no shortcut) over the defaults. An empty path
    // keeps changes in memory only. Call after set()
    void loadShortcuts(const std::string& path, const std::string& header = {});
    // Gives the command this key as its only shortcut (0 clears it) and saves; the caller has dealt with its other user
    void setChord(std::size_t index, ImGuiKeyChord chord);
    void resetChord(std::size_t index);
    bool recording() const { return m_recording >= 0; }
    std::function<void(const std::string& message)> onWarning; // a line of the file it can't use; default: stdout

private:
    friend void drawShortcutList(Commands&, const struct ShortcutList&);
    void save();
    void warn(const std::string& message) const;

    std::vector<Command> m_commands;
    std::vector<std::string> m_queued;
    int m_queuedRun = 0;
    std::string m_path, m_header;
    // Rebinding in the shortcuts list
    int m_recording = -1; // command waiting for a key press, -1: none
    int m_pendingIndex = -1, m_pendingOther = -1; // a taken key waiting for the user's answer
    ImGuiKeyChord m_pendingChord = 0;
    char m_search[64] = {};
};

struct FixedShortcut {
    const char* name; // English (trn)
    const char* keys; // English (trn), "Right drag + WASD/QE"
};

struct ShortcutList {
    bool iconFont = true;
    std::vector<const char*> sections; // headings in order; commands without one go under the last
    // Lays out a row's name column and returns an id suffix for the key button; default: a Form.h row
    std::function<std::string(const char* label, const char* tooltip)> row;
    const char* fixedTitle = nullptr;  // heading of keys that can't be changed
    std::vector<FixedShortcut> fixed;
};

// Every command with its key: click a key, press the new one (Backspace clears, Esc cancels). Fills the current window
void drawShortcutList(Commands& commands, const ShortcutList& list);

} // namespace mkkit
