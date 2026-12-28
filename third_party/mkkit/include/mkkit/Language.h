#pragma once

// The suite language (engine docs/TOOL_DESIGN.md section 4 "Language"): the "language" line of editor_settings.txt in the
// MealKit user folder (MealKit-Contract "User folder"), which MkManager and every Mk tool read and write, so changing
// it anywhere changes it everywhere, also in tools that are open (followLanguage).
#include "Strings.h"

#include <string>
#include <vector>

namespace mkkit {

// From editor_settings.txt; without the line (the first start) the system's language, English when there is no file for it.
// The line is written only when someone picks a language
void loadLanguage();
bool saveLanguage(const std::string& code); // to editor_settings.txt, other settings kept; false when the folder can't be written
// Call once a frame: re-reads the file once a second when it changed; true when the language changed. Before loadLanguage or
// saveLanguage, the first call only notes the file, so a language set in code stays until the file changes
bool followLanguage();

// What the user reads according to the system, most wanted first: "ko-KR", "en-US". Empty when it doesn't say
std::vector<std::string> systemLanguages();

} // namespace mkkit
