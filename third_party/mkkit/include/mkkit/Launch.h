#pragma once

// Starting another program from a tool (the "Open in" of Projects.h). In mkkit: needs SDL3.
#include <string>
#include <vector>

namespace mkkit {

// Starts a program that keeps running after this one. False with the reason in error
bool launch(const std::vector<std::string>& args, std::string& error);

} // namespace mkkit
