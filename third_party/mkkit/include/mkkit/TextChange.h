#pragma once

// What an edit did, in a few words, from the text before and after it: the names of the steps in the history panel (HistoryPanel.h).
// For the suite's line formats ("key value" lines, blocks by indentation or under a heading line). Words of the file, so nothing to
// translate. No Dear ImGui.
#include <initializer_list>
#include <string>
#include <string_view>

namespace mkkit {

//   "panel: radius 16 → 20"   one value     "panel: + shadow 0 12 40"   a new line     "- frame dim  (6 lines)"   a block that went
// headings: first words of the lines that name a block in a format without indentation ("event", "emitter"). "" when both are the same
std::string describeTextChange(std::string_view before, std::string_view after, std::initializer_list<const char*> headings = {});

// A text of at most `most` bytes, cut between characters with "..." at the end
std::string shortText(std::string_view text, std::size_t most);

} // namespace mkkit
