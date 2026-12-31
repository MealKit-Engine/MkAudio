#pragma once

// Mistakes in an event file that the game plays around in silence: missing clips, buses nobody defined, settings that do nothing.
// The MkAudio tool's Problems panel and MkAudio --check use it. Reads the clip files, so it takes a moment on a big project.
#include "mkaudio/Decoders.h"
#include "mkaudio/PlayedNames.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mkaudio {

struct ClipInfo {
    double seconds = 0.0;
    uint32_t sampleRate = 0, channels = 0;
    uint64_t bytes = 0; // decoded, as the mixer keeps it (float at 48 kHz)
};
bool readClipInfo(const std::string& file, ClipInfo& out, const Decoders* decoders = nullptr); // false if it can't be decoded

enum class Issue : uint8_t {
    NoClips,         // the event or track has nothing to play
    MissingClip,     // the file isn't there
    UnreadableClip,  // the file can't be decoded
    NoParam,         // switch or blend without a parameter of its own or of the event
    UnknownBus,      // not a standard bus and not defined
    DucksItself,     // duckBy or sidechain names the bus itself or one inside it
    TooManyClips,    // a blend or layer plays the first 4 (32 clips in an event with parameters or parts), music the first 8 stems
    WeightsIgnored,  // weights on a container that isn't random
    RepeatIgnored,   // a loop never ends, so it never repeats
    Distances,       // maxDistance isn't past minDistance
    LongInMemory,    // a long clip that isn't streamed
    StemLength,      // stems drift apart
    LoopRegion,      // loopStart/loopEnd outside the track or the wrong way round; loopStart of an event after its length
    LoopBars,        // the loop isn't a whole number of bars
    UnusedClip,      // an audio file no event, preset or track uses
    UnknownPreset,   // base names a preset that isn't there
    PresetLoop,      // a preset made from itself
    UnknownParent,   // a part inside something that isn't a group or track, inside itself, or too deep (kMaxNesting)
    EmptyGroup,      // a group or track with nothing in it
    UnknownSource,   // a curve from something that isn't a parameter or modulator of the event
    UnknownTarget,   // a curve to something a sound doesn't have, or to a part that isn't there
    CurveOrder,      // points of a curve that go back
    ParamRange,      // max isn't over min, or the default or a state is outside
    UnknownState,    // `when` is neither a number nor a state of the parameter: never picked
    UnusedModulator, // no curve starts at it
    LfoFast,         // faster than the mixer moves values (kLfoLimit)
    NeverPlays,      // chance 0, or weight 0 in a random group
    TrimOutside,     // from and to of a clip leave nothing of the file (an error), or are past its end
    PastEnd,         // a part starts at or after the length of the event
    ScatterFlat,     // scatter on a 2D event
    TimelineIgnored, // `at` of something that isn't on a track or in a layer
    ClipLoopRegion,  // loopTo isn't after loopFrom, or they are outside of what plays of the clip: all of it loops
    ClipLoopIgnored, // loop points of a clip that doesn't loop, or that is streamed
    BadColor,        // color isn't RRGGBB
    SendLoop,        // a send that leads back to its bus, through sends and parents: it is left out. Or one of master
    UnknownEffect,   // a kind that isn't there, or a snapshot or curve names an effect, key or send that isn't
    EffectRange,     // a value outside of what the effect takes
    EffectCount,     // more effects or sends than play (kMaxBusEffects ...)
    HeavyEffect,     // convolution on an event: every sound that plays has its own
    LongImpulse,     // the recording of a convolution is cut at kMaxImpulse
    HdrUnused,       // loudness without HDR above the event, or a window too small to hear anything in
    MarkerOutside,   // a marker below 0 or past the end of the event or track: never reached
    NameClash,       // names that make the same constant, so the header of names has none of them (Names.h)
    SectionRange,    // a section that ends before it starts, or starts outside the track
    SectionOverlap,  // two sections cover the same time: the later start wins while it plays through
    SectionBars,     // a section something goes to isn't whole bars
    UnknownSection,  // jump, enter or land names a section or marker that isn't there
    UnknownTrack,    // enter or tracks names a track that isn't there
    UnknownFill,     // the fill isn't an event
    FillLength,      // the fill is shorter than its beats
    JumpHidden,      // a line after one that always fits at the same place, or a second row of the same track
    NeverReached,    // no way leads to a section
    TempoOrder,      // tempos that go back in time, or say 0
    PlaylistLoop,    // a playlist in a playlist
    NeverEnds,       // a track of a playlist whose sections go round for ever
    ConeOrder,       // coneOuter is smaller than coneInner
    SpatialUnused,   // size, cone, flat or spread of a 2D event
    MaterialTwice,   // two lines for one material: the first counts
    MaterialUnknown, // a surface in a scene without a material, and there is no `default` (CheckOptions::surfaces)
    MissingRecording, // a voice that a language has no file for ("en: guard/hurt.wav"; over 20 of a language: their number)
    PlaceholderVoice, // CheckOptions::placeholders, in the same form
    DialogueClash,   // the dialogue of an event is also the name of one, which say() plays
    NeverSaid,       // the conditions of a line contradict each other, or another line with more of them always fits too
    CueOrder,        // later subtitles that don't come one after another, or that the clip never gets to
    MissingText,     // a subtitle that a language has no text for
    UnknownPlayed,   // the code plays a name that nobody defined: "push (src/Push.cpp:41)"
    NeverPlayed,     // no code, scene or line of this file names the event
    CompressClash,   // two events want one clip compressed in different ways: none counts before the best vorbis before opus
    UnknownSynth,    // a sound without a file of a kind this version doesn't know: it is silent
    SynthRange,      // a value of one is outside of its range
    SynthEndless,    // one without an end in a sequence of an event that loops: the next part never comes
    SynthTwoCurves,  // two curves turn one value of it
    SynthRounds,     // one without an end in an event that comes round: it plays for its length in each round
    UnknownAction,   // a "do" line names an event, snapshot or track that isn't there
    ActionLoop,      // events that start each other at once, for ever
    UnknownVca,      // a bus is held by a VCA that no "vca" line makes
    Memory,          // all clips together are over the budget (stays the last one)
};
inline constexpr uint32_t kMaxNesting = 8; // groups and tracks inside each other
inline constexpr float kLfoLimit = 20.0f;  // Hz: values move once per update of the game
inline constexpr float kMaxImpulse = 10.0f; // seconds
// English text with one %s for Problem::detail
const char* issueText(Issue issue);

struct Problem {
    Issue issue = Issue::NoClips;
    bool error = false;  // the game is missing a sound; false = a warning
    std::string kind;    // "event", "preset", "music", "mixbus", "snapshot", "clip", "" for the whole file
    std::string name;
    std::string detail;
};

struct CheckOptions {
    std::vector<std::string> audioFiles; // every clip name there is (empty = unused clips aren't looked for)
    uint64_t maxClipBytes = 0;           // decoded clips of all banks together (0 = no limit)
    double longSeconds = 30.0;           // clips over this should be streamed
    std::vector<std::string> surfaces;   // what the walls in the game are made of (MaterialUnknown)
    // Dialogue. Clip names have the language of a voice left out ("voices/guard/hurt.wav"), also in audioFiles; these have it
    std::vector<std::string> languages;    // that voices are recorded in
    std::vector<std::string> voiceFiles;   // "voices/en/guard/hurt.wav"
    std::vector<std::string> placeholders; // those of voiceFiles that aren't a real recording
    std::map<std::string, std::vector<std::string>> texts; // by language: the keys that have a text
    // The names of sounds in the code, scenes and tables of the project (playedNames). Without `code` nothing is said about them
    bool code = false;
    std::vector<PlayedName> played;
    const Decoders* decoders = nullptr; // as Desc::decoders
};
// The clips must be resolved (resolveClips). Problems are in file order
std::vector<Problem> checkEvents(const EventFile& file, const CheckOptions& options = {});

} // namespace mkaudio
