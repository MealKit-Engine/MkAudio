#pragma once

// The curve editor: a graph of a value over a share 0..1 with points to drag. One line, or two with the area between them ("a random
// value between these"). It draws and reports; the app changes its own keys (KeyPoints.h):
//   if (const mkkit::PointEdit e = mkkit::curveEditor("##speed", lines, picked)) ...
#include "KeyPoints.h"

#include <functional>
#include <span>
#include <string>

namespace mkkit {

struct CurvePoint {
    float at = 0.0f, value = 0.0f;
};
struct CurveLine {
    std::span<const CurvePoint> points;   // in order
    std::function<float(float)> sample;   // the value there, by the app's own easing
};
struct CurveOptions {
    float height = 96.0f;                 // at 100% scale; as wide as the panel
    bool positive = false;                // no value below 0
    std::function<std::string(const CurvePoint&)> text = {}; // the tooltip of a point; none: "50%: 1.25"
};

// The values the graph shows for these points: from 0 (or the lowest) to the highest, with room above to drag to
struct CurveRange {
    float lo = 0.0f, hi = 1.0f;
};
CurveRange curveRange(std::span<const CurveLine> lines);

// Double-click adds a point on the nearer line, a drag moves one, a right click removes one. The range holds still during a drag
PointEdit curveEditor(const char* id, std::span<const CurveLine> lines, PointPick& picked, const CurveOptions& options = {});

} // namespace mkkit
