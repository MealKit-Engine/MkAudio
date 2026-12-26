#pragma once

// Dialogs every document app asks the same way (engine docs/TOOL_DESIGN.md section 4 "Unsaved work").
#include "Recovery.h"

#include <string>
#include <vector>

namespace mkkit {

enum class UnsavedAnswer { None, Save, Discard, Cancel };

// "Save the changes?" with the changed files, before a quit or another project: call every frame while the question is open. The
// answer closes it; when saving fails, keep asking (the notice says why). Never save or drop work without this question
UnsavedAnswer unsavedDialog(const std::vector<std::string>& files, bool iconFont);

enum class RecoveryAnswer { None, Recover, Delete };

// "Recover the unsaved work?" with what a session that ended without asking left (Recovery.h): call every frame, it shows only while
// recovery.found() has files. Recover: put recovery.take() into the documents as unsaved edits, one undo step. Delete and Esc (ask
// again at the next start) are done here
RecoveryAnswer recoveryDialog(Recovery& recovery, bool iconFont);

// The warning when Recovery::update returns false
const char* recoveryWriteProblem();

} // namespace mkkit
