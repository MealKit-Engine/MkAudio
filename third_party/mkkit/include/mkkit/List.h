#pragma once

// The list row of the suite (engine docs/TOOL_DESIGN.md section 3.2): a picture, the name, a second line that says what the
// thing is, a state on the right only when it needs a look, and the accent bar on the selected one.
#include <imgui.h>

#include <functional>
#include <string>

namespace mkkit {

// Draws the row's picture in the square of `size` at `min` (a project icon, a color ramp, a waveform)
using Picture = std::function<void(ImDrawList& draw, ImVec2 min, float size)>;

struct ListRow {
    const char* id = "";
    std::string name;
    std::string detail;             // the second line; empty: the name is centered
    std::string state;              // on the right: only what needs a look ("2 ignored lines")
    ImVec4 stateColor{0, 0, 0, 0};  // warning(), danger(); clear: the secondary text color
    Picture picture;
    bool selected = false;
    bool unsaved = false;           // a dot after the name
    bool large = false;             // the 60 px rows of occasional screens; false: the 44 px rows of docked lists
    float width = 0.0f;             // 0: the rest of the row
    const char* tooltip = nullptr;
};
struct ListRowResult {
    bool clicked = false, opened = false; // opened: double-clicked
    explicit operator bool() const { return clicked; }
};
// One selectable row. It stays the last item, so a context menu or a tooltip can follow it
ListRowResult listRow(const ListRow& row);

// The two text lines of a row between x `left` and `right`, cut with an ellipsis. For a row that draws itself (MealKit Manager's
// project rows with their buttons)
struct RowText {
    std::string name, detail;
    bool large = false, unsaved = false, dim = false; // dim: the thing is missing
};
void rowText(ImDrawList& draw, ImVec2 min, ImVec2 max, const RowText& text);

} // namespace mkkit
