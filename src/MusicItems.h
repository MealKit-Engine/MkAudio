#pragma once

// The lines of format 3 in a "music" block: markers, tempos, sections, jumps, transitions, stems with settings, playlists. Events.cpp has the plain keys
#include "EventItems.h"

namespace mkaudio {

bool isMusicItem(std::string_view key); // a line of these: a header, or "<id>.<key>"
void readMusicItems(MusicDef& music, const std::vector<EventLine>& lines, const EventNote& note);
void writeMusicItems(std::string& out, const MusicDef& music);
bool hasMusicItems(const MusicDef& music); // beside markers

const char* compareName(Compare op); // "<="

} // namespace mkaudio
