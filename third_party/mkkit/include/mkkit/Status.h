#pragma once

// Feedback of the suite (engine docs/TOOL_DESIGN.md section 4 "Status" and "Long jobs"): the turning arc of a running job,
// and notices - a success goes after a few seconds, a failure or a warning stays until closed, with its text to copy.
#include "Jobs.h"

#include <imgui.h>

#include <functional>
#include <string>
#include <vector>

namespace mkkit {

// A turning arc the size of a text line, at the cursor
void spinner();
// "arc  name  12 s": a job that is running
void jobLine(const char* name, double seconds);

// The same with what is known about it: "arc  name  210 MB / 500 MB  42%  ====----  12 s  [Stop]  2 waiting"
struct JobLine {
    const char* name = "";
    double seconds = 0.0;
    JobProgress progress;     // what is not drawn: put it into the name, translated
    int waiting = 0;          // jobs in the queue behind it
    bool canStop = false, stopping = false;
    bool iconFont = false;
};
bool jobLine(const JobLine& line); // true: [Stop] was pressed

class Notices {
public:
    // open: what clicking the notice does (show the log, the output); empty: nothing
    void add(std::string text, bool failed = false, std::function<void()> open = {});
    // Something to look at that isn't a failure (a file changed under unsaved edits): the warning color, stays until closed
    void warn(std::string text, std::function<void()> open = {});
    void clear() { m_notices.clear(); }
    // Drops the successes: for an app whose newest line replaces the one before
    void clearSucceeded() { std::erase_if(m_notices, [](const Notice& n) { return !n.failed && !n.warning; }); }
    bool empty(); // after dropping the ones whose time is over

    // Work screens: a toast whose bottom right corner is at `corner`. progress draws job lines under the notices; the
    // toast shows while there is a notice or a progress
    void drawToast(ImVec2 corner, bool iconFont, const std::function<void()>& progress = {});
    // Occasional screens: the strip's lines at the cursor, the newest last
    void drawStrip(bool iconFont);

private:
    struct Notice {
        std::string text;
        double time = 0.0;
        bool failed = false, warning = false, closed = false;
        std::function<void()> open;
    };
    void expire();
    void drawLine(Notice& notice, bool iconFont);
    std::vector<Notice> m_notices;
};

} // namespace mkkit
