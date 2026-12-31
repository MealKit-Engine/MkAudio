#pragma once

// The parts an event can be made of (event file format 3, mkaudio/Events.h): parameters, modulators, curves, and clips, groups and tracks inside
// each other. They live in EventDef's vectors in file order and refer to each other by name.
#include "mkaudio/Synth.h"

#include <cstdint>
#include <span>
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
    // "volume", "pitch", "lowpass", or of one part: "engine.volume". "send.<bus>" times the amount of a send. "<effect>.<key>" is the value itself
    // ("<effect>.on" too, on from 0.5). Of a 3D event: "flat" 0..1, how much of its direction is lost, and "spread" 0..360, how wide it is in degrees; the
    // highest of several counts
    std::string target;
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
enum class LfoShape : uint8_t { Sine, Triangle, Square, Saw, Random, Noise }; // Noise: from one random value smoothly to the next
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

enum class NodeKind : uint8_t { Clip, Group, Track, Synth }; // appended only
enum class Part : uint8_t { Body, Start, End };
// A clip, group or track of an event. Tracks play side by side and their children start at `at`; a group picks from its clips and children by its container
struct NodeDef {
    std::string id;
    std::string in; // the group or track it is in, empty = the event itself
    NodeKind kind = NodeKind::Clip;
    ClipRef clip;               // Clip
    SynthDef synth;             // Synth: a sound without a file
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

// ---------------------------------------------------------------- Music with sections ("music" blocks, mkaudio/Events.h)
// These words stand for themselves in `jump` and `enter` lines: no section or marker of a track can be called so
//   end bar beat immediate stop start same none
struct TempoDef { // from `at` on; a new bar starts there. MusicDef::bpm, beatsPerBar and offset are the first part
    float at = 0.0f; // seconds of the file
    float bpm = 120.0f;
    uint32_t beats = 0; // per bar, 0 = as before
};
struct SectionDef { // a named part of the file
    std::string name;
    float from = 0.0f, to = 0.0f; // seconds. to 0: up to the next section by time, or the end of the file
};
enum class Compare : uint8_t { Equal, NotEqual, Less, LessEqual, Greater, GreaterEqual }; // = != < <= > >=
struct ConditionDef {
    std::string param;
    Compare op = Compare::Equal;
    std::string value; // a number, or a state of the parameter
};
// What an event does beside sounding ("do" lines): a designer's way to change the mix, the music or other sounds without game code
enum class ActionWhen : uint8_t { Start, End }; // when the sound begins, or is over. One that never started (limit, cooldown) does neither
// Appended only
enum class ActionKind : uint8_t {
    Play,     // another event, where this one is and with its parameters
    Stop,     // every sound of an event
    Snapshot, // on or off
    Set,      // a global parameter: a number, or a state of the parameter
    Music,    // a track, "none" stops it
};
struct ActionDef {
    ActionWhen when = ActionWhen::Start;
    ActionKind kind = ActionKind::Play;
    std::string target; // event, snapshot, parameter or track
    std::string value;  // Snapshot: "on" or "off". Set: the number or state
    float after = 0.0f; // seconds later. A start action that still waits is dropped when the sound is stopped or cut, not when it is over
    float fade = 0.0f;  // Stop, and "none" of Music: seconds (0 = as the sound says, 1 s for music)
    bool with = false;  // Play: the sound stays with this one, follows its position and stops when it is over
    bool operator==(const ActionDef&) const = default;
};

// A later subtitle of a long line: from this second of the clip on
struct Cue {
    float seconds = 0.0f;
    std::string key;      // "-" hides the subtitle
    std::string language; // of the recording. A language with cues of its own uses only those. Empty = for all others
};
struct FillDef { // an event that plays over a change: the old part stops, and the new one starts this many beats later
    std::string event; // empty = none
    float beats = 0.0f;
};
// Where a track goes on. Of the lines that fit at the earliest point, the first in the file wins
// A line from `*` doesn't count in the section it goes to, unless it is at `end`; one at `immediate` never goes from a section to itself
struct JumpDef {
    std::string from = "*"; // a section, or "*" (every one)
    std::string to;   // a section, or "stop": the track is over there
    std::string at = "end"; // the end of the section, "bar", "beat", "immediate" or a marker
    std::vector<ConditionDef> conditions; // all of them
    float chance = 1.0f; // asked at each point: at every beat with "beat"
    bool keep = false;   // lands on the same bar and beat of the section, not on its start
    float fade = 0.005f; // seconds from the old place to the new one
    FillDef fill;
};
enum class LandKind : uint8_t { Start, Same, Section, Marker }; // Same: the bar and beat the other track is at
// How another track goes over to this one: a row of the table. The most exact `from` counts, not the order
struct EnterDef {
    std::string from = "*"; // "track", "track.section", "*" (any track) or "none" (silence)
    std::string at;   // as in JumpDef, of the track that is left. Empty = MusicDef::transition
    LandKind land = LandKind::Start;
    std::string landName; // of the section or marker
    float out = -1.0f, in = -1.0f; // seconds the fades take, below 0 = MusicDef::crossfade
    FillDef fill;
};
struct StemDef { // a stem with settings of its own
    std::string name;
    ClipRef clip;
    float volume = 1.0f, weight = 1.0f, chance = 1.0f;
    std::string in;     // the group that picks it, empty = it always plays
    float fade = -1.0f; // seconds to follow its curves, below 0 = MusicDef::stemFade
};
struct StemGroupDef { // picks which of its stems and groups play together
    std::string name;
    Container order = Container::Random; // Random, Shuffle, Sequence
    uint32_t count = 1;     // that many together
    bool everyPlay = false; // once when the track starts, not at each section ("every play" in the file)
    uint32_t avoid = 1;     // Random: this many last picks aren't picked again
    std::string in;         // another group
    float weight = 1.0f, chance = 1.0f;
};

// ---------------------------------------------------------------- Effects and sends, of a bus or an event
// Appended only
enum class EffectKind : uint8_t {
    Eq,
    Compressor,
    Echo,
    Reverb,
    Limiter,
    Distortion,
    Chorus,
    Flanger,
    Pitch,
    Tremolo,
    Radio,
    Convolution, // the sound of a room or a thing, from a recording of it (EffectDef::ir)
    Stereo,
    Filter, // one band with a resonance: low-pass, high-pass, band-pass, notch or peak
    Gate,   // quiet under the threshold
    Phaser,
    Crusher, // fewer bits and a lower sample rate
    Parametric, // four bands with their own pitch, gain and width
    Multiband,  // a compressor each for the lows, mids and highs
};
inline constexpr uint32_t kEffectKinds = 19;
// A value of an effect: "<id>.<name>" in the file. Values outside of min..max play as the nearest one
struct EffectKey {
    const char* name;
    float min, max, initial;
    bool log;         // even in ratios: a slider, and a snapshot on its way. min may still be 0 (off)
    const char* unit; // "dB", "Hz", "s", "ms", ":1", "semitones" or ""
    // Names of the values 0, 1, 2 ... with spaces between, for a key that is a choice. The file has the name
    const char* choices = nullptr;
};
std::span<const EffectKey> effectKeys(EffectKind kind);
inline constexpr uint32_t kEffectValues = 12; // the most keys a kind has
struct EffectDef {
    std::string id;
    EffectKind kind = EffectKind::Eq;
    bool on = true;                   // false: bypassed. A snapshot can turn it on
    float values[kEffectValues] = {}; // in the order of effectKeys; defaultEffect fills them
    std::string sidechain;            // compressor: the bus it listens to, empty = its own sound
    ClipRef ir;                       // convolution: the recording ("ir" in the file)
};
EffectDef defaultEffect(EffectKind kind);
// How much an equalizer (eq, filter, parametric) lifts or cuts at a pitch, dB; for drawing its curve. false: the kind has no such curve
bool effectResponseDb(const EffectDef& effect, float hz, float& db, uint32_t sampleRate = 48000);
struct SendDef { // a copy of the sound to another bus, after effects and volume
    std::string bus;
    float amount = 0.0f; // 0..kMaxSend
};
inline constexpr float kMaxSend = 4.0f;
// What plays of a longer list
inline constexpr uint32_t kMaxBusEffects = 8, kMaxBusSends = 8, kMaxEventEffects = 4, kMaxEventSends = 4;

} // namespace mkaudio
