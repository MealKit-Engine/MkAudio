#pragma once

// Points along a share 0..1 (of a life, of a gradient, of a segment): what the curve and gradient editors (Curve.h, Gradient.h) report,
// and the edits themselves on the app's own list. The editors hold no data: the app's keys keep their type, their easing, their file format.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace mkkit {

struct PointEdit {
    enum class Action {
        None,
        Add,    // a new point at `at` (a curve's: with `value`), on this line
        Move,   // the point goes there; every frame of the drag
        Remove, // never the last one of a line
    };
    Action action = Action::None;
    int line = 0, point = -1; // Move, Remove: which one
    float at = 0.0f, value = 0.0f;
    explicit operator bool() const { return action != Action::None; }
};

// The point in hand, kept by the app. The editors change it with a click; after an Add the app sets it to what insertPoint gave
struct PointPick {
    int line = 0, point = -1; // -1: none
    bool operator==(const PointPick&) const = default;
};

inline constexpr float kPointGap = 0.01f; // least distance between two points

inline float roundedPoint(float v) { return std::round(v * 1000.0f) / 1000.0f; } // short numbers in the file

// For lists of anything with a float `at`, in order. The new point's index, or -1 when there is no room between its neighbors
template <class Key>
int insertPoint(std::vector<Key>& keys, Key key) {
    key.at = roundedPoint(key.at);
    std::size_t i = 0;
    while (i < keys.size() && keys[i].at < key.at) ++i;
    if ((i && key.at - keys[i - 1].at < kPointGap) || (i < keys.size() && keys[i].at - key.at < kPointGap)) return -1;
    keys.insert(keys.begin() + static_cast<std::ptrdiff_t>(i), std::move(key));
    return static_cast<int>(i);
}

// As near to `at` as its neighbors let it, so the order stays
template <class Key>
void movePoint(std::vector<Key>& keys, int point, float at) {
    const std::size_t i = static_cast<std::size_t>(point);
    const float lo = i ? keys[i - 1].at + kPointGap : 0.0f, hi = i + 1 < keys.size() ? keys[i + 1].at - kPointGap : 1.0f;
    if (lo <= hi) keys[i].at = std::clamp(roundedPoint(at), lo, hi);
}

} // namespace mkkit
