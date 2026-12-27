#pragma once

// The gradient editor: a bar with the colors as they run (a checkerboard behind them shows the alpha) and a handle per color stop below it.
// It draws and reports; the app changes its own stops (KeyPoints.h)
#include "KeyPoints.h"

#include <imgui.h>

#include <functional>
#include <span>
#include <string>

namespace mkkit {

struct GradientStop {
    float at = 0.0f;
    ImU32 color = 0; // the handle's, without its alpha
};
struct GradientOptions {
    int line = 0;                                  // PointEdit::line and PointPick::line of this bar, where a value has two
    int least = 1;                                 // stops that stay: a right click doesn't remove one of these last
    std::function<std::string(float)> text = {};        // the tooltip of a stop; none: "50%"
};

// sample: the color there, by the app's own easing. Double-click adds a stop, a drag moves one, a right click removes one
PointEdit gradientBar(const char* id, std::span<const GradientStop> stops, const std::function<ImU32(float)>& sample, PointPick& picked, const GradientOptions& options = {});

} // namespace mkkit
