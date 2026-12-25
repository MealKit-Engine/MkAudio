#pragma once

// The names of sounds in the code of a game, to find those that nobody defined and those that nothing plays. Standard library and the event file only
#include "mkaudio/Events.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

enum class PlayedKind : uint8_t { Event, Music, Stinger, Snapshot };
struct PlayedName {
    std::string name;
    PlayedKind kind = PlayedKind::Event; // by the function it is given to, or the namespace of the constant. Event for any other text
    uint32_t line = 0;   // from 1
    bool prefix = false; // the beginning of names: play("step_" + ground)
    bool call = false;   // it is played there, so it has to exist. false: a word that may be a name, which counts as used
    bool constant = false; // sounds::event::ui_click, whose name is what constantName makes this of. The compiler knows whether it exists
    std::string file;    // for whoever reads files
};

// Reads C++: the texts and constants in it, without comments, #include lines and what can't be a name. A text counts as played where it is the first
// argument of play, play2D, say, say2D, playMusic, playMusicFrom, stinger or setSnapshot. For names that are put together somewhere else a line
// "// sounds: door_open step_*" says what is played. "// sounds: none" behind a call says that it plays something else, an animation for example
std::vector<PlayedName> playedNames(std::string_view source);

struct PlayedCheck {
    std::vector<const PlayedName*> unknown; // played, but nothing of that kind has the name (dialogue counts as an event). Each once, where it comes first
    std::vector<std::string> never;         // events that no name is for, in the order of the file. Not those that the file itself plays
};
PlayedCheck checkPlayed(const EventFile& file, const std::vector<PlayedName>& played);

} // namespace mkaudio
