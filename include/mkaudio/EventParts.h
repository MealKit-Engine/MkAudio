#pragma once

// The parts an event can be made of (event file format 3, mkaudio/Events.h): parameters, modulators, curves, and clips, groups and tracks inside
// each other. They live in EventDef's vectors in file order and refer to each other by name.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

struct ClipRef {
    std::string name; // name used in messages (e.g. "sounds/hit_1.wav")
    std::string file; // file path to open (empty = missing clip: playing it gives "missing clip")
};

// Appended only
enum class Container : uint8_t {
    Random,
    Switch,
    Blend,
    Sequence, // the clips in order, one per play
    Shuffle,  // every clip once in random order, then again
    Layer,    // all together
};

// How a curve goes from one point to the next
enum class CurveShape : uint8_t {
    Linear,
    Hold,   // stays, then jumps
    Smooth, // slow at both ends
    In,     // slow at the start
    Out,    // slow at the end
    Exp,    // even in ratios (Hz, volume); a straight line when a value isn't over 0
};
struct CurvePoint {
    float x = 0.0f, y = 0.0f;
    CurveShape shape = CurveShape::Linear; // of the part after this point
};
struct CurveDef {
    std::string from;   // a parameter, or a modulator (0..1)
    std::string target; // "volume", "pitch", "lowpass", or of one part: "engine.volume"
    std::vector<CurvePoint> points;
};
// Value at x. Before the first and after the last point it stays; 1 without points
float curveValue(const std::vector<CurvePoint>& points, float x);

// Where a parameter gets its value from when the game doesn't set it
enum class ParamSource : uint8_t {
    Game,
    Distance, // to the listener, meters
    Angle,    // from where the listener looks, 0 (ahead) .. 180 degrees
    Speed,    // of the sound, m/s
};
struct ParamState { // a name for a value: "wood"
    std::string name;
    float value = 0.0f;
};
struct ParamDef {
    std::string name;
    float min = 0.0f, max = 1.0f;
    float initial = 0.0f; // "default" in the file
    bool hasInitial = false; // without it, min
    float speed = 0.0f;   // units per second it moves to a new value, 0 = at once
    ParamSource source = ParamSource::Game;
    std::vector<ParamState> states;
};

enum class ModulatorKind : uint8_t { Lfo, Adsr, Follower };
enum class LfoShape : uint8_t { Sine, Triangle, Square, Saw, Random };
// Something that moves by itself, 0..1: a wave, the life of the sound, or how loud a bus is. Curves connect it. defaultModulator has the file's defaults
struct ModulatorDef {
    std::string name;
    ModulatorKind kind = ModulatorKind::Lfo;
    float rate = 1.0f, phase = 0.0f; // lfo: Hz, 0..1
    LfoShape shape = LfoShape::Sine;
    float attack = 0.0f, decay = 0.0f, sustain = 1.0f, release = 0.0f; // adsr: seconds, sustain 0..1. attack and release also of a follower
    std::string bus = "master"; // follower: min..max dB of this bus are 0..1
    float min = -40.0f, max = 0.0f;
};
ModulatorDef defaultModulator(ModulatorKind kind);
// 0..1 of a wave after this many cycles (seconds * rate + phase). A sine starts in the middle and rises, a triangle and a saw start at 0, a square
// at 1. Random holds a new value each cycle, another row of them for another seed
float lfoValue(LfoShape shape, double cycles, uint32_t seed = 0);

enum class NodeKind : uint8_t { Clip, Group, Track };
enum class Part : uint8_t { Body, Start, End };
// A clip, group or track of an event. Tracks play side by side and their children start at `at`; a group picks from its clips and children by its container
struct NodeDef {
    std::string id;
    std::string in; // the group or track it is in, empty = the event itself
    NodeKind kind = NodeKind::Clip;
    ClipRef clip;               // Clip
    std::vector<ClipRef> clips; // Group: plain clips, before the children
    std::vector<float> weights; // of the plain clips
    Container container = Container::Random;
    std::string param; // switch, blend
    uint32_t avoid = 1; // random: this many last picks aren't picked again
    Part part = Part::Body; // directly in the event only
    std::string when;       // switch: the state or value it plays at; blend: where it is full
    float at = 0.0f;        // seconds on a track or in a layer (hasTimeline)
    float weight = 1.0f, chance = 1.0f;
    float volume = 1.0f, volumeRandom = 0.0f;
    float pitch = 1.0f, pitchRandom = 0.0f;
    // Clip: seconds of the file it plays (to 0 = the end) and its fades, in seconds of the file too. One that loops fades in once and never out
    float from = 0.0f, to = 0.0f;
    float fadeIn = 0.0f, fadeOut = 0.0f;
    bool loop = false;
    // A clip that loops plays from `from` to loopTo and then loopFrom to loopTo again and again. Seconds of the file; loopTo 0 = `to`, or the end.
    // Clips in memory only, a streamed one loops whole
    float loopFrom = 0.0f, loopTo = 0.0f;
};
struct MarkerDef {
    std::string name;
    float at = 0.0f; // seconds
};

} // namespace mkaudio
