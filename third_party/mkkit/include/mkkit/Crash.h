#pragma once

// Crash reports of the suite's own programs. When one dies, a small handler leaves a few files in the user's folder; the next start
// packs them into a report in the form of the engine's (engine docs "Crash reports"), so MkQA opens it: MkQA --file <report>.
//   <user folder of the app>/crash/<YYYY-MM-DD_HH-MM[-n]>.zip   info.txt, crash.txt, log.txt, crash.dmp (Windows)
// Nothing leaves the computer. No Dear ImGui. The engine and its editor have a handler of their own: there these calls do nothing.
#include <string>

namespace mkkit {

// Once, at the start. userDir: the app's folder (CommonArgs::userDir); empty: no reports. MEALKIT_CRASH_DIR replaces the crash folder
// (tests, also with --frames). Returns the report of a crash since the last start, "" when there was none
std::string installCrashReports(const std::string& app, const std::string& version, const std::string& userDir);

// A line of info.txt: what is open ("project", its folder). The same key again replaces it, an empty value removes it
void crashInfo(const std::string& key, const std::string& value);

// What the user did and was told last goes along as log.txt (16 KB). Commands and notices are written by the kit
enum class CrashLog { Info, Warning, Error };
void crashLog(const std::string& line, CrashLog level = CrashLog::Info);

} // namespace mkkit
