#pragma once

// Tables and trees for long lists (engine docs/TOOL_DESIGN.md section 3.2): only the rows in sight are drawn, so 100,000 rows cost as much
// as 40. The host keeps its data; the table asks for the cells it shows by row number.
#include <imgui.h>

#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

namespace mkkit {

struct TableColumn {
    const char* name = "";    // already translated
    float width = 0.0f;       // at 100%; 0: shares what is left
    bool number = false;      // right-aligned (cellText)
    std::function<bool(int a, int b)> less; // sorts by this column when its header is clicked; empty: it can't
    bool hidden = false;      // until the user turns it on in the header's menu
};

class BigTable {
public:
    bool multiSelect = false; // Ctrl and Shift click, Ctrl+A
    std::function<void(int row)> menu;  // items of a row's context menu
    std::function<void(int row)> dragged; // inside BeginDragDropSource of a row: the host sets its payload

    struct Result {
        int clicked = -1, opened = -1; // rows; opened: double click or Enter
        bool selection = false;        // the selection changed
    };
    // cell draws one cell (cellText, or its own widgets). size as ImGui::BeginTable's outer size
    Result draw(const char* id, const std::vector<TableColumn>& columns, int rows, const std::function<void(int row, int column)>& cell, ImVec2 size = {});

    void changed() { m_dirty = true; } // values changed: sorts again. A changed number of rows is seen without it
    const std::set<int>& selected() const { return m_selected; }
    void select(int row, bool show = false); // only this row; -1: none. show: scrolled into sight
    const std::vector<int>& order() const { return m_order; } // rows as they stand on screen
    int drawn() const { return m_drawn; } // rows the last draw asked for (tests)

private:
    void sort(const std::vector<TableColumn>& columns, int rows);
    std::vector<int> m_order;
    std::set<int> m_selected;
    int m_anchor = -1, m_column = -1, m_show = -1, m_drawn = 0;
    bool m_descending = false, m_dirty = true;
};
// The text of a cell, right-aligned for numbers, cut with "..." and whole in a tooltip
void cellText(const std::string& text, bool number = false, bool dim = false);

struct TreeRow {
    std::string key;  // the same thing has the same key after a change (a path): what is open is kept by it
    std::string name;
    int depth = 0;    // rows are in depth-first order; a row's children follow it, one deeper
    std::string count; // dim, on the right
};

class BigTree {
public:
    std::function<void(int row)> after; // right after a row's item: drop target, context menu
    struct Result {
        int clicked = -1, opened = -1;
    };
    Result draw(const char* id, const std::vector<TreeRow>& rows, ImVec2 size = {});
    void changed() { m_dirty = true; }  // after any change of rows
    void open(const std::string& key, bool on = true);
    bool isOpen(const std::string& key) const { return m_open.count(key) > 0; }
    std::string selected; // key
    const std::vector<int>& visible() const { return m_visible; }
    int drawn() const { return m_drawn; }

private:
    std::unordered_set<std::string> m_open;
    std::vector<int> m_visible;
    std::size_t m_rows = 0;
    int m_drawn = 0;
    bool m_dirty = true;
};

} // namespace mkkit
