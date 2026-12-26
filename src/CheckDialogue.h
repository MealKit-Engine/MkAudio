#pragma once

// What checkEvents says about dialogue: recordings and texts by language, lines nobody hears, later subtitles
#include "mkaudio/Check.h"

#include <functional>

namespace mkaudio {

// end: how long an event is (0 = not known), on the clock its cues are on. Everything here is a warning; kind is "event" or empty
void checkDialogue(const EventFile& file, const CheckOptions& options, const std::function<double(const EventDef&)>& end,
                   const std::function<void(Issue issue, const char* kind, const std::string& name, const std::string& detail)>& add);

} // namespace mkaudio
