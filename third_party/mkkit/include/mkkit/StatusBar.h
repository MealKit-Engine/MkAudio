#pragma once

// The line at the bottom of a work screen (engine docs/TOOL_DESIGN.md section 4 "Status bar"): only what changes and needs a
// look. Unsaved work and problems on the left with the text of what is selected, a connection on the right. Occasional screens
// (MealKit Manager) have none.
#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace mkkit {

struct StatusItem {
    std::string text;
    ImVec4 color{0, 0, 0, 0};    // clear: the secondary text color
    std::string tooltip{};
    std::function<void()> click{}; // empty: only text
};
// Draws the bar at the bottom of the main viewport and takes its height off the work area: call before the dock space. Items with
// an empty text are left out
void statusBar(const std::vector<StatusItem>& left, const std::vector<StatusItem>& right = {});

// The two every document app shows; empty while the count is 0
StatusItem unsavedStatus(int count, std::function<void()> click);  // "2 unsaved"
StatusItem problemsStatus(int count, std::function<void()> click); // "3 problems", in the warning color

} // namespace mkkit
