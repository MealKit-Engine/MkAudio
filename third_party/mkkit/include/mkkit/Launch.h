#pragma once

// Starting another program from a tool (the "Open in" of Projects.h, a use in AssetRename.h). In mkkit: needs SDL3.
#include <string>
#include <vector>

namespace mkkit {

// Starts a program that keeps running after this one. False with the reason in error
bool launch(const std::vector<std::string>& args, std::string& error);

// Opens a project's file (as mkcontract names it: "assets/ui/hud.ui") in the installed tool that opens its kind, else with the system's program
bool openFile(const std::string& project, const std::string& file, std::string& error);

} // namespace mkkit
