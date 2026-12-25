#pragma once

// Sounds without a file: wind, engines and the clicks of a menu, made while they play. A part "synth <id> <kind>" of an event (format 3) stands where a
// clip would, and "<id>.<key> <value>" sets it. Standard library only, EventParts.h includes this.
// How a kind sounds is part of the format: a kind whose arithmetic changes after a release gets a new name ("wind2")
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio {

// Appended only
enum class SynthKind : uint8_t {
    Wind,
    Engine, // four-stroke
    Ui,     // a short tone or noise
};
inline constexpr uint32_t kSynthKinds = 3;
enum class SynthShape : uint8_t { Sine, Triangle, Square, Noise }; // the value of "shape", by name in the file

struct SynthKey {
    const char* name;
    float def, min, max; // values outside play as the nearest one
    bool curve;          // a curve may turn it: "<id>.<name>", the value itself in the unit of the key
    const char* unit;    // "Hz", "s", "rpm" or ""
    bool log;            // even in ratios: a slider. min may be 0
};
// The one table of values: the file, checkEvents, the mixer and the tool go by it. The order is that of SynthDef::values
std::span<const SynthKey> synthKeys(SynthKind kind);
inline constexpr uint32_t kSynthValues = 8; // the most keys a kind has

struct SynthDef {
    SynthKind kind = SynthKind::Wind;
    float values[kSynthValues] = {}; // in the order of synthKeys; defaultSynth fills them
    uint32_t seed = 0;               // 0: another one each time it plays
    // A kind this version doesn't know (of a newer one). It is silent, and is written back as it was read
    std::string other;
    std::vector<std::pair<std::string, std::string>> otherValues;
};
SynthDef defaultSynth(SynthKind kind);
const char* synthName(SynthKind kind); // "wind", "engine", "ui"
bool synthNamed(std::string_view name, SynthKind& out);
const char* synthShapeName(SynthShape shape);
uint32_t synthKeyNamed(SynthKind kind, std::string_view name); // its number in synthKeys, 0xFFFFFFFF: none
float synthValue(const SynthDef& def, std::string_view key);   // as it plays (in range), 0 without such a key

// Wind and engines go on until they are stopped if the event loops. Without that, and in one that comes round (it loops with a "length", a track or a part
// that begins later: comesRound), they end after their key "length", as Ui always does
bool synthEndless(SynthKind kind);
double synthSeconds(const SynthDef& def); // that length

// Mono, as it plays alone at volume 1. seconds 0: its own length; more, and an endless kind goes on that long (Ui still ends by itself).
// The same seed (not def.seed, which is for whoever plays it) gives the same samples
std::vector<float> renderSynth(const SynthDef& def, uint32_t seed, float seconds, uint32_t rate);

} // namespace mkaudio
