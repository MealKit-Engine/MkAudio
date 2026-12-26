#pragma once

// Clip files as a tool takes them in: what a WAV says about itself, and which files belong together. Needs no mixer
#include <cstdint>
#include <string>
#include <vector>

namespace mkaudio {

// Markers and the loop an audio editor wrote into a WAV (chunks cue, LIST adtl and smpl). The mixer never reads them: a tool copies them into the
// event file when asked
struct WavMarks {
    struct Mark {
        std::string name; // a valid part id (validId), no two the same; "marker_1" for one without a name
        double at = 0.0;  // seconds
    };
    std::vector<Mark> marks; // in time order
    bool loop = false;
    double loopFrom = 0.0, loopTo = 0.0; // seconds of the first forward loop; loopTo is after its last sample
};
bool readWavMarks(const std::vector<uint8_t>& bytes, WavMarks& out); // false: not a WAV, or it has neither

// Files that are one sound: "hit_1.wav" .. "hit_5.wav" in one folder are "hit"
struct ClipGroup {
    std::string name;               // a valid event name. No two groups have the same
    std::vector<std::string> files; // as given, by number
};
std::vector<ClipGroup> groupClips(const std::vector<std::string>& files); // in the order they first appear

} // namespace mkaudio
