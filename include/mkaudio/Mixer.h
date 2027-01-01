#pragma once

#include "mkaudio/Decoders.h"
#include "mkaudio/EventParts.h"
#include "mkaudio/Loudness.h"

#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// mkaudio: sound event runtime (MkAudio, https://github.com/MealKit-Engine/MkAudio, MIT).
// Puts FMOD/Wwise-style events on top of miniaudio: plays by event name + parameters, and the runtime handles clip selection (random/switch/blend containers),
// random volume/pitch, delays and repeats, parameter curves (volume/pitch/lowpass), 3D attenuation, buses, concurrency limits/stealing, cooldowns, same-frame grouping,
// and voice management (cap on actually mixed voices, inaudible loops become virtual voices).
// Spatial: occlusion amounts per voice (the game casts the rays: emitters() → setOcclusion()), size, cones, several listeners, 5.1 and 7.1, reverb on buses (Freeverb) with gradual changes (reverb zones).
// Bus effects: EQ, compressor with sidechain, echo, reverb, limiter; more of them in any order (EffectDef), also on events; sends to other buses. Dialogue lines that wait for each other. Clip banks loaded per level.
// Mix: ducking (bus A lowers bus B while it sounds), snapshots (sets of bus volume/lowpass turned on and off with a fade).
// Interactive music: tracks with BPM/time signature, transitions at the next beat/bar scheduled to the PCM frame, stingers, stems faded by a parameter.
// This library doesn't depend on the engine (only miniaudio/stb_vorbis/the standard library. The MealKit engine checks with tools\check_libs.ps1).
// Callbacks: listen() tells the game when a sound starts, ends or reaches a marker, and when the music reaches a beat, a bar or a marker.
// Where event definitions are read from (assets/sounds.table in MealKit), where clip files are found, and where logs go are decided by the user.
// All functions are called from one thread (the game's main thread). The audio thread is run by miniaudio, and only bus meters are shared as atomics.
namespace mkaudio {

struct Vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
};
struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};
class Spatializer; // Spatializer.h

// How a 3D sound gets quieter from minDistance (full) to maxDistance (silent)
enum class Falloff : uint8_t {
    Linear,  // evenly
    Inverse, // like in the open air: fast near the sound, a long quiet tail
    Squared, // between the two
};
enum class Steal : uint8_t { Oldest, Quietest, None };
// Where a music transition or stinger lands: right away, the next beat, the next bar of the playing track
enum class Quantize : uint8_t { Immediate, Beat, Bar };

// One sound event. Takes positions in a left-handed system (+z forward)
struct EventDef {
    std::string name;
    std::vector<ClipRef> clips;
    Container container = Container::Random;
    std::string param; // switch/blend/curve parameter name
    float paramMin = 0.0f, paramMax = 1.0f;
    float volume = 1.0f, volumeRandom = 0.0f; // random is ± fraction
    float pitch = 1.0f, pitchRandom = 0.0f;
    float volumeAtMin = 1.0f, volumeAtMax = 1.0f; // curve
    float pitchAtMin = 1.0f, pitchAtMax = 1.0f;
    float lowpassAtMin = 0.0f, lowpassAtMax = 0.0f; // Hz, 0 = off
    bool spatial = true;
    float minDistance = 2.0f, maxDistance = 40.0f;
    std::string bus = "sfx";
    bool loop = false;
    bool stream = false; // streams from disk (music). Otherwise decoded into memory on first use
    uint32_t priority = 50;
    uint32_t maxInstances = 8;
    Steal steal = Steal::Oldest;
    float cooldown = 0.0f; // seconds
    std::string subtitle;  // subtitle key (none if empty)
    float subtitleSeconds = 2.5f;
    // Fully occluded (setOcclusion 1): volume times this and a lowpass at this cutoff (Hz, 0 = no lowpass). Spatial events only
    float occlusionVolume = 0.35f;
    float occlusionLowpass = 1200.0f;
    std::vector<float> weights; // random: how often each clip is picked, next to the others (missing = 1, 0 = never)
    float delay = 0.0f, delayRandom = 0.0f; // seconds before it sounds, and up to this much more
    float fadeIn = 0.0f, fadeOut = 0.0f;    // seconds; fadeOut is the shortest fade stop() uses
    // Ambience: after a clip ends, the next one plays after repeatMin..repeatMax seconds, until stop(). 0, 0 = plays once
    float repeatMin = 0.0f, repeatMax = 0.0f;
    Falloff falloff = Falloff::Linear;
    float doppler = 0.0f;  // pitch change from movement (1 = real, 0 = off). The mixer takes the speed from setPosition/setListener
    std::string bank;      // clips are in memory only while this bank is loaded (loadBank); empty = always
    float lineWait = 5.0f; // say(): seconds the line may wait for its turn before it's dropped
    // Event file format 3. The fields above stay the short form of an event that is a list of clips and one parameter
    std::string base; // the preset it was made from (EventFile::presets). Its values are already in this event: the mixer doesn't look at it
    std::vector<ParamDef> params;
    std::vector<ModulatorDef> modulators;
    std::vector<CurveDef> curves;
    std::vector<ActionDef> actions; // in file order
    std::vector<NodeDef> nodes; // clips, groups and tracks, in file order; those directly in the event come after `clips`
    std::vector<MarkerDef> markers;
    float chance = 1.0f; // 0..1, how often a play sounds
    uint32_t avoid = 1;  // random: this many last clips aren't picked again
    // Each clip plays at a random place this far from the emitter (meters, ± height)
    float scatterMin = 0.0f, scatterMax = 0.0f, scatterHeight = 0.0f;
    float length = 0.0f, loopStart = 0.0f; // of a timeline, seconds (length 0 = the end of the last part)
    float loudness = 0.0f; // dB, how loud it is in the world, for the HDR of its bus (BusDef::hdrWindow)
    std::vector<EffectDef> effects; // of all the sound, in this order, before its bus. Each sound that plays has its own
    std::vector<SendDef> sends;
    // In space
    float size = 0.0f; // radius in meters: close by it comes from all around. It doesn't change how loud it is
    // Quieter and duller behind its back, once Mixer::setDirection said where it looks. Full angles in degrees: all of it is heard inside the inner one
    // (360 = no cone), coneVolume and the lowpass outside the outer one
    float coneInner = 360.0f, coneOuter = 360.0f;
    float coneVolume = 1.0f, coneLowpass = 0.0f; // Hz, 0 = off
    // Dialogue. say(dialogue) plays one of the events that have it, one whose conditions are true
    std::string dialogue;
    std::string speaker; // who says it (empty = anyone). Also a condition: say(..., {{"speaker", "guard"}})
    std::vector<ConditionDef> conditions; // all of them
    std::vector<Cue> cues; // subtitles after `subtitle`
    bool mouth = false;    // measured for Mixer::mouth and mouthShape
    // How a game packs its clips: "none", "vorbis 1".."vorbis 10", "opus 16".."opus 256" (kbit/s), empty = as the project says. The mixer doesn't read it
    std::string compress;
    // For the tool's list. The mixer doesn't read them, and a preset doesn't hand them on
    std::string folder;            // "weapons/guns"
    std::vector<std::string> tags; // words to filter by
    uint32_t color = 0;            // RRGGBB
    bool hasColor = false;
};

// Volume (0..1) at a distance
float attenuation(Falloff falloff, float minDistance, float maxDistance, float distance);

// Bus definition ("mixbus <name>" in the event file). Undefined bus names are created under master with volume 1
struct BusDef {
    std::string name;
    std::string parent = "master";
    float volume = 1.0f; // mix volume (sound designer). Multiplied with the player volume (setBusVolume)
    bool reverb = false; // reverb insert on this bus (amount from setReverb / reverb zones; dry sound passes as is)
    std::string duckBy;  // while a sound plays on this bus (or its children), this bus goes down to duckVolume
    float duckVolume = 0.4f;
    float duckAttack = 0.08f, duckRelease = 0.6f; // seconds to go down / come back
    bool limiter = false;  // keeps the bus's samples under ceiling (looks 5 ms ahead, so the bus sounds that much later). Mostly for master
    float ceiling = -1.0f; // dBFS
    // Tone: high-pass (Hz, 0 = off) and three bands (dB, 0 = off)
    float highpass = 0.0f;
    float eqLow = 0.0f, eqMid = 0.0f, eqHigh = 0.0f;
    float eqLowHz = 200.0f, eqMidHz = 1000.0f, eqHighHz = 5000.0f;
    // Compressor: turns the bus down by how far it is over the threshold. With a sidechain, by how loud that other bus is
    bool compressor = false;
    float compThreshold = -18.0f, compRatio = 4.0f; // dBFS, n:1
    float compAttack = 0.01f, compRelease = 0.2f;   // seconds
    float compMakeup = 0.0f;                        // dB added after it
    std::string sidechain;
    // Echo: repeats of the bus after echoTime (seconds, 0 = off, up to 2)
    float echoTime = 0.0f, echoFeedback = 0.35f, echoMix = 0.3f;
    // Effects in a free order, after all of the above but the limiter
    std::vector<EffectDef> effects;
    std::vector<SendDef> sends; // master has none. One that would lead back to this bus is left out
    // HDR: sounds more than this many dB under the loudest one on the bus (EventDef::loudness) aren't heard, the others keep their distance to it. 0 = off
    float hdrWindow = 0.0f, hdrRelease = 0.5f; // dB, seconds to come back after a loud sound
    float sub = 0.0f; // 0..1: how much of its lows goes to the subwoofer (LFE), on 5.1 and 7.1
    // The VCA that holds this bus, and that fader's value ("vca NAME VOLUME" in the file). It turns the bus by it, on top of `volume`
    std::string vca;
    float vcaVolume = 1.0f;
    // Game values that move the bus ("parameter" and "curve" lines, as in an event; the value is that of the global parameter, setGlobalParam).
    // Targets: "volume" (times the mix volume), "lowpass" (Hz, 0 = off), "send.<bus>" (times the amount), "<effect>.<key>" and "<effect>.on" (the value
    // itself), or a number of busKeys() (the value itself). Snapshots set from there
    std::vector<ParamDef> params;
    std::vector<CurveDef> curves;
};
// The numbers of a bus a snapshot can set (SnapshotSet::what). Not its volume: SnapshotBus has that
struct BusKey {
    EffectKey key;
    float BusDef::*value;
};
std::span<const BusKey> busKeys();

// Snapshot: bus values applied while it's on ("snapshot <name>" in the event file). Several on at once multiply volumes and take the lowest lowpass
struct SnapshotBus {
    std::string bus;
    float volume = 1.0f;
    float lowpass = 0.0f; // Hz, 0 = off
};
// "set <bus> <what> <value>": while the snapshot is on, this value of the bus is that. what: "<effect>.<key>", "<effect>.on" (0, 1), "send.<bus>" or a busKeys() name
struct SnapshotSet {
    std::string bus, what;
    float value = 0.0f;
};
struct SnapshotDef {
    std::string name;
    float fade = 0.3f; // seconds to turn on/off
    std::vector<SnapshotBus> buses;
    int priority = 0;    // where a higher one sets the same, this one isn't heard. Equal ones: volumes multiply, the later one sets
    bool output = false; // an output preset (headphones, night): only setOutput turns it on, and it is applied after all others
    std::vector<SnapshotSet> sets;
    // A curve to "intensity" (0..1) lets a game value move how much of it is heard: then it is always on (setSnapshot has no say), and what
    // setSnapshotIntensity gave multiplies the curve. Not of an output preset
    std::vector<ParamDef> params;
    std::vector<CurveDef> curves;
};

// Music track ("music <name>" in the event file). Stems are clips of the same length played in sync (looping);
// stem 0 always sounds, later stems fade in one after another as stemParam (a global parameter, e.g. tension) goes from paramMin to paramMax
struct MusicDef {
    std::string name;
    std::vector<ClipRef> stems;
    float bpm = 120.0f;
    uint32_t beatsPerBar = 4;
    float offset = 0.0f; // seconds before the first beat (pickup)
    Quantize transition = Quantize::Bar; // where playMusic switches to this track when another one plays
    float crossfade = 0.05f;             // seconds the old track fades out / this one fades in at the transition
    std::string stemParam;
    float paramMin = 0.0f, paramMax = 1.0f;
    float stemFade = 1.0f; // seconds a stem takes to follow a parameter change
    float volume = 1.0f;
    std::string bus = "music";
    bool loop = true;
    float loopStart = 0.0f, loopEnd = 0.0f; // seconds the loop goes back to and from (loopEnd 0 = the end): what is before loopStart plays once
    std::vector<MarkerDef> markers; // seconds from the start of the file, in any order (NoticeKind::MusicMarker)
    // Format 3 (EventParts.h). A track without sections, jumps, tempos, stemItems, groups and tracks plays as it always did
    std::vector<TempoDef> tempos;     // by time
    std::vector<SectionDef> sections; // the earliest one plays first (from the start of the file), then they follow each other by time where no jump says more
    std::vector<JumpDef> jumps;
    std::vector<EnterDef> enters;
    std::vector<ParamDef> params;     // global parameters (setParam) of the conditions and curves: their range and states
    std::vector<StemDef> stemItems;   // after `stems`, kMusicStems together
    std::vector<StemGroupDef> groups;
    std::vector<CurveDef> curves;     // to "<stem>.volume"
    std::vector<std::string> tracks;  // a playlist: it has no stems of its own, and plays these
    Container order = Container::Sequence; // of a playlist: Sequence, Shuffle, Random
    float gap = 0.0f;                 // seconds between two of them. 0: they go over into each other by their `enters`
    uint32_t repeats = 0;             // rounds, 0 = until it is stopped
    float stingerDuck = 1.0f, stingerAttack = 0.05f, stingerRelease = 0.5f; // volume while a stinger plays (1 = no change), seconds down and up
};
inline constexpr uint32_t kMusicStems = 8; // more don't play

// Reverb values (a reverb zone's settings). wet 0 = off
struct ReverbParams {
    float roomSize = 0.5f; // 0..1
    float damping = 0.5f;  // 0..1, high frequencies die faster
    float wet = 0.0f;      // 0..1
    float width = 1.0f;    // 0..1 stereo
};

struct Param {
    const char* name;
    float value;
    const char* state = nullptr; // a ParamState of the event instead of a value (stateParam); an event that doesn't know it ignores it
};
inline Param stateParam(const char* name, const char* state) { return {name, 0.0f, state}; }

// One playing sound. Becomes invalid when it ends or is cut (later calls are ignored).
struct Handle {
    uint32_t index = 0xFFFFFFFFu;
    uint32_t generation = 0;
    bool valid() const { return index != 0xFFFFFFFFu; }
};

// What is between a listener and a sound (Mixer::setOcclusion): how much of it is blocked, and what comes through there
struct Occlusion {
    float blocked = 0.0f; // 0 = clear .. 1
    float volume = 0.0f;
    float lowpass = 0.0f; // Hz, 0 = off (20000 too)
};
// Who hears 3D sounds. Several on one screen: each sound is heard once, by the nearest
struct ListenerDef {
    Vec3 position;
    Vec3 forward{0.0f, 0.0f, 1.0f}, up{0.0f, 1.0f, 0.0f};
};
inline constexpr uint32_t kMaxListeners = 4;
// Rooms and the openings between them (Mixer::setRooms): a sound in another room comes through the openings, or through the walls if that is louder. A point
// is in the smallest box it is in. Boxes of one name are one room, and outside of all is a room too
struct RoomDef {
    std::string name;
    Vec3 center, half; // of a box
    Quat rotation;
};
struct PortalDef { // a rectangle. It joins the rooms before and behind its middle
    std::string name;
    Vec3 center;
    Vec3 right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f};
    float halfWidth = 0.5f, halfHeight = 1.0f;
    float open = 1.0f; // 0..1
};

// What happened, for Mixer::listen. Things of the same frame come in the order of this list, but for MusicSection
enum class NoticeKind : uint8_t {
    MusicEnded,   // another track takes over, the music was stopped, or a track that doesn't loop is over. A fade out is still heard after it
    MusicStarted, // the first frame of a track, after the MusicEnded of the one before
    MusicBar,     // the first beat of a bar, before its MusicBeat
    MusicBeat,    // from the first beat on: a pickup (MusicDef::offset) sends none. The numbers run on over loops, as in MusicInfo
    MusicMarker,  // MusicDef::markers, each time it is passed
    Started,      // the first frame of a sound, after its delay. One that never starts sends none
    Marker,       // EventDef::markers, each time it is passed, also while the sound is virtual. It belongs to the audio: at pitch 0.5 the marker at 1 s comes after 2 s
    Ended,        // once for every valid handle, also of a sound that never started. After a fade out, when it is over
    MusicSection, // a section begins (Notice::marker), also when it comes round. After MusicStarted, before MusicBar
};
enum class EndReason : uint8_t {
    Finished, // it was over
    Stopped,  // stop, stopAll, stopMusic, another track, or its definition is gone. Also when it hadn't started
    Cut,      // the mixer ended it while it played: a limit, or it couldn't be heard
    Dropped,  // it never started: a limit, cooldown, chance, or no clip
};
struct Notice {
    NoticeKind kind = NoticeKind::Started;
    EndReason reason = EndReason::Finished; // Ended, MusicEnded
    Handle handle;      // of the sound. Its functions do nothing any more after Ended
    std::string name;   // event or track. Empty for playFile. A playlist starts and ends once itself, beside its tracks
    std::string marker; // Marker, MusicMarker; MusicSection: the section
    uint64_t frame = 0; // the engine frame it falls on. It is heard about one period of the device later
    double late = 0.0;  // seconds between that frame and this update
    uint32_t bar = 0, beat = 0; // MusicBar, MusicBeat: as in MusicInfo
};
constexpr uint32_t noticeBit(NoticeKind k) { return 1u << static_cast<uint32_t>(k); }
using Listener = std::function<void(const Notice&)>;

// Where a playing sound is (playhead), in seconds of its clip: what a transport or a waveform shows
struct Playhead {
    bool valid = false; // false: the sound ended, or never started
    uint32_t clip = 0;  // the clip of the event that plays (the first one of a blend, which plays all of them)
    double seconds = 0.0;
    double length = 0.0; // 0 = not known (not mixed now)
    bool paused = false;
    bool waiting = false; // its delay, or between two clips of a repeating event
    // The event has a timeline (hasTimeline): seconds and length are of that, not of a clip, and length is always known. The body starts at 0;
    // while the start part plays, seconds is 0, and while the end part does, it stays where stop() came
    bool timeline = false;
    Part part = Part::Body; // which of the three plays now
};

// What moves in a playing sound right now: its parameters (after speed and range) and its modulators (0..1), in the order the event lists them.
// An event that only has the short form gives its one parameter
enum class ValueKind : uint8_t { Parameter, Modulator };
struct ValueInfo {
    std::string name;
    float value = 0.0f;
    ValueKind kind = ValueKind::Parameter;
};
// One clip that plays in a sound: which part of the event it is, and where it is in its file (seconds)
struct PartInfo {
    std::string node;  // NodeDef::id of the clip or of the group it was picked from; empty = the event's own clips
    std::string clip;  // ClipRef::name, or "synth:<id>"
    std::string track; // NodeDef::id of its track, empty = none
    double start = 0.0; // seconds of the sound's timeline it starts at, in the round that plays (0 without one, and for start and end parts)
    double seconds = 0.0; // of the file: a trimmed clip begins at its `from`
    double length = 0.0;  // of the whole file
    Part part = Part::Body;
    bool waiting = false; // opened, but its time hasn't come yet
};

enum class LogLevel : uint8_t { Info, Warn };

// What is mixed for. Device: as many speakers as the device has, 5.1 or 7.1; stereo with any other number, and without a device
enum class Speakers : uint8_t { Stereo, Device, Surround51, Surround71 };

struct Desc {
    uint32_t maxVoices = 32; // number of actually mixed voices
    bool muted = false;
    // Mixes without a device (tests, offline rendering): sound is pulled with render(). sampleRate is used then (the device's value if there is a device)
    bool noDevice = false;
    uint32_t sampleRate = 48000;
    uint64_t seed = 0;                                             // cosmetic randomness (from the time if 0)
    std::function<void(LogLevel level, const std::string&)> log; // writes nothing if absent
    // Reads a whole clip file (path from resolveClips) into out; false if missing. Absent = clips are opened from disk.
    // Set when clips live in a pack file (MealKit pack files): streamed music is read whole too
    std::function<bool(const std::string& path, std::vector<uint8_t>& out)> readFile;
    // Streams (music, events with `stream`) read their whole file into memory and play from there; sounds of one file share it (Stats::streamBytes).
    // For tools and development builds: miniaudio crashes when a file it streams from the disk is written over in place, as audio editors do.
    // The sound is the same. Off, streams read the disk bit by bit; with readFile they are in memory anyway
    bool streamFromMemory = false;
    // Music is decoded whole when it is opened. For renders without a device: they run faster than a stream is read
    bool decodeMusic = false;
    // Largest sound or music file that is opened, in bytes (0 = no limit). A bigger file is refused with a log warning: the file
    // is decoded by stb_vorbis/dr_libs, and an oversized or crafted one must not take all memory. Sound effects are decoded whole
    uint64_t maxFileBytes = 256ull << 20;
    // Decoded clips over this many bytes give a log warning (0 = no limit). Nothing is refused: unload a bank or stream long clips
    uint64_t clipBudgetBytes = 0;
    Speakers speakers = Speakers::Stereo;
    uint32_t maxListeners = 1; // of setListeners, up to kMaxListeners
    // Directions for headphones (Spatializer.h), for setHeadphones. init() opens it, so give one only if it may be wanted; shutdown() lets it go. Only in stereo with one listener
    std::shared_ptr<Spatializer> spatializer;
    // The language a voice file is spoken in, for the later subtitles that fit it (Cue). Asked once when such a sound starts; the sound keeps the answer.
    // Empty, or without this: the one of setLanguage
    std::function<std::string(const std::string& file)> languageOf;
    const Decoders* decoders = nullptr; // more kinds of files, for clips of events (Opus.h)
    // For loadBankAsync. runJob runs a job on another thread, at most two at a time are asked for. shutdown() waits for one that runs, and one that hasn't
    // begun then does nothing. Without it update() reads and decodes a little each time, for loadBudgetMs, at least 4096 frames
    std::function<void(std::function<void()>)> runJob;
    bool readFileThreadSafe = false; // readFile may be called by such a job. Else update() reads the files for the jobs, one each time
    float loadBudgetMs = 2.0f;
    // Clips of events without a bank load like those of loadBankAsync("") too, so setEvents doesn't wait: bankLoaded("") is true when they are there.
    // With runJob, readFile and readFileThreadSafe, whole files of streams and music are read by jobs as well (two more at a time): a sound or a track
    // that needs one begins a moment later, when it is there. musicGoTo and musicNext don't wait, and neither does a sound with a time of its own
    // (a stinger on the beat)
    bool loadInBackground = false;
    bool readFileFixed = false; // what readFile gives doesn't change while the mixer runs (a pack): a file that plays isn't read again for the next sound of it
};

// What mixing costs (Mixer::setProfiling): averages over the last second, in microseconds a block. A block is what the device asks for at once
struct BusCpu {
    std::string name;
    float filterUs = 0.0f, eqUs = 0.0f, compressorUs = 0.0f, echoUs = 0.0f, reverbUs = 0.0f, limiterUs = 0.0f;
    float effectsUs = 0.0f; // BusDef::effects
    float maxUs = 0.0f;     // the longest block, all of the bus
};
struct CpuInfo {
    float load = 0.0f, loadMax = 0.0f; // of the time a block lasts: 1 = all of it
    uint32_t overruns = 0; // blocks that took longer than they last, since it was turned on
    float voicesUs = 0.0f; // all but the buses: decoding, pitch, place, and the effects of single sounds
    std::vector<BusCpu> buses;
};

struct VoiceInfo {
    std::string event;
    bool virtualVoice = false; // not mixed, only the playback position is counted (far, quiet, or over the limit)
    bool loop = false;
    float audibility = 0.0f; // volume × distance attenuation
    float distance = 0.0f;
    double age = 0.0;
    float occlusion = 0.0f; // current (smoothed) occlusion
    bool waiting = false;   // between two clips of a repeating event
    bool paused = false;
    Handle handle; // for values(), parts(), playhead()
    float hdr = 0.0f; // dB that HDR turns it up or down now
    // Of a 3D sound
    uint32_t listener = 0; // who hears it (setListeners)
    std::string room;      // it is in (setRooms), empty = outside of all
    float blocked = 0.0f;  // as `occlusion`
    bool viaPortal = false; // it comes through an opening, not straight. `distance` is the length of that way then
    float spread = 0.0f;   // how wide it is, degrees
    Vec3 position;         // where it is, with its scatter
    std::string clip;      // what plays, by the name in the events file, or "synth:<id>" of a part without a file. Of several the first
};
// A bank named by events (EventDef::bank)
struct BankInfo {
    std::string name; // empty: the events without a bank
    bool loaded = false;
    uint32_t events = 0;
    uint64_t bytes = 0; // decoded clips its events use now (a clip two banks use counts in both)
};
// What a mouth does now. The five vowels are how strongly to use the lip shape of each, 0..1: together they are `open`, so they go straight into the
// weights of a face's shape keys
struct MouthShape {
    float open = 0.0f;
    float a = 0.0f, i = 0.0f, u = 0.0f, e = 0.0f, o = 0.0f; // as in father, see, too, bed, go
};
// Dialogue lines (say): the one playing first, then the waiting ones in the order they will play
struct LineInfo {
    std::string event;
    bool playing = false;
    uint32_t priority = 0;
    float waited = 0.0f; // seconds
    std::string dialogue; // of the event
    std::string speaker;  // of the event, or as given to say
};
// A mixed 3D voice: the game checks the line from the listener to position and passes the result to setOcclusion
struct Emitter {
    Handle handle;
    Vec3 position;
    float audibility = 0.0f;
    float occlusion = 0.0f; // current target
};
struct MusicInfo {
    std::string track; // playing (or about to start) track, empty if none
    std::string next;  // track waiting for its transition point
    float bpm = 0.0f;
    uint32_t beatsPerBar = 4;
    uint32_t bar = 0;     // from 0
    float beat = 0.0f;    // position inside the bar (0..beatsPerBar)
    double seconds = 0.0; // position in the stems, and how long they are (0 = not known)
    double length = 0.0;
    // Of a track with sections. nextSection: where it goes from here as things are now, empty = it ends; nextIn: seconds until then
    std::string section, nextSection;
    double nextIn = 0.0;
    std::string playlist; // the one `track` is played by
};
struct SnapshotInfo {
    std::string name;
    bool on = false;
    float weight = 0.0f; // 0..1 during the fade
    float intensity = 1.0f; // setSnapshotIntensity
    int priority = 0;
    bool output = false;
};
struct EffectInfo {
    std::string id;
    EffectKind kind = EffectKind::Eq;
    bool on = true;    // now, with the snapshots
    float gain = 1.0f; // what a compressor (without its makeup) or limiter turns the bus down to
};
struct HdrInfo {
    std::string bus;
    float top = 0.0f;    // dB, where the loudest sound is now. It plays at full level
    float window = 0.0f; // dB under it that are heard
};
struct CullInfo {
    std::string event;
    const char* reason; // "cooldown", "max instances", "max instances (stolen)", "voice limit", "same frame", "missing event", "missing clip", "nothing picked" (a switch without a match, or every part missed its chance), "chance" (EventDef::chance missed), "inaudible", "line waited too long", "line interrupted", "missing music"
    double time = 0.0;
    uint64_t number = 0; // 1, 2, 3 ... in the order they were dropped: what a poller of culls() has seen already
};
struct BusInfo {
    std::string name;
    float volume = 1.0f; // player volume (setBusVolume)
    float peak = 0.0f;   // recent output peak (0..1+)
    float mix = 1.0f;    // mix volume (BusDef)
    std::string parent;  // empty for master
    float duck = 1.0f;     // current ducking gain
    float snapshot = 1.0f; // current snapshot volume
    float lowpass = 0.0f;  // current snapshot lowpass (Hz, 0 = off)
    bool reverb = false;
    bool limiter = false;
    float limiterGain = 1.0f; // what the limiter turns the bus down to now (1 = nothing to do)
    bool compressor = false;
    float compressorGain = 1.0f; // the same for the compressor, without its makeup gain
    std::vector<SendDef> sends;  // those that play, as they are now
    std::vector<EffectInfo> effects;
    float driven = 1.0f; // what the curves of the bus make of its volume now (BusDef::curves)
};
// A sound with a subtitle played (same keys merge into one line and extend the time)
struct Subtitle {
    std::string key;
    float secondsLeft = 0.0f;
    std::string speaker; // empty = not known
};
// What a tool silences while listening; it isn't part of the event file. Names of events and buses, a bus with all that is in it. Mute wins over solo,
// and with any solo everything else is silent. Silenced sounds go on without being heard, so they come back where they would be
struct Audition {
    std::vector<std::string> muteEvents, soloEvents, muteBuses, soloBuses;
    bool empty() const { return muteEvents.empty() && soloEvents.empty() && muteBuses.empty() && soloBuses.empty(); }
};
struct Stats {
    uint32_t realVoices = 0;
    uint32_t virtualVoices = 0;
    uint32_t playsThisFrame = 0;
    uint32_t culledThisFrame = 0;
    uint64_t clipBytes = 0; // decoded clips in memory
    uint64_t streamBytes = 0; // files that streams play from memory (Desc::streamFromMemory, Desc::readFile), as they are on the disk
    double updateMs = 0.0;
};

class Mixer {
public:
    Mixer();
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    // Opens the default output device. Buses master (top), music, sfx, ui, voice. false if there's no device (later calls do nothing)
    bool init(const Desc& desc = {});
    void shutdown();
    bool ready() const;

    // Replaces event definitions (initially, and when the definition file changes). Cooldowns/last clips carry over by name,
    // and playing sounds find their new definitions by name (vanished events stop). Clips to decode into memory are decoded here
    void setEvents(std::vector<EventDef> events);
    // Replaces bus definitions. Missing buses are created, buses without a definition go back to the defaults. Cyclic parents go under master
    void setBuses(const std::vector<BusDef>& buses);
    // Replaces snapshot / music definitions (snapshots that are on stay on by name, the playing track keeps playing if its name remains)
    void setSnapshots(std::vector<SnapshotDef> snapshots);
    void setMusic(std::vector<MusicDef> tracks);

    // Play request. The actual start happens in update() (if the same event is played many times in one frame, up to the limit, loudest first)
    Handle play(std::string_view event, Vec3 position, std::initializer_list<Param> params = {});
    Handle play2D(std::string_view event, std::initializer_list<Param> params = {});
    // The event with a sound the game chose (a recording of the player, a downloaded line): `file` (a path as in ClipRef::file) plays in place of the
    // event's part called "slot", or without one of every clip that would play. Bus, volume, effects, 3D and the rest are the event's own.
    // The file is read at once (a "stream" event streams it). One that can't be read ends the sound
    Handle playWith(std::string_view event, const std::string& file, Vec3 position, std::initializer_list<Param> params = {});
    Handle play2DWith(std::string_view event, const std::string& file, std::initializer_list<Param> params = {});
    void setParam(Handle handle, std::string_view name, float value); // NaN and infinite values are ignored, here and in setGlobalParam
    void setParam(Handle handle, std::string_view name, std::string_view state); // by the name of a state: "wood"
    void setPosition(Handle handle, Vec3 position);
    void setDirection(Handle handle, Vec3 forward); // where a sound with a cone looks (EventDef::coneInner). Without it the cone does nothing
    // Fades out over fadeSeconds, at least EventDef::fadeOut; an adsr on the volume plays its release first. An event with an end part (Part::End)
    // fades the rest and plays that. The handle stays playing until all of it is over; stopping it once more cuts the end part
    void stop(Handle handle, float fadeSeconds = 0.0f);
    void stopAll(); // sounds, what still rings of their effects, and dialogue lines (music goes on: stopMusic)
    bool playing(Handle handle) const;
    // Pause keeps the sound where it is until it is resumed or stopped; it still counts as playing. A paused sound stops without a fade
    void pause(Handle handle, bool on = true);
    bool paused(Handle handle) const;
    // Goes on from that point of the clip (also before the first update(): play, then seek = start from a point). Past the end, a sound ends
    // and a loop wraps around. With a timeline it is the point of that: 0 is the very beginning, start part included, any other point is past it
    void seek(Handle handle, double seconds);
    Playhead playhead(Handle handle) const;
    void values(Handle handle, std::vector<ValueInfo>& out) const; // empty once it ended, and before the first update()
    void parts(Handle handle, std::vector<PartInfo>& out) const;   // the clips that are mixed now
    void setGlobalParam(std::string_view name, float value); // parameters an event couldn't find on the sound (also music stem parameters)
    void setGlobalParam(std::string_view name, std::string_view state); // each event looks the state up in its own parameter
    // Forgets the global parameters that curves of buses and snapshots go by, so the mix is that of their defaults again (a match is over)
    void resetMixParams();

    // Dialogue: lines play one at a time. A line waits while another plays, the one with the higher EventDef::priority first; it interrupts a line
    // of lower priority, and is dropped after EventDef::lineWait seconds. Its subtitle shows when it starts, for as long as it lasts
    void say(std::string_view event, Vec3 position, std::initializer_list<Param> params = {});
    void say2D(std::string_view event, std::initializer_list<Param> params = {});
    void stopLines(float fadeSeconds = 0.1f); // the one playing and all that wait
    void lines(std::vector<LineInfo>& out) const;
    // say(name) plays the event of that name. When there is none, one of the events whose EventDef::dialogue it is: of those whose speaker and conditions
    // fit now, one with the most conditions (a speaker counts as one). Equal ones take turns in a random order. A condition looks at the parameters
    // given here, then the default of a parameter the event declares, then the global one; a value nobody gave fits nothing. None fits: silence.
    // The parameter "speaker" (a state: stateParam("speaker", "guard")) says who speaks
    //
    // The language later subtitles are for. When voices change with it, resolve the clips again and give them to setEvents: what plays ends in the old one
    void setLanguage(std::string_view language);
    // How far open the mouth is, 0..1, from how loud the clip is by itself: distance and mix don't matter. Only of events with `mouth`, else 0
    float mouth(Handle handle) const;
    float mouthOf(std::string_view speaker) const; // of what this speaker says now
    // The same with the vowel it hears in the clip, of any language: which shape the lips make
    MouthShape mouthShape(Handle handle) const;
    MouthShape mouthShapeOf(std::string_view speaker) const;

    // Banks: clips of events with a bank are decoded by loadBank (a loading screen: it returns when they are ready) and freed by unloadBank
    // when no loaded event uses them. Sounds that play go on. An event of a bank that isn't loaded still plays, read from disk with a warning
    void loadBank(std::string_view bank);
    void unloadBank(std::string_view bank);
    // Without waiting: update() takes the clips over as they are ready, and bankLoaded is true then, also when some can't be read (a warning each).
    // Its events play meanwhile, from the disk and without a warning. loadBank finishes it on the spot, unloadBank gives it up
    // "" is what has no bank (Desc::loadInBackground)
    void loadBankAsync(std::string_view bank);
    float bankProgress(std::string_view bank) const; // 0..1, 1 = loaded
    bool bankLoaded(std::string_view bank) const;
    void banks(std::vector<BankInfo>& out) const;

    // Audition one clip file (an asset browser's preview button): plays it 2D on the "ui" bus at volume and replaces the previous audition,
    // from a point of the file (seconds), once or around until stop().
    // The hidden event it uses is not in eventNames() and survives setEvents(). The file is decoded into memory on first use
    Handle playFile(const std::string& file, float volume = 1.0f, double from = 0.0, bool loop = false);
    // Reads a clip again after its file changed (path as in ClipRef::file). Sounds that use it go on at their place with the new one (within about 10 ms;
    // a stream is silent for one update), music too, without a gap. One of playFile stops.
    // true also for a file nothing uses: it can be read. false: it can't be (a program may still be writing it: try again later) and the old one stays.
    // A WAV or OGG that ends too early counts as still being written, an OGG until its last page says so. Files that may change while they are streamed
    // need Desc::streamFromMemory
    bool reloadClip(const std::string& file);
    // Waveform of a clip file for drawing: the largest absolute sample (mixed to mono, 0..1) in each of bins equal parts, and the length in seconds.
    // Reads through Desc::readFile when set. false if the file can't be read
    bool peaks(const std::string& file, uint32_t bins, std::vector<float>& out, double& seconds) const;

    // Occlusion: 3D voices being mixed (the game checks a few of them per frame) and the result for one (0 = clear .. 1 = blocked, eased in)
    void emitters(std::vector<Emitter>& out) const;
    void setOcclusion(Handle handle, float amount); // blocked as the event says it (occlusionVolume, occlusionLowpass)
    // The same with what comes through the walls that are there (EventFile::materials) in place of the event's own. `listener` is where the game looked from:
    // it counts only while that one hears the sound (VoiceInfo::listener)
    void setOcclusion(Handle handle, const Occlusion& occlusion, uint32_t listener = 0);
    // Reverb on buses with reverb set: moves to these values over seconds (entering/leaving a reverb zone)
    void setReverb(const ReverbParams& reverb, float seconds = 0.5f);
    const ReverbParams& reverb() const; // target
    void setSnapshot(std::string_view name, bool on); // not for output presets
    bool snapshot(std::string_view name) const;
    // How much of a snapshot is heard (0..1, 1 at first), whether it is on or not. It moves there within the snapshot's fade
    void setSnapshotIntensity(std::string_view name, float amount);
    // The output preset (SnapshotDef::output) the player chose, one at a time; "" = none. The name stays when definitions are replaced, and one that
    // isn't defined yet starts as soon as it is. The same name again does nothing
    void setOutput(std::string_view name);
    const std::string& output() const;
    // A value of an effect of a bus (key: effectKeys, or "on"), until the next setBuses. Snapshots go from there
    void setEffect(std::string_view bus, std::string_view effect, std::string_view key, float value);
    void hdr(std::vector<HdrInfo>& out) const; // buses with a window, empty without one

    // Music: switches to the track at its transition point (its MusicDef::transition, or the given one). The same track again does nothing
    void playMusic(std::string_view track);
    void playMusic(std::string_view track, Quantize at);
    // Right away and from a point of the track (seconds), in place of what plays, also the same track: a tool's playhead
    void playMusicFrom(std::string_view track, double seconds);
    void stopMusic(float fadeSeconds = 1.0f);
    // Goes to a section of the track that plays, whatever its jumps say. keep: to the same bar and beat of it. false: there is no such section, or
    // nothing plays
    bool musicGoTo(std::string_view section, std::optional<Quantize> at = {}, bool keep = false); // without `at`: at the next bar
    void musicNext(Quantize at = Quantize::Bar); // the next track of the playlist that plays
    // A 2D event played on the next beat/bar of the music (right away if no music)
    Handle stinger(std::string_view event, Quantize at = Quantize::Beat, std::initializer_list<Param> params = {});
    MusicInfo music() const;

    // Rooms and the openings between them. A sound in another room is heard through the openings, from where they are and as far away as the way is long, or
    // through the walls (setOcclusion) if that is louder. Its cone still counts as seen straight. They stay until they are given again; none: nothing of it
    void setRooms(std::vector<RoomDef> rooms, std::vector<PortalDef> portals);
    void setPortalOpen(std::string_view name, float open); // all portals of that name: 0 closed .. 1. Move it with the door
    // Directions as ears hear them (Desc::spatializer) instead of panning, for 3D sounds. A setting of the player: sounds that play change within 50 ms.
    // The `cross` of stereo effects is off meanwhile. false: it can't be turned on (no spatializer, more than two speakers, several listeners)
    bool setHeadphones(bool on);
    void setListener(Vec3 position, Vec3 forward);
    void setListeners(std::span<const ListenerDef> listeners); // up to Desc::maxListeners. setListener is one of them, looking level
    // Loudness of what goes out (master, after its limiter). Costs nothing until it is turned on; turning it on or reset starts over
    void setLoudnessMeter(bool on);
    void resetLoudness();
    LoudnessInfo loudness() const; // a new value every 100 ms
    // The spectrum of a bus's output. One bus at a time; an empty or unknown name turns it off, and then nothing runs
    void setSpectrum(std::string_view bus);
    // dBFS of `bands` bands, evenly spaced in octaves from 20 Hz to 20 kHz: the loudest tone in each. false until enough was heard
    bool spectrum(uint32_t bands, std::vector<float>& db) const;
    // What the audio thread spends its time on. It costs a little itself; off (as at first) nothing
    void setProfiling(bool on);
    CpuInfo cpu() const; // empty while it is off
    void globalParams(std::vector<std::pair<std::string, float>>& out) const; // as setGlobalParam set them, without those set to a state by name
    // What went out since the last call, mono at sampleRate(). For recordings (Session.h): the first call turns it on and gives nothing, a second or more
    // without one turns it off
    void heard(std::vector<float>& out) const;
    void setAudition(const Audition& audition); // empty = everything sounds, as after init() and shutdown()
    void setBusVolume(std::string_view bus, float volume);
    // The game's fader of a VCA, on top of the file's: one for several buses, wherever they are in the tree. 1 = as the file says
    void setVcaVolume(std::string_view vca, float volume);
    float busVolume(std::string_view bus) const;
    void setMuted(bool muted);
    bool muted() const;
    const std::vector<Subtitle>& subtitles() const;

    // PCM streams for sound the game makes itself, voice chat above all: a mono float stream that plays on a bus (the "voice" bus, so music
    // ducks under it). push from the game thread; when the stream runs dry it plays silence. Returns 0 if it can't be opened
    // spatial = placed in the world with setStreamPosition (pan and distance attenuation through the listener), like a 3D sound
    uint32_t openStream(std::string_view bus, uint32_t sampleRate = 48000, bool spatial = false);
    void setStreamPosition(uint32_t stream, Vec3 position, float minDistance = 1.0f, float maxDistance = 25.0f); // spatial streams only
    uint32_t pushStream(uint32_t stream, const float* mono, uint32_t frames); // frames accepted (the ring holds about 1.4 s)
    uint32_t streamBuffered(uint32_t stream) const;                          // frames waiting to be played
    void closeStream(uint32_t stream);

    // Callbacks. A listener is called at the end of update(), never inside another function, with what happened since the last one, by frame. kinds:
    // noticeBit of each kind, or ~0u. It may call everything here but update(); what that causes comes with the next update(). It hears what happens
    // after listen, and an unlistened one is never called again. Of a long pause between updates only the last 32 beats and the last round of the
    // markers in a loop come. Costs nothing without listeners, and never changes the sound.
    // This is view only: time doesn't advance without a running device, so never wait for a callback to go on with the game
    uint32_t listen(uint32_t kinds, std::string_view name, Listener f); // of the event or track `name`, empty = all. Returns its id
    uint32_t listen(Handle h, uint32_t kinds, Listener f);              // of one sound; removed by itself after its Ended. 0: the sound is over
    void unlisten(uint32_t id);
    void unlistenAll(); // also by shutdown(), which drops what wasn't told yet

    // Once per frame: handles play requests, manages voices, cleans up finished sounds, calls the listeners (dt in seconds)
    void update(double dt);
    // When Desc::noDevice: writes frames frames of mixed sound into out (frames × channels() floats). Returns the number of frames written
    uint64_t render(float* out, uint64_t frames);

    // For inspection (editor panels etc.)
    std::vector<std::string> eventNames() const;
    const EventDef* event(std::string_view name) const;
    void voices(std::vector<VoiceInfo>& out) const;
    const std::deque<CullInfo>& culls() const;
    void buses(std::vector<BusInfo>& out) const;
    void snapshots(std::vector<SnapshotInfo>& out) const;
    const Stats& stats() const;
    uint32_t sampleRate() const;
    uint32_t channels() const;
    uint32_t maxVoices() const;

private:
    struct Impl;
    Impl* m = nullptr;
};

} // namespace mkaudio
