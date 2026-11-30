#pragma once

// Controls every suite app draws the same way (engine docs/TOOL_DESIGN.md sections 1, 3.2 and 4). Form rows and pills are in
// Form.h, the color field in ColorPicker.h.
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
    const char* detail = nullptr;  // a second tooltip line: the shortcut, why it is disabled, what it keeps
    const char* suffix = nullptr;  // text after the glyph (a count)
};

// An icon button, flat like the editor's: clear until hovered. The name is its tooltip (also while disabled) and its ID
bool iconButton(const char* glyph, const char* name, const IconButton& options = {});

// A dock panel's window title: glyph (nullptr without the icon font) + the translated text, with a fixed id after "###" so the
// saved layout survives a language or glyph change
std::string panelTitle(const char* glyph, const char* text, const char* id);

// Keys a widget or dialog reads itself; an app's shortcuts are commands (Commands.h), never ImGui::IsKeyPressed
bool confirmPressed(); // Enter, also the keypad's
bool cancelPressed();  // Esc
int digitPressed();    // 1..9 pressed this frame, else 0 (camera bookmarks and the like)

enum class LanguagePick { None, Saved, NotSaved };

// The language icon at the right end of the current row, listing the languages by their own names; picking one sets it and
// writes the suite setting (NotSaved: set for this run, the user folder can't be written). translatedName: tr("Language")
LanguagePick languageButton(bool iconFont, const char* translatedName);

} // namespace mkkit
