#include "mkkit/Table.h"

#include "mkkit/Controls.h"
#include "mkkit/Style.h"

#include <imgui_internal.h> // RenderTextEllipsis

#include <algorithm>
#include <cmath>
#include <numeric>

namespace mkkit {

void cellText(const std::string& text, bool number, bool dim) {
    const float room = ImGui::GetContentRegionAvail().x, width = ImGui::CalcTextSize(text.c_str()).x;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float x = number && width < room ? at.x + room - width : at.x;
    if (dim) ImGui::PushStyleColor(ImGuiCol_Text, gray(11));
    ImGui::RenderTextEllipsis(ImGui::GetWindowDrawList(), ImVec2(x, at.y), ImVec2(at.x + room, at.y + ImGui::GetTextLineHeight()), at.x + room, text.c_str(),
                              text.c_str() + text.size(), nullptr);
    if (dim) ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(std::max(1.0f, room), ImGui::GetTextLineHeight()));
    if (width > room && ImGui::IsMouseHoveringRect(at, ImVec2(at.x + room, at.y + ImGui::GetTextLineHeight())) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ForTooltip))
        ImGui::SetTooltip("%s", text.c_str());
}

void BigTable::select(int row, bool show) {
    m_selected.clear();
    if (row >= 0) m_selected.insert(row);
    m_anchor = row;
    if (show) m_show = row;
}

void BigTable::sort(const std::vector<TableColumn>& columns, int rows) {
    m_order.resize(static_cast<std::size_t>(std::max(rows, 0)));
    std::iota(m_order.begin(), m_order.end(), 0);
    if (m_column >= 0 && m_column < static_cast<int>(columns.size()) && columns[static_cast<std::size_t>(m_column)].less) {
        const auto& less = columns[static_cast<std::size_t>(m_column)].less;
        // Down is not up reversed: rows that are equal keep the host's order both ways
        std::stable_sort(m_order.begin(), m_order.end(), [&](int a, int b) { return m_descending ? less(b, a) : less(a, b); });
    }
    m_dirty = false;
}

BigTable::Result BigTable::draw(const char* id, const std::vector<TableColumn>& columns, int rows, const std::function<void(int row, int column)>& cell, ImVec2 size) {
    Result result;
    m_drawn = 0;
    const bool sorts = std::any_of(columns.begin(), columns.end(), [](const TableColumn& c) { return static_cast<bool>(c.less); });
    ImGuiTableFlags flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_Reorderable | ImGuiTableFlags_Hideable | ImGuiTableFlags_BordersInnerH;
    if (sorts) flags |= ImGuiTableFlags_Sortable | ImGuiTableFlags_SortTristate;
    if (columns.empty() || !ImGui::BeginTable(id, static_cast<int>(columns.size()), flags, size)) return result;
    const float dpi = ImGui::GetStyle().FontScaleDpi * textScale();
    ImGui::TableSetupScrollFreeze(0, 1);
    for (const TableColumn& c : columns)
        ImGui::TableSetupColumn(c.name, (c.width > 0.0f ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch) | (c.less ? 0 : ImGuiTableColumnFlags_NoSort) |
                                            (c.hidden ? ImGuiTableColumnFlags_DefaultHide : 0) | (&c == &columns.front() ? ImGuiTableColumnFlags_NoHide : 0),
                                c.width * dpi);
    ImGui::PushStyleColor(ImGuiCol_Text, gray(11));
    ImGui::TableHeadersRow();
    ImGui::PopStyleColor();
    if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs(); specs && specs->SpecsDirty) {
        m_column = specs->SpecsCount > 0 ? specs->Specs[0].ColumnIndex : -1;
        m_descending = specs->SpecsCount > 0 && specs->Specs[0].SortDirection == ImGuiSortDirection_Descending;
        specs->SpecsDirty = false;
        m_dirty = true;
    }
    if (m_dirty || m_order.size() != static_cast<std::size_t>(std::max(rows, 0))) sort(columns, rows);
    while (!m_selected.empty() && *m_selected.rbegin() >= rows) m_selected.erase(*m_selected.rbegin()), result.selection = true;

    const auto placeOf = [&](int row) { return static_cast<int>(std::find(m_order.begin(), m_order.end(), row) - m_order.begin()); };
    ImGuiListClipper clipper;
    clipper.Begin(rows);
    if (m_show >= 0 && m_show < rows) clipper.IncludeItemByIndex(placeOf(m_show));
    while (clipper.Step())
        for (int place = clipper.DisplayStart; place < clipper.DisplayEnd; ++place) {
            const int row = m_order[static_cast<std::size_t>(place)];
            ++m_drawn;
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::PushID(row);
            const bool picked = m_selected.count(row) > 0;
            const ImVec2 at = ImGui::GetCursorPos();
            const bool pressed = ImGui::Selectable("##row", picked, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap | ImGuiSelectableFlags_AllowDoubleClick,
                                                   ImVec2(0.0f, ImGui::GetTextLineHeight()));
            if (picked) selectionBar(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            if (m_show == row) ImGui::SetScrollHereY(0.5f), m_show = -1;
            if (pressed) {
                const ImGuiIO& io = ImGui::GetIO();
                const std::set<int> before = m_selected;
                if (multiSelect && io.KeyShift && m_anchor >= 0 && m_anchor < rows) {
                    if (!io.KeyCtrl) m_selected.clear();
                    const int from = placeOf(m_anchor);
                    for (int i = std::min(from, place); i <= std::max(from, place); ++i) m_selected.insert(m_order[static_cast<std::size_t>(i)]);
                } else if (multiSelect && io.KeyCtrl) {
                    if (!m_selected.erase(row)) m_selected.insert(row);
                    m_anchor = row;
                } else {
                    select(row);
                }
                result.selection |= before != m_selected;
                result.clicked = row;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Enter, false)) result.opened = row;
            }
            if (dragged && ImGui::BeginDragDropSource()) {
                dragged(row);
                ImGui::EndDragDropSource();
            }
            if (menu && ImGui::BeginPopupContextItem("##menu")) {
                if (ImGui::IsWindowAppearing() && !m_selected.count(row)) select(row), result.selection = true;
                menu(row);
                ImGui::EndPopup();
            }
            ImGui::SetCursorPos(at);
            for (int c = 0; c < static_cast<int>(columns.size()); ++c)
                if (ImGui::TableSetColumnIndex(c)) cell(row, c);
            ImGui::PopID();
        }
    if (multiSelect && rows > 0 && ImGui::IsWindowFocused() && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_A)) {
        for (int i = 0; i < rows; ++i) m_selected.insert(i);
        result.selection = true;
    }
    ImGui::EndTable();
    return result;
}

void BigTree::open(const std::string& key, bool on) {
    if (on ? m_open.insert(key).second : m_open.erase(key) > 0) m_dirty = true;
}

BigTree::Result BigTree::draw(const char* id, const std::vector<TreeRow>& rows, ImVec2 size) {
    Result result;
    m_drawn = 0;
    if (m_dirty || m_rows != rows.size()) {
        m_dirty = false;
        m_rows = rows.size();
        m_visible.clear();
        for (std::size_t i = 0; i < rows.size();) {
            m_visible.push_back(static_cast<int>(i));
            const int depth = rows[i].depth;
            const bool open = m_open.count(rows[i].key) > 0;
            ++i;
            if (!open)
                while (i < rows.size() && rows[i].depth > depth) ++i;
        }
    }
    if (!ImGui::BeginChild(id, size)) {
        ImGui::EndChild();
        return result;
    }
    const ImGuiStyle& style = ImGui::GetStyle();
    const float arrow = ImGui::GetFontSize(), height = ImGui::GetFrameHeight();
    std::string toggled;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 0.0f));
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(m_visible.size()), height);
    while (clipper.Step())
        for (int place = clipper.DisplayStart; place < clipper.DisplayEnd; ++place) {
            const int index = m_visible[static_cast<std::size_t>(place)];
            const TreeRow& row = rows[static_cast<std::size_t>(index)];
            const bool parent = static_cast<std::size_t>(index) + 1 < rows.size() && rows[static_cast<std::size_t>(index) + 1].depth > row.depth;
            ++m_drawn;
            ImGui::PushID(row.key.c_str());
            const bool picked = selected == row.key, open = m_open.count(row.key) > 0;
            const float indent = style.FramePadding.x + static_cast<float>(row.depth) * style.IndentSpacing;
            const bool pressed = ImGui::Selectable("##row", picked, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, height));
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            ImDrawList* draw = ImGui::GetWindowDrawList();
            if (picked) selectionBar(min, max);
            const float y = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f, x = min.x + indent;
            if (parent) ImGui::RenderArrow(draw, ImVec2(x, min.y + (height - arrow) * 0.5f), ImGui::GetColorU32(gray(11)), open ? ImGuiDir_Down : ImGuiDir_Right, 0.8f);
            float right = max.x - style.FramePadding.x;
            if (!row.count.empty()) {
                right -= ImGui::CalcTextSize(row.count.c_str()).x;
                draw->AddText(ImVec2(right, y), ImGui::GetColorU32(gray(11)), row.count.c_str());
                right -= style.ItemSpacing.x;
            }
            const float text = x + arrow + style.ItemInnerSpacing.x;
            if (right > text) ImGui::RenderTextEllipsis(draw, ImVec2(text, y), ImVec2(right, max.y), right, row.name.c_str(), row.name.c_str() + row.name.size(), nullptr);
            if (pressed) {
                const bool onArrow = parent && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::GetIO().MousePos.x < text;
                const bool twice = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                if (parent && (onArrow || twice)) toggled = row.key;
                if (!onArrow) selected = row.key, result.clicked = index;
                if (twice) result.opened = index;
            }
            if (ImGui::IsItemFocused() && parent) {
                if (!open && ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) toggled = row.key;
                if (open && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) toggled = row.key;
            }
            if (after) after(index);
            ImGui::PopID();
        }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    if (!toggled.empty()) this->open(toggled, !isOpen(toggled));
    return result;
}

} // namespace mkkit
