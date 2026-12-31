#pragma once

#include "mkaudio/Mixer.h"

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Event file (assets/sounds.events in MealKit projects). Edited by the authoring tool MkAudio and read by the game as is (no export).
// It's text that merges in git:
//   # MealKit audio events. Edit them in MkAudio or by hand.
//   @format audio-events 2
//
//   mixbus music
//   volume 0.8
//
//   event hit
//   clips sounds/hit_1.wav sounds/hit_2.wav
//   container random
//   volumeRandom 0.15
//   bus sfx
//
//   snapshot pause
//   fade 0.3
//   volume music 0.5
//   lowpass sfx 800
//
//   music explore
//   stems music/explore_base.ogg music/explore_drums.ogg
//   bpm 96
//   stemParam tension
//   marker drop 32.5              seconds from the start of the file (format 3)
// Music with sections (format 3). Every line is a fact of its own, and one with a word that isn't known is left out whole:
//   music battle
//   stems sounds/b_bass.wav sounds/b_drums.wav
//   tempo 48 140 3                from second 48 on: 140 bpm, 3 beats a bar
//   section intro 0               ID START [END], seconds
//   section a 8
//   section b 24 48
//   section outro 48 56
//   parameter threat              as in an event; its value is that of the global parameter
//   threat.state calm 0
//   threat.state boss 1
//   stem choir sounds/b_choir.wav keys: volume weight chance in fade
//   choir.volume 0.8
//   group mood random             random|shuffle|sequence. Keys: count every(section|play) avoid in weight chance
//   curve threat choir.volume 0:0 1:1:smooth
//   jump a b at bar if threat = boss      FROM TO [at P] [if C and C] [chance N] [keep] [fade S] [fill EVENT BEATS]
//   jump a a                              FROM "*": every section. TO "stop": the end. P: end (default) bar beat immediate, or a marker
//   jump b outro at end if threat = calm fill drum_roll 2
//   enter explore at bar land same out 1 in 1     FROM [at P] [land start|same|section ID|marker ID] [out S] [in S] [fill EVENT BEATS]
//   enter explore.cave land section a     FROM: track, track.section, * or none (silence)
//   stingerDuck 0.5               also stingerAttack, stingerRelease
//
//   music radio                   a playlist
//   tracks song_a song_b
//   order shuffle                 sequence|shuffle|random. Also: gap 2, repeats 3
// "event <name>"/"mixbus <name>"/"snapshot <name>"/"music <name>" open a block ("bus" is the key setting an event's output bus, so bus definitions are mixbus), followed by "key value" lines. Keys not written are defaults (initial values of EventDef/BusDef).
// Event keys are EventDef field names as is, clips are space-separated paths (relative to the user; assets-relative in MealKit), container is random/switch/blend/sequence/shuffle/layer,
// weights are space-separated numbers next to the clips, falloff is linear/inverse/squared,
// steal is oldest/quietest/none, booleans are true/false. Snapshot lines are "volume <bus> <v>" and "lowpass <bus> <Hz>"; music keys are MusicDef
// field names (stems are clips, transition is immediate/beat/bar). Writing outputs only keys differing from defaults, in a fixed key order.
//
// Format 3 adds presets and the parts of an event (mkaudio/EventParts.h). Every line names its object, so a merge can't put a line into the wrong one:
//   preset footstep               a block like an event. Presets come first in the file
//   volumeRandom 0.1
//
//   event step
//   base footstep                 starts with the preset's values; the lines below change them
//   container switch
//   param surface
//   parameter surface             a header line declares an object ...
//   surface.max 1                 ... and "<id>.<key> <value>" sets it
//   surface.state grass 0
//   surface.state wood 1
//   group grass shuffle
//   grass.clips sounds/grass_1.wav sounds/grass_2.wav
//   grass.when grass
//   clip wood sounds/wood.wav     the path is the rest of the line
//   wood.when wood
//   wood.volume 0.8
// Headers: "parameter ID", "modulator ID lfo|adsr|follower", "curve SOURCE TARGET X:Y[:SHAPE] ...", "clip ID PATH", "group ID CONTAINER", "track ID",
// "marker ID SECONDS". IDs are letters, digits, _ and -, unique in the event ("send" is reserved). Keys are the field names of EventParts.h; "<id>.in <parent>" nests.
// Headers are read before the lines that set their parts, wherever they stand in the block.
// Objects of a preset are inherited by kind: "<id>.<key>" changes one in place, a header of a kind replaces all of that kind, and
// "none parameters|modulators|curves|structure|markers|effects|sends|if|cue" drops them. An own part wins over one of the preset with the same id. A list or text the preset has is emptied by its key alone ("clips").
// A clip that loops can have a loop region: "<id>.loopFrom <seconds>" and "<id>.loopTo <seconds>".
// Mixing, in a mixbus, event or preset: "send BUS AMOUNT", "effect ID KIND" (played in this order) and "<id>.<key> VALUE" with the keys of effectKeys,
// "<id>.on false", "<id>.ir PATH" (convolution) and "<id>.sidechain BUS" (compressor). In an event they are parts like the others ("none effects", "none sends").
// A mixbus has "hdrWindow DB" and "hdrRelease S", an event "loudness DB". A snapshot has "priority N", "output true" and "set BUS WHAT VALUE", where WHAT is
// "<effect>.<key>", "send.<bus>" or a number key of the bus.
// VCAs: "vca NAME VOLUME" before all blocks, like materials; a mixbus line "vca NAME" puts the bus under it
// Space: "size M", "coneInner D", "coneOuter D" (full angles), "coneVolume V" and "coneLowpass HZ" of an event; the curve targets "flat" (0..1) and "spread"
// (0..360 degrees), which are of the whole sound; "sub V" of a mixbus. What walls let through stands before all blocks, one line each:
//   material wood volume 0.35 lowpass 1200
// Dialogue: events with the same "dialogue NAME" are the lines of one situation, and say("NAME") picks one of those whose conditions are true:
//   event line.guard.hurt
//   clips voices/guard/hurt.wav   looked up as voices/<language>/guard/hurt.wav by who resolves the clips (voicePath)
//   subtitle line.guard.hurt
//   dialogue greet
//   speaker guard
//   mouth true                    how loud it is and its vowels move lips (Mixer::mouth, mouthShape)
// Sounds without a file (mkaudio/Synth.h): "synth ID wind|engine|ui" stands where a clip would, and curves turn its values:
//   synth motor engine
//   motor.cylinders 6
//   curve rpm motor.rpm 0:0 7000:7000
// Packing a game: "compress auto|none|vorbis 1..10|opus 16..256" (kbit/s) of the clips of an event, before what the project says. The mixer doesn't read it
//   if health < 0.3 and situation = combat      PARAMETER =|!=|<|<=|>|>= VALUE, a number or a state. More of these lines: all of them
//   cue 2.4 line.guard.hurt.2     from this second on another subtitle, "-" for none; "cue 2.9 line.guard.hurt.2 en" is only for that language
// The lines "if" and "cue" are parts ("none if", "none cue"). One with a word that isn't known is left out whole.
// "folder weapons/guns", "tag loud combat" and "color e06c4a" sort the tool's list. The mixer doesn't read them, and a preset doesn't hand them on.
// Markers call the game (Mixer::listen): "marker ID SECONDS" in an event, a preset or a music block.
// An event parameter (`param`) that is also declared takes its range from the declaration.
//
// Versions: writing uses the lowest version that holds the contents (eventsFormatOf), so a file without the features of 3 stays a 2 and older readers
// take it without a warning. When the format changes, bump kEventsFormatVersion and add a migrate for old versions on the reading side
// (format line of the MealKit tool contract). A new key or header that is off by default needs no new version: an older reader warns and goes on.
// Version 2 added occlusion, bus reverb/ducking, snapshots and music; version 1 and 2 files read as they are. The bus keys limiter and ceiling
// came later without a new version, and so did the keys of 0.7 (weights, delays, fades, repeats, falloff, doppler, bank, lineWait; EQ, compressor and
// echo of a bus; music loopStart/loopEnd): an older reader plays the sound without them, and reads container sequence and falloff as a bad value
// (random, linear). A reader of version 2 takes only the plain keys of a version 3 file.
namespace mkaudio {

inline constexpr const char* kEventsFormatKind = "audio-events";
inline constexpr uint32_t kEventsFormatVersion = 3; // read

// What comes through one wall of a material. The game knows what a wall is made of (MealKit: the scene field `surface`), looks here, and gives the result to
// Mixer::setOcclusion. The mixer doesn't read them. "default" is for walls that have no line
struct MaterialDef {
    std::string name;
    float volume = 0.0f;
    float lowpass = 20000.0f; // Hz, 20000 = off
};

// One fader over several buses ("vca NAME VOLUME"; a bus says "vca NAME" to be held by it)
struct VcaDef {
    std::string name;
    float volume = 1.0f;
};

struct EventFile {
    std::vector<BusDef> buses;
    std::vector<EventDef> events; // file order
    std::vector<SnapshotDef> snapshots;
    std::vector<MusicDef> music;
    std::vector<EventDef> presets; // "preset <name>": events that only others are made from (EventDef::base). They hold effective values too
    std::vector<MaterialDef> materials; // the first of a name counts
    std::vector<VcaDef> vcas;
};

struct ParseMessage {
    uint32_t line = 0;
    bool error = false; // false = warning (reads what it knows and continues)
    std::string text;
};

// Reads text. Bad lines are left in messages and skipped (false if the format line is a different kind entirely). Clip file is empty (resolveClips)
bool parseEvents(std::string_view text, EventFile& out, std::vector<ParseMessage>* messages = nullptr);
std::string writeEvents(const EventFile& file);
// The version writeEvents writes: 3 if something needs it, else 2. A later addition to mixbus, snapshot or music that an older reader would play
// wrong belongs here too: a file that uses it is a 3
uint32_t eventsFormatOf(const EventFile& file);

bool loadEventFile(const std::string& path, EventFile& out, std::vector<ParseMessage>* messages = nullptr);
bool saveEventFile(const std::string& path, const EventFile& file); // writes to a temp file in the same folder and swaps it in

// Clip name (path written in the file) → file path to open. Returns an empty string if not found. Also stems and the recordings of convolutions
void resolveClips(EventFile& file, const std::function<std::string(const std::string& name)>& resolve);

const EventDef* findPreset(const EventFile& file, std::string_view name);
// Swaps the preset `name` for `preset` (its name may be new). Everything made from it follows; what those events and presets set themselves stays.
// `lost` gets what could not stay, e.g. a setting of a clip that is gone. false, and nothing changes: no such preset, a bad or taken name, or a
// base that leads back to it
bool changePreset(EventFile& file, std::string_view name, const EventDef& preset, std::vector<std::string>* lost = nullptr);
// Makes an event from another preset (empty = none: its values stay as they are). What it set itself stays, the rest comes from the preset.
// `lost`: as in changePreset. false, and nothing changes: no such preset. For a preset, do it on a copy and give that to changePreset
bool setBase(const EventFile& file, EventDef& event, std::string_view base, std::vector<std::string>* lost = nullptr);

// Gives `target` what changed from `before` to `after` (two versions of one event), and nothing else: one edit for several events. Settings that were
// taken away go back to what the preset of `target` has. Clip lists change only where target has the same clips, and new or removed clips, groups and
// tracks don't. `lost` gets what target has no place for, e.g. a setting of a part it doesn't have
void applyChange(const EventFile& file, const EventDef& before, const EventDef& after, EventDef& target, std::vector<std::string>* lost = nullptr);

// Gives every bus the volume of its VCA (BusDef::vcaVolume). parseEvents did it; call it again after changing vcas or a bus's vca
void applyVcas(EventFile& file);
// The "do" lines of events and presets follow a new name. `kind` Play: of an event (also in "stop" lines)
void renameActionTargets(EventFile& file, ActionKind kind, std::string_view from, std::string_view to);

// A clip named "event:NAME" isn't a file: where it would play, the event of that name starts, and lasts as long as the outer one at least
inline constexpr std::string_view kEventClip = "event:";
inline bool isEventClip(const ClipRef& c) { return std::string_view(c.name).starts_with(kEventClip); }
// Every sound file clip of an event: the plain list, clip parts and the lists of groups ("event:" ones are no files)
void forEachClip(EventDef& event, const std::function<void(ClipRef&)>& visit);
void forEachClip(const EventDef& event, const std::function<void(const ClipRef&)>& visit);
// The recordings of convolution effects, of an event or a bus (forEachClip doesn't visit them: they aren't played)
void forEachImpulse(std::vector<EffectDef>& effects, const std::function<void(ClipRef&)>& visit);
void forEachImpulse(const std::vector<EffectDef>& effects, const std::function<void(const ClipRef&)>& visit);
// Every sound file the event file names: clips, stems and recordings of presets, events, buses and music
void forEachFile(EventFile& file, const std::function<void(ClipRef&)>& visit);
void forEachFile(const EventFile& file, const std::function<void(const ClipRef&)>& visit);
// Turns the plain clip list of the event (or of the group `group`) into clip parts, which have settings of their own. Sounds the same
void expandClips(EventDef& event, std::string_view group = {});
// The way back, when no clip has more than a weight. false: nothing changed
bool compactClips(EventDef& event, std::string_view group = {});

// The event runs on a clock: it has a track, a start or end part, a length, or something that starts later in a layer
bool hasTimeline(const EventDef& event);
// How a looping event with a timeline loops. true: all of it comes round (EventDef::loopStart to length) and is picked again. false: it has nothing but
// start and end parts beside its container, and each clip that was picked loops by itself, as without a timeline
bool comesRound(const EventDef& event);
// Seconds of the timeline: EventDef::length, or where its last part ends (the body; start and end parts are beside it). Of a group, the longest clip
// counts, at the pitches the event and its parts have without random and curves. seconds: how long a file is
double lengthOf(const EventDef& event, const std::function<double(const ClipRef&)>& seconds);
// Whether `at` of this part counts: it is on a track or in a layer
bool usesAt(const EventDef& event, const NodeDef& part);
// Seconds of the timeline a part starts at: its own `at` and those of what it is in
double startOf(const EventDef& event, const NodeDef& part);

// Name validation: only letters/digits/_ - . (the file's "event <name>" line and game code's play("name"))
bool validName(std::string_view name);
// Of a part of an event: letters/digits/_ -, and not "send" (kept for curve targets "send.<bus>")
bool validId(std::string_view id);
// An id no part of the event has yet, made from wish (a file name, a word)
std::string freeId(const EventDef& event, std::string_view wish);

// The same of a section or marker of music: also not one of the words of `jump` and `enter` lines (EventParts.h)
bool validMusicId(std::string_view id);
// The track an EnterDef::from names, and the section of it (empty: none given). The longest name of a track that is there wins, so a track may be
// called "boss.phase2". "*" and "none" stay as they are
std::pair<std::string, std::string> enterSource(const std::vector<MusicDef>& music, std::string_view from);

// "health < 0.3 and situation = combat", as after `if`. false: error says what is wrong, and out is empty
bool parseConditions(std::string_view text, std::vector<ConditionDef>& out, std::string& error);
// Where a voice is in a language: "voices/a.wav", "en" -> "voices/en/a.wav". Anything that isn't in voices/ stays as it is
std::string voicePath(std::string_view clip, std::string_view language);

// The parameter a switch or blend goes by: the group's own, else the event's. group null: the event itself
const std::string& paramOf(const EventDef& event, const NodeDef* group);
// The parameter `when` of a part is about: that of the group it is in (empty: it is in none)
const std::string& whenParamOf(const EventDef& event, const NodeDef& part);
const char* containerName(Container c);
const char* falloffName(Falloff f);
const char* stealName(Steal s);
const char* quantizeName(Quantize q);
const char* curveShapeName(CurveShape s);
const char* paramSourceName(ParamSource s);
const char* modulatorName(ModulatorKind k);
const char* lfoShapeName(LfoShape s);
const char* partName(Part p);
const char* effectName(EffectKind k); // "eq", "compressor" ...
bool effectNamed(std::string_view name, EffectKind& out);

} // namespace mkaudio
