#pragma once

// The part of checkEvents about the music of format 3: sections, jumps, transitions, stems with settings, playlists
#include "mkaudio/Check.h"
#include "mkaudio/Events.h"

#include <functional>
#include <string>

namespace mkaudio {

using AddProblem = std::function<void(Issue issue, bool error, const std::string& track, const std::string& detail)>;
// seconds: how long a clip file is, 0 = not known. A plain track has no problem here
void checkMusic(const EventFile& file, const std::function<double(const std::string&)>& seconds, const AddProblem& add);

} // namespace mkaudio
