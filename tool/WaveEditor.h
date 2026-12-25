#pragma once

// The large waveform of the selected clip: zoom and pan, handles for what plays of it, its fades and the part that loops. It only knows seconds of
// a file; App puts the result into the event or the music track. The file itself is never written.
#include "mkaudio/Clips.h"

#include <cstdint>
#include <string>
#include <vector>

namespace mkaudio::tool {

// A file read closely enough to zoom in and to find quiet points
struct FineWave {
    static constexpr size_t kCoarse = 64;
    std::string file;
    std::vector<float> peaks, coarse; // even parts of the file, 0..1. coarse: the largest of kCoarse each
    double seconds = 0.0;
    WavMarks marks;
    void finish(); // fills coarse
    float loudest(double from, double to) const; // seconds
    bool ready() const { return !peaks.empty() && seconds > 0.0; }
};
uint32_t sampleRateOf(const std::vector<uint8_t>& bytes); // of a WAV or Ogg Vorbis file, 0: neither

// The nearest place within `range` seconds where the wave crosses zero, else `at`. Cut there, a clip doesn't click
double snapToZero(const FineWave& w, double at, double range = 0.002);

struct WaveShape {
    double from = 0.0, to = 0.0;         // what plays of the file. to 0: its end
    double fadeIn = 0.0, fadeOut = 0.0;
    double loopFrom = 0.0, loopTo = 0.0; // 0: from, and to
    bool loop = false;
    bool trims = true;                   // false (music): only the loop has handles
    bool operator==(const WaveShape&) const = default;
};
struct WaveView {
    enum class Drag : uint8_t { None, Seek, From, To, FadeIn, FadeOut, LoopFrom, LoopTo };
    std::string file;
    double begin = 0.0, end = 0.0; // seconds shown (end 0: all of it)
    Drag drag = Drag::None;
};
struct WaveEdit {
    bool changed = false;  // the shape
    bool holding = false;  // a handle is held: the end of the drag is the edit
    bool pressed = false, dragged = false, released = false; // on the wave itself: play from `at`
    double at = 0.0;
};
// The widget, as wide as the panel. `coarse`: 1024 parts of the file, for until `fine` is read. playhead below 0: none
WaveEdit waveEditor(WaveView& view, const FineWave* fine, const std::vector<float>& coarse, double seconds, WaveShape& shape, double playhead, float height);

} // namespace mkaudio::tool
