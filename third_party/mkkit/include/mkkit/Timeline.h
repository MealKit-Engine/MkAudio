#pragma once

// The parts of a timeline panel: a stretch of seconds on screen, its ruler, the things that are dragged along it and the line of the moment
// that is shown. Tracks and what is on them are the app's.
//   mkkit::TimeArea area(left, width, seconds);
//   if (area.ruler("##ruler", y, height, bottom, tooltip)) look(area.mouseTime());
//   if (area.grip("##end", area.xOf(end) - 4, area.xOf(end) + 4, top, low).dragging) end = area.mouseTime();
#include <imgui.h>

namespace mkkit {

// Seconds between two marks of a ruler: a round number that keeps them at least `least` pixels apart
float timeStep(float seconds, float width, float least);

class TimeArea {
public:
    TimeArea(float left, float width, float seconds) : m_left(left), m_width(width), m_seconds(seconds > 0.0f ? seconds : 1.0f) {}

    float left() const { return m_left; }
    float right() const { return m_left + m_width; }
    float seconds() const { return m_seconds; }
    float xOf(float time) const { return m_left + time / m_seconds * m_width; }
    float timeAt(float x) const { return (x - m_left) / m_width * m_seconds; }
    float mouseTime() const;                  // under the mouse, not before 0
    float mouseTime(float snap) const;        // on a multiple of snap seconds, free with Ctrl

    // The ruler with its marks; gridTo: the marks go on as lines down to there (0: they don't). True while the mouse holds it: look at mouseTime()
    bool ruler(const char* id, float y, float height, float gridTo = 0.0f, const char* tooltip = nullptr) const;

    // Something to take hold of from x0 to x1, over what was drawn before it
    struct Grip {
        bool taken = false;    // the mouse went down on it this frame
        bool dragging = false; // it is held and has moved
        bool hovered = false;
    };
    Grip grip(const char* id, float x0, float x1, float top, float bottom, const char* tooltip = nullptr, ImGuiMouseCursor cursor = ImGuiMouseCursor_ResizeEW) const;

    void playhead(float time, float top, float bottom, ImU32 color) const; // at the right edge when it is past the end

private:
    float m_left, m_width, m_seconds;
};

// A key: a diamond. ring: the picked or hovered one
void keyMark(ImDrawList& draw, ImVec2 center, float half, ImU32 fill, ImU32 ring = 0);

} // namespace mkkit
