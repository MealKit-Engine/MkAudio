#pragma once

// The command palette (Ctrl+P, engine docs/TOOL_DESIGN.md section 4 "Commands"): finds the app's commands and whatever
// else it lists (files, objects, rows) by name, in Korean or English, with gaps and Korean initial consonants
// (FuzzyMatch.h). With nothing typed the recently run ones come first.
#include "Commands.h"

#include <functional>
#include <string>
#include <vector>

namespace mkkit {

class Palette {
public:
    // label, hint (its kind, or a shortcut), what picking it does, fuzzyScore (below 0: not listed)
    using Add = std::function<void(std::string label, std::string hint, std::function<void()> run, int score)>;
    // Called each frame the palette is open, inside its window (ImGui::IsWindowAppearing tells the first frame)
    using Source = std::function<void(const char* query, const Add& add)>;

    void open(const std::string& query = {});
    bool isOpen() const { return m_open || m_showing; }
    // Once a frame; draws the popup while open. hint: the empty field's text, translated (nullptr: the kit's)
    void draw(Commands& commands, const char* hint = nullptr, const Source& source = {});

    std::vector<std::string>& recent() { return m_recent; } // labels, most recent first
    std::function<void()> onRecent;                          // the list changed: save it

private:
    bool m_open = false, m_showing = false;
    char m_search[128] = {};
    int m_cursor = 0;
    std::string m_initial;
    std::vector<std::string> m_recent;
};

} // namespace mkkit
