#pragma once

// Markers of events and music (MarkerDef) without any drawing: where one lies on a clip's file, beats to snap to, names, and the file of the header
// of names (mkaudio/Names.h), which App and `MkAudio --header` write the same way.
#include "mkaudio/Events.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace mkaudio::tool {

// Where a clip lies in its event. A marker counts seconds of the timeline; without one, seconds of what plays of the clip, whatever its pitch
struct ClipSpan {
    double start = 0.0; // in the event
    double from = 0.0, to = 0.0, pitch = 1.0; // of the file; to 0: its end
    double inFile(double at) const { return from + (at - start) * pitch; }
    double inEvent(double seconds) const { return std::max(start + (seconds - from) / pitch, 0.0); }
};
// None for a clip of the start or end part: those play beside the time markers are on
inline std::optional<ClipSpan> spanOf(const EventDef& e, const NodeDef& clip) {
    ClipSpan s;
    s.from = static_cast<double>(clip.from), s.to = static_cast<double>(clip.to);
    const bool timeline = hasTimeline(e);
    if (timeline) s.start = startOf(e, clip);
    const NodeDef* n = &clip;
    for (uint32_t depth = 0; n && depth <= 9; ++depth) { // kMaxNesting (mkaudio/Check.h) and the clip
        if (n->in.empty() && n->part != Part::Body) return std::nullopt;
        if (timeline) s.pitch *= static_cast<double>(n->pitch);
        const auto in = std::find_if(e.nodes.begin(), e.nodes.end(), [&](const NodeDef& o) { return !n->in.empty() && o.id == n->in; });
        n = in == e.nodes.end() ? nullptr : &*in;
    }
    s.pitch = std::max(s.pitch, 0.01);
    return s;
}

// Their places in the list, the earliest first
inline std::vector<int> byTime(const std::vector<MarkerDef>& markers) {
    std::vector<int> order(markers.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return markers[static_cast<size_t>(a)].at < markers[static_cast<size_t>(b)].at; });
    return order;
}

// The name, or one like it that no marker of the track has yet
inline std::string freeMarker(const MusicDef& music, std::string_view wish) {
    EventDef e;
    e.markers = music.markers;
    return freeId(e, wish);
}

// The beat next to a time of the track. Before the first beat (a pickup) that one, or the start of the file
inline double nearestBeat(const MusicDef& music, double seconds) {
    if (music.bpm <= 0.0f) return seconds;
    const double beat = 60.0 / static_cast<double>(music.bpm), first = std::max(static_cast<double>(music.offset), 0.0);
    const double n = std::round((seconds - first) / beat);
    if (n > 0.0) return first + n * beat;
    return seconds < first * 0.5 ? 0.0 : first;
}

// The marker a problem is about: its text starts with the name
inline std::string markerIn(std::string_view detail) {
    size_t length = 0;
    while (length < detail.size() && validId(detail.substr(length, 1))) ++length;
    return std::string(detail.substr(0, length));
}

// ---------------------------------------------------------------- The header of names

enum class HeaderState : uint8_t { Same, Missing, Differs };
// Line ends don't count: a checkout may have changed them
inline HeaderState headerState(const std::filesystem::path& file, std::string text) {
    std::error_code ec;
    std::ifstream in(file, std::ios::binary);
    if (!std::filesystem::is_regular_file(file, ec) || !in) return HeaderState::Missing;
    std::string there((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::erase(there, '\r');
    std::erase(text, '\r');
    return there == text ? HeaderState::Same : HeaderState::Differs;
}
// One that is the same already isn't written, so nothing that includes it is built again
inline bool writeHeader(const std::filesystem::path& file, const std::string& text) {
    if (headerState(file, text) == HeaderState::Same) return true;
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    return static_cast<bool>(out);
}

} // namespace mkaudio::tool
