#include "mkkit/TextChange.h"

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace mkkit {
namespace {

constexpr std::size_t kValue = 28, kLine = 60;

std::vector<std::string_view> linesOf(std::string_view text) {
    std::vector<std::string_view> out;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        out.push_back(line);
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
    }
    return out;
}

std::string_view trimmed(std::string_view s) {
    const std::size_t from = s.find_first_not_of(" \t");
    if (from == std::string_view::npos) return {};
    return s.substr(from, s.find_last_not_of(" \t") - from + 1);
}
std::size_t indent(std::string_view s) { return std::min(s.find_first_not_of(" \t"), s.size()); }
std::string_view firstWord(std::string_view s) { return s.substr(0, s.find(' ')); }

// The name of the block a line is in: "panel" for a line under "frame panel"
std::string blockOf(const std::vector<std::string_view>& lines, std::size_t at, std::initializer_list<const char*> headings) {
    const auto isHeading = [&](std::string_view line) {
        return std::any_of(headings.begin(), headings.end(), [&](const char* h) { return firstWord(line) == h; });
    };
    if (at >= lines.size() || isHeading(trimmed(lines[at]))) return {};
    const std::size_t depth = indent(lines[at]);
    for (std::size_t i = at; i-- > 0;) {
        const std::string_view line = trimmed(lines[i]);
        if (line.empty() || line.front() == '#' || line.front() == '@') continue;
        if (!isHeading(line) && indent(lines[i]) >= depth) continue;
        const std::size_t name = line.find(' ');
        return shortText(name == std::string_view::npos ? line : trimmed(line.substr(name + 1)), kValue);
    }
    return {};
}

} // namespace

std::string shortText(std::string_view text, std::size_t most) {
    if (text.size() <= most) return std::string(text);
    std::size_t end = most > 3 ? most - 3 : 0;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return std::string(text.substr(0, end)) + "...";
}

std::string describeTextChange(std::string_view before, std::string_view after, std::initializer_list<const char*> headings) {
    if (before == after) return {};
    std::vector<std::string_view> a = linesOf(before), b = linesOf(after);
    // Comments and the format line count only when nothing else changed: the first save of a file by hand rewrites them all
    const auto content = [](std::vector<std::string_view> lines) {
        std::erase_if(lines, [](std::string_view line) { return line = trimmed(line), line.empty() || line.front() == '#' || line.front() == '@'; });
        return lines;
    };
    if (std::vector<std::string_view> contentA = content(a), contentB = content(b); contentA != contentB) a = std::move(contentA), b = std::move(contentB);
    std::size_t start = 0, endA = a.size(), endB = b.size();
    while (start < endA && start < endB && a[start] == b[start]) ++start;
    while (endA > start && endB > start && a[endA - 1] == b[endB - 1]) --endA, --endB;
    // What went and what came, without blank lines
    std::vector<std::size_t> gone, came;
    for (std::size_t i = start; i < endA; ++i)
        if (!trimmed(a[i]).empty()) gone.push_back(i);
    for (std::size_t i = start; i < endB; ++i)
        if (!trimmed(b[i]).empty()) came.push_back(i);
    if (gone.empty() && came.empty()) return "...";
    const auto named = [](const std::string& block, const std::string& what) { return block.empty() ? what : block + ": " + what; };
    const auto more = [](std::size_t lines) { return lines > 1 ? "  (" + std::to_string(lines) + " lines)" : std::string(); };
    if (gone.empty()) return named(blockOf(b, came[0], headings), "+ " + shortText(trimmed(b[came[0]]), kLine) + more(came.size()));
    if (came.empty()) return named(blockOf(a, gone[0], headings), "- " + shortText(trimmed(a[gone[0]]), kLine) + more(gone.size()));
    const std::string_view was = trimmed(a[gone[0]]), is = trimmed(b[came[0]]);
    const std::string_view key = firstWord(is);
    std::string what;
    if (firstWord(was) == key && was.size() > key.size() && is.size() > key.size())
        what = std::string(key) + " " + shortText(trimmed(was.substr(key.size())), kValue) + " \xE2\x86\x92 " + shortText(trimmed(is.substr(key.size())), kValue);
    else what = shortText(was, kValue) + " \xE2\x86\x92 " + shortText(is, kValue);
    return named(blockOf(b, came[0], headings), what + more(std::max(gone.size(), came.size())));
}

} // namespace mkkit
