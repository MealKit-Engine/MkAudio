#pragma once

// A C++ header with a constant for every name in an event file, so that a mistyped name doesn't compile: play(sounds::event::ui_click).
// The names themselves keep working. It includes only the standard library and the event file, so a build tool can write the header without miniaudio:
// Names.cpp needs Events.cpp, EventItems.cpp and EffectDefs.cpp
#include "mkaudio/PlayedNames.h"

#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

// The constant of a name: '-' and '.' become '_', several '_' become one, a digit in front gets a '_' before it, a '_' before a capital in front goes
// away, and words C++ or a system header takes get a '_' behind them
std::string constantName(std::string_view name);

// Names of one kind that make the same constant. The header has none of them: numbering them would change what a constant means when a line moves
struct NameClashInfo {
    std::string space; // "event", "music", "snapshot", "bus", "param", "marker"
    std::string constant;
    std::vector<std::string> names; // sorted
};
std::vector<NameClashInfo> nameClashes(const EventFile& file);

// The text of the header, sorted by name: namespace sounds with event, music, snapshot, bus, param (of events, their parts and the stems of music) and
// marker (of events and music)
std::string namesHeader(const EventFile& file);

} // namespace mkaudio
