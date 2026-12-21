#pragma once

// Dialogs every document app asks the same way (engine docs/TOOL_DESIGN.md section 4 "Unsaved work").
#include <string>
#include <vector>

namespace mkkit {

enum class UnsavedAnswer { None, Save, Discard, Cancel };

// "Save the changes?" with the changed files, before a quit or another project: call every frame while the question is open. The
// answer closes it; when saving fails, keep asking (the notice says why). Never save or drop work without this question
UnsavedAnswer unsavedDialog(const std::vector<std::string>& files, bool iconFont);

} // namespace mkkit
