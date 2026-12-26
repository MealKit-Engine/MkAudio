#pragma once

// Ogg Opus files as clips of events, for Desc::decoders. In a library of its own (mkaudio_opus), so that a program without them has no libopus
#include "mkaudio/Decoders.h"

namespace mkaudio {

// Mono and stereo, at 48 kHz as Opus has it. The length is exact and a loop has no gap. Other files are left to the other decoders
const Decoders* opusDecoders();

} // namespace mkaudio
