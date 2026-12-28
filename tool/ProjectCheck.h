#pragma once

// The events file of a project checked with everything it is about: clips, voices, texts, scenes and the code that plays it. For --check and --write.
#include "mkaudio/Check.h"
#include "mkaudio/Events.h"

#include <mkcontract/Write.h>

#include <cstdint>
#include <string>
#include <vector>

namespace mkaudio::tool {

// language: which voices; empty: English, else the first
void resolveProjectClips(const std::string& project, const std::string& language, EventFile& file);
// The clips must be resolved. maxClipBytes 0: no limit. code: folders to look in, empty: the project's own
std::vector<Problem> projectProblems(const std::string& project, const EventFile& file, uint64_t maxClipBytes = 0, const std::vector<std::string>& code = {});
// What is wrong with a text of the events file before --write puts it at assets/<name> (mkcontract/Write.h). A line the reader skips is an error
std::vector<mkcontract::Finding> writeFindings(const std::string& project, const std::string& name, const std::string& text);

} // namespace mkaudio::tool
