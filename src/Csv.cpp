#include "mkaudio/Csv.h"

#include <cstdint>
#include <utility>

namespace mkaudio {
namespace {

constexpr std::string_view kBom = "\xEF\xBB\xBF";

// What a spreadsheet takes for a formula, or cuts off before it looks for one
bool guarded(char c) { return c == '=' || c == '+' || c == '-' || c == '@' || c == '\'' || c == '\t' || c == '\r' || c == '\n'; }

bool validUtf8(std::string_view s) {
    for (size_t i = 0; i < s.size();) {
        const uint8_t c = static_cast<uint8_t>(s[i]);
        const size_t more = c < 0x80 ? 0u : (c >= 0xC2 && c <= 0xDF) ? 1u : (c & 0xF0) == 0xE0 ? 2u : (c >= 0xF0 && c <= 0xF4) ? 3u : 4u;
        if (more == 4 || more >= s.size() - i) return false;
        for (size_t k = 1; k <= more; ++k)
            if ((static_cast<uint8_t>(s[i + k]) & 0xC0) != 0x80) return false;
        if (more >= 2) { // too long, half of a surrogate pair, or past the last character
            const uint8_t second = static_cast<uint8_t>(s[i + 1]);
            if ((c == 0xE0 && second < 0xA0) || (c == 0xED && second > 0x9F) || (c == 0xF0 && second < 0x90) || (c == 0xF4 && second > 0x8F)) return false;
        }
        i += more + 1;
    }
    return true;
}

char separatorOf(std::string_view text) {
    size_t commas = 0, semicolons = 0, tabs = 0;
    bool quoted = false;
    for (const char c : text) {
        if (c == '"') quoted = !quoted;
        if (quoted) continue;
        if (c == '\n' || c == '\r') {
            if (commas + semicolons + tabs > 0) break;
            continue; // empty, or one column
        }
        commas += c == ',';
        semicolons += c == ';';
        tabs += c == '\t';
    }
    if (semicolons > commas && semicolons >= tabs) return ';';
    return tabs > commas ? '\t' : ',';
}

} // namespace

bool parseCsv(std::string_view text, std::vector<std::vector<std::string>>& rows, std::string& error) {
    rows.clear();
    error.clear();
    if (text.starts_with(kBom)) text.remove_prefix(kBom.size());
    if (!validUtf8(text) || text.find('\0') != std::string_view::npos) {
        error = "the table isn't UTF-8, save it as \"CSV UTF-8\"";
        return false;
    }
    const char separator = separatorOf(text);
    std::vector<std::string> row;
    std::string cell;
    bool any = false; // the row has something: a separator, a quote or a letter
    const auto endCell = [&] {
        if (cell.size() > 1 && cell[0] == '\'' && guarded(cell[1])) cell.erase(0, 1);
        row.push_back(std::exchange(cell, {}));
    };
    const auto endRow = [&] {
        if (std::exchange(any, false)) {
            endCell();
            rows.push_back(std::exchange(row, {}));
        }
    };
    size_t line = 1;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '"' && cell.empty()) {
            const size_t from = line;
            any = true;
            bool closed = false;
            for (++i; i < text.size(); ++i) {
                if (text[i] == '"') {
                    if (i + 1 < text.size() && text[i + 1] == '"') {
                        ++i;
                    } else {
                        closed = true;
                        break;
                    }
                }
                if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n') continue; // a line break is one character
                line += text[i] == '\n';
                cell += text[i];
            }
            if (!closed) {
                rows.clear();
                error = "line " + std::to_string(from) + ": a quote isn't closed";
                return false;
            }
        } else if (c == separator) {
            any = true;
            endCell();
        } else if (c == '\n' || c == '\r') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            ++line;
            endRow();
        } else {
            any = true;
            cell += c;
        }
    }
    endRow();
    return true;
}

std::string csvText(const std::vector<std::vector<std::string>>& rows) {
    std::string out(kBom);
    for (const std::vector<std::string>& row : rows) {
        for (size_t i = 0; i < row.size(); ++i) {
            const std::string& cell = row[i];
            if (i) out += ',';
            const bool guard = !cell.empty() && guarded(cell[0]);
            // Also the other separators, so that the first line shows which one it is, and spaces some programs cut off
            const bool quote = cell.find_first_of(",;\t\r\n\"") != std::string::npos || (row.size() == 1 && cell.empty()) ||
                               (!cell.empty() && (cell.front() == ' ' || cell.back() == ' '));
            if (quote) out += '"';
            if (guard) out += '\'';
            for (const char c : cell) {
                if (c == '"') out += '"';
                out += c;
            }
            if (quote) out += '"';
        }
        out += "\r\n";
    }
    return out;
}

} // namespace mkaudio
