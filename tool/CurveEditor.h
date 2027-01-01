#pragma once

// The curve of a parameter or modulator (mkaudio::CurvePoint): a graph to edit with the mouse, with its scales, the value at the preview's
// position and a button that makes it large.
//   double-click   adds a point           drag   moves one
//   right-click    on a point: its values, the shape of the line after it, remove. Elsewhere: the point before it
#include "mkaudio/EventParts.h"

#include <cmath>
#include <string>
#include <vector>

namespace mkaudio::tool {

struct CurveView {
    float xMin = 0.0f, xMax = 1.0f; // of the parameter. Points outside are shown too
    float yMin = 0.0f, yMax = 1.0f;
    float logFrom = 0.0f; // over 0: y on a logarithmic scale from here, and the bottom is yMin
    float yLeast = 0.0f;  // the lowest value that can be typed
    bool offAtZero = false;
    const char* yFormat = "%.2f";
    float at = NAN; // the preview's value, a vertical line
    bool endsOnly = false; // the first and last point stay at their x (the short form of an event)
    std::string xName = {}, yName = {}; // what the axes are, shown beside the numbers
};
// True when the points changed. They stay in rising order of x
bool curveEditor(const char* id, std::vector<CurvePoint>& points, const CurveView& view);

float rounded(float v, float range);        // to a 1000th or so of the range, so what the mouse sets is a short number in the file
const char* shapeText(CurveShape shape); // in the user's language

} // namespace mkaudio::tool
