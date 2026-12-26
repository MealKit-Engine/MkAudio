#pragma once

// Tables of text (CSV), as spreadsheets read and write them. The tool's dialogue tables use it
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

// Reads UTF-8 with or without a BOM. The separator is the one the first line has most of: comma, semicolon or tab. Cells in quotes may hold it, line
// breaks and doubled quotes. Empty lines are left out, and rows may differ in length. A cell csvText guarded comes back as it was.
// false: error says what is wrong and in which line, and rows is empty
bool parseCsv(std::string_view text, std::vector<std::vector<std::string>>& rows, std::string& error);

// Writes commas and a BOM (Excel takes the text for another encoding without one). A cell that starts with = + - @ ' or a tab or line break gets a '
// in front, or a spreadsheet would run a line of dialogue as a formula
std::string csvText(const std::vector<std::vector<std::string>>& rows);

} // namespace mkaudio
