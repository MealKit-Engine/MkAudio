#pragma once

// Tells the user at the start that the program crashed the last time (Crash.h): a notice that opens the report in MkQA, or its folder
// where MkQA isn't installed.
#include <string>

namespace mkkit {

class Notices;

// report: SdlAppHost::crashReport or what installCrashReports returned; empty: nothing
void crashNotice(Notices& notices, const std::string& app, const std::string& report);

} // namespace mkkit
