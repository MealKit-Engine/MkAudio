#pragma once

// Controls every suite app draws the same way (engine docs/TOOL_DESIGN.md sections 1, 3.2 and 4). Form rows and pills are in
// Form.h, the color field in ColorPicker.h.
#include <imgui.h>

#include <cstddef>
#include <functional>
#include <string>

namespace mkkit {

// Every checkbox and radio button goes through these, never ImGui::Checkbox/RadioButton: an unchecked one gets a gray 9
// outline, a checked one is filled with the accent and carries a gray 12 mark (TOOL_DESIGN 3.2)
bool checkbox(const char* label, bool* v);
bool radioButton(const char* label, bool active);

struct IconButton {
    bool iconFont = true;          // false (the font didn't load): the button shows its name instead of the glyph
    bool small = false;            // ImGui::SmallButton, for rows of text
    bool square = true;            // work screens: as wide as high; false: as wide as its text (occasional screens)
    const char* detail = nullptr;  // tooltip lines below the name: what it does, why it is disabled, what it keeps
    const char* shortcut = nullptr; // beside the name in the tooltip; nullptr: that of the command with this name (Commands.h)
    const char* suffix = nullptr;  // text after the glyph (a count)
    bool active = false;           // a toggle that is on: filled with the selection color
};

// An icon button, flat like the editor's: clear until hovered. The name is its tooltip (also while disabled) and its ID
bool iconButton(const char* glyph, const char* name, const IconButton& options = {});

// The tooltip of a control without words, for one that isn't an iconButton: the name with its shortcut beside it, then what
// it does in dimmer text, wrapped. name may hold both ("name\nwhat it does")
void nameTooltip(const char* name, const char* detail = nullptr, const char* shortcut = nullptr);
// Where nameTooltip finds the shortcut of a name on screen; Commands::set sets it, so every icon button of a command shows its key
void setShortcutLookup(std::string (*lookup)(const char* label));

// The accent bar at the left edge of a selected row (2 px at scale): call with the row's item rect after its Selectable
void selectionBar(const ImVec2& min, const ImVec2& max);

// A dock panel's window title: the translated text with a fixed id after "###" so the saved layout survives a language change.
// Text only: a glyph on every tab made the strip busy (glyph stays in the signature so callers and the strings check keep working)
std::string panelTitle(const char* glyph, const char* text, const char* id);

// Keys a widget or dialog reads itself; an app's shortcuts are commands (Commands.h), never ImGui::IsKeyPressed
bool confirmPressed(); // Enter, also the keypad's
bool cancelPressed();  // Esc
int digitPressed();    // 1..9 pressed this frame, else 0 (camera bookmarks and the like)

struct SearchOptions {
    int shown = -1, total = -1; // matches of all, shown as "shown / total" while filtering
    bool focus = false;         // take the keyboard this frame (the app's "Search" command, Ctrl+F)
    float width = 0.0f;         // of the field and its count; 0: the rest of the row
};
// The search field of a list: Esc clears it. True when the text changed
bool searchField(const char* id, const char* hint, char* buffer, std::size_t size, const SearchOptions& options = {});
void noMatches(); // the line a filtered list shows when nothing is left

struct ActionButton {
    bool primary = false;          // the accent fill: the screen's one main action
    bool iconFont = true;          // false: the label alone
    const char* tooltip = nullptr; // the shortcut or what it keeps
};
// An icon + label pill of an occasional screen or an empty state, in Body Strong (glyph may be nullptr)
bool actionButton(const char* glyph, const char* label, const ActionButton& options = {});
// The width actionButton draws with (text in Body Strong plus both paddings): use it to right-align or size a row, never FramePadding by hand
float actionButtonWidth(const char* glyph, const char* label, const ActionButton& options = {});
// One sentence saying what is missing, and the buttons that fix it, in the middle of the space that is left
void emptyState(const char* sentence, const std::function<void()>& buttons = {});

enum class LanguagePick { None, Saved, NotSaved };

// The language icon at the right end of the current row, listing the languages by their own names; picking one sets it and
// writes the suite setting (NotSaved: set for this run, the user folder can't be written). translatedName: tr("Language")
LanguagePick languageButton(bool iconFont, const char* translatedName);

} // namespace mkkit
