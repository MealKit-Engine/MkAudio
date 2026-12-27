#pragma once

// The "History" panel: every undo step by name, where the document is now, and a click to go there (UndoStack.h).
//   const auto names = [&] { return m_history.names(now, [](const T& before, const T& after) { return describeTextChange(before, after); }); };
//   for (int n = historyPanel(m_shell.dock, "Files", m_history.steps(true), names); n != 0; n += n < 0 ? 1 : -1) undo(n > 0);
#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace mkkit {

class DockArea;

// The dock panel "History" (its command is dock.show("History")). The first time, also in a layout saved before the app had it, it is a
// tab behind the panel `beside`, which the app draws before it. names is asked only while the panel is seen. Returns the steps to take
int historyPanel(DockArea& dock, const char* beside, std::size_t done, const std::function<std::vector<std::string>()>& names);

// Its content. names: the oldest first, `done` of them are applied, the rest were undone. Draws into the current window. Returns the steps to take:
// below 0 that many times undo, above 0 redo, 0 nothing
int historyList(const std::vector<std::string>& names, std::size_t done);

} // namespace mkkit
