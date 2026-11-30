#pragma once

// The suite language (engine docs/TOOL_DESIGN.md section 4 "Language"): the "language" line of editor_settings.txt in the
// MealKit user folder (MealKit-Contract "User folder"), which MealKit Manager and every Mk tool read and write, so changing
// it anywhere changes it everywhere, also in tools that are open (followLanguage).
#include "Strings.h"

#include <string>

namespace mkkit {

void loadLanguage();                        // from editor_settings.txt; Korean when the line is missing (the Manager's default)
bool saveLanguage(const std::string& code); // to editor_settings.txt, other settings kept; false when the folder can't be written
// Call once a frame: re-reads the file once a second when it changed; true when the language changed. Before loadLanguage or
// saveLanguage, the first call only notes the file, so a language set in code stays until the file changes
bool followLanguage();

} // namespace mkkit
