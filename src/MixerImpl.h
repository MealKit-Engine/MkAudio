#pragma once

// The mixer's insides, shared by Mixer.cpp (public functions, clips, banks, dialogue lines), MixerVoices.cpp, MixerParts.cpp, MixerBuses.cpp
// MixerMusic.cpp, MixerNotices.cpp, MixerTools.cpp, MixerSends.cpp, MixerSnapshots.cpp, Hdr.cpp and Timeline.cpp
#include "mkaudio/Mixer.h"

#include "BusEffects.h"
#include "Effects.h"
#include "Lowpass.h"
#include "MiniaudioConfig.h"
#include "Notices.h"
#include "Program.h"
#include "Slice.h"
#include "Tap.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace mkaudio {

constexpr uint32_t kVoiceSlots = 256;    // real + virtual + waiting to start
constexpr uint32_t kMaxLayers = 4;       // number of clips a blend container plays together
constexpr size_t kCullHistory = 256;     // record of culled sounds
constexpr float kInaudible = 0.002f;     // below this counts as inaudible (virtual voice)
constexpr uint32_t kMaxStems = 8;        // stems of one music track
constexpr float kOcclusionEase = 0.12f;  // seconds occlusion takes to follow a new amount
constexpr float kOpenCutoff = 20000.0f;  // lowpass "open" (Hz)
constexpr double kLineGap = 0.2;         // seconds between two dialogue lines
constexpr float kTeleport = 150.0f;      // m/s: a faster move is a jump, not a movement to hear (Doppler)
constexpr double kOpenAhead = 0.2;       // seconds before its time a clip of a timeline is opened
constexpr uint32_t kMaxPicks = 1024;     // clips one round of a timeline has in all
constexpr int64_t kForever = INT64_MAX;  // engine frame that never comes
constexpr size_t kMaxTails = 32;         // sounds that ended and whose effects still ring
constexpr double kTailSeconds = 10.0;    // the longest of them
constexpr double kLookahead = 0.05;      // seconds ahead music/stinger times are scheduled (the audio thread mixes in chunks)

using FileBytes = std::shared_ptr<const std::vector<uint8_t>>;

// Reads clip files for miniaudio (Mixer.cpp): through Desc::readFile, or from the disk
struct ReaderVfs {
    ma_vfs_callbacks cb{}; // first member: miniaudio casts the ma_vfs* to ma_vfs_callbacks*
    ma_default_vfs disk;
    const std::function<bool(const std::string&, std::vector<uint8_t>&)>* read = nullptr; // null: the disk
    uint64_t maxBytes = 0; // Desc::maxFileBytes
    struct Kept { // the file openable() just read, for the opens right after it
        std::string path;
        FileBytes bytes;
    } kept;
    // Files that reloadClip read whole and could decode. Until the end of the next update they are opened as they were then, whatever is on the disk now
    std::unordered_map<std::string, FileBytes> held;
};

// What a file was like: the same stamp is taken as the same contents
struct FileStamp {
    uint64_t size = 0;
    int64_t version = 0; // write time, or a hash of the bytes (Desc::readFile)
    bool operator==(const FileStamp&) const = default;
};
bool diskStamp(const std::string& path, FileStamp& out); // false: no such file
// A file streams play from memory. Several of one path: it changed, and old sounds go on with what they opened
struct StreamedFile {
    std::string path; // empty: nobody else is to open it
    FileStamp stamp;
    std::weak_ptr<const std::vector<uint8_t>> bytes; // those who play it hold it
};
struct KnownFile {
    FileStamp stamp;
    bool good = false; // a decoder can open it
};

// Cosmetic randomness (PCG32, unrelated to determinism)
struct Random {
    uint64_t state = 0x853c49e6748fea9bull;
    explicit Random(uint64_t seed = 1) { reseed(seed); }
    void reseed(uint64_t seed) {
        state = 0;
        next();
        state += seed;
        next();
    }
    uint32_t next() {
        const uint64_t old = state;
        state = old * 6364136223846793005ull + 1442695040888963407ull;
        const uint32_t shifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const uint32_t rot = static_cast<uint32_t>(old >> 59u);
        return (shifted >> rot) | (shifted << ((~rot + 1u) & 31u));
    }
    uint32_t below(uint32_t n) { return n ? next() % n : 0; }
    float range(float a, float b) { return a + (b - a) * (static_cast<float>(next() >> 8) / 16777216.0f); }
};

// The last samples of a bus, for Mixer::spectrum. The audio thread writes, the main thread reads
struct SpectrumTap {
    static constexpr uint32_t kRing = 8192, kSize = 4096;
    std::atomic<float> ring[kRing] = {};
    std::atomic<uint64_t> written{0};
    uint32_t bus = 0;   // main thread only: whose it is
    uint64_t start = 0; // and `written` when it became so
    void write(const float* samples, uint32_t frames, uint32_t channels) {
        uint64_t at = written.load(std::memory_order_relaxed);
        for (uint32_t f = 0; f < frames; ++f, ++at)
            ring[at % kRing].store((samples[f * channels] + samples[f * channels + (channels > 1 ? 1 : 0)]) * 0.5f, std::memory_order_release);
        written.store(at, std::memory_order_release);
    }
};

// Node after each bus: equalizer → lowpass (snapshots) → compressor → echo → reverb → chain (BusDef::effects) → limiter (each on buses that have it) → peak meter,
// loudness (master).
// The main thread writes the atomics, the audio thread keeps the rest
struct FxNode {
    ma_node_base base;
    std::atomic<float> peak{0.0f};
    std::atomic<float> cutoff{0.0f}; // Hz, 0 = off
    std::atomic<bool> reverbOn{false};
    std::atomic<float> wet{0.0f}, room{0.5f}, damp{0.5f}, width{1.0f};
    std::atomic<bool> limiterOn{false};
    std::atomic<float> ceiling{1.0f}, limiterGain{1.0f};
    std::atomic<bool> loudnessOn{false}, loudnessReset{false};
    std::atomic<float> loudness[6] = {}; // LoudnessInfo's fields in order
    std::atomic<float> eq[Equalizer::kValues] = {};
    std::atomic<bool> compressorOn{false};
    std::atomic<float> comp[5] = {};         // threshold, ratio, attack, release, makeup
    std::atomic<FxNode*> sidechain{nullptr}; // buses live until shutdown
    std::atomic<float> compressorGain{1.0f};
    std::atomic<float> level{0.0f};          // peak of the last chunk (what a sidechain reads)
    std::atomic<bool> followed{false};       // a modulator listens to this bus
    std::atomic<float> loudest{-1.0f};       // highest level since the main thread took it (-1: nothing mixed since then)
    std::atomic<bool> echoOn{false};
    std::atomic<float> echo[3] = {};         // time, feedback, mix
    std::atomic<Chain*> chain{nullptr};      // Bus::chain. One that was taken away is kept until the audio thread is through with it (Impl::retired)
    std::atomic<SpectrumTap*> spectrum{nullptr}; // the mixer owns it until shutdown
    uint32_t rate = 48000;
    // audio thread only
    Equalizer equalizer;
    bool compressing = false, echoing = false;
    Compressor compressor;
    Echo repeats;
    float applied = 0.0f;
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f;
    float z[2][2] = {};
    float currentWet = 0.0f;
    Freeverb verb;
    bool limiting = false;
    Limiter limiter;
    LoudnessMeter meter;
};

void publishLoudness(FxNode& fx, const LoudnessInfo& i);
extern ma_node_vtable g_fxVtable;

struct Bus {
    std::string name;
    ma_sound_group group;
    FxNode fx;
    BusDef def;          // as given, with what setEffect changed since
    BusDef now;          // its numbers with the snapshots
    std::unique_ptr<Chain> chain; // def.effects
    std::vector<ma_node*> to;     // where it goes: its parent, then the sends that play
    std::unique_ptr<Tap> tap;     // only with sends
    std::vector<uint32_t> sendOut; // by def.sends: its output of the tap, 0 = it doesn't play
    std::vector<uint32_t> sendTo;  // and the bus it goes to
    std::vector<float> sendAmount; // with the snapshots
    // Mixer::setAudition (findWays). Solo: it or one above it is soloed; what goes in comes to a soloed bus, by parents or sends; soloed sound goes through it
    bool under = false, leads = false, behind = false;
    bool fed = false;    // something is sent to it or one below it
    float audition = 1.0f; // as Voice::heard, of one that is fed: a muted return
    float top = 0.0f;    // HDR: dB of the loudest sound
    float volume = 1.0f; // player volume
    float mix = 1.0f;    // mix volume (BusDef)
    uint32_t parent = 0; // master (0) is its own parent
    bool reverb = false;
    std::string duckBy;
    float duckVolume = 0.4f, duckAttack = 0.08f, duckRelease = 0.6f;
    float duck = 1.0f;     // current ducking gain
    float snapshot = 1.0f; // current snapshot volume
    float lowpass = 0.0f;  // current snapshot lowpass
    bool busy = false;     // something sounds on it this frame (ducking trigger)
    float heard = 0.0f;    // FxNode::loudest of this update (follower)
};

struct SnapshotState {
    SnapshotDef def;
    bool on = false;
    float weight = 0.0f; // of the fade
    float intensity = 1.0f, amount = 1.0f; // setSnapshotIntensity, and where it is on its way there
    std::vector<uint32_t> targets; // by def.sets: which of Impl::setTargets (kMissing: there is none)
    float strength() const { return weight * amount; }
};

// Something snapshots set on a bus
struct SetTarget {
    enum class Kind : uint8_t { Number, Effect, On, Send };
    Kind kind = Kind::Number;
    uint32_t bus = 0;
    const BusKey* number = nullptr;
    uint32_t index = 0; // of BusDef::effects or sends
    uint32_t key = 0;   // of effectKeys
    bool operator==(const SetTarget&) const = default;
};

// What a playing sound of an event with effects or sends goes through on its way to the bus. It stays a while after the sound (MixerSends.cpp)
struct Wire {
    std::unique_ptr<Chain> chain; // the Tap goes first
    Tap tap;
    std::vector<ma_node*> to;       // the bus, then the sends
    std::vector<EffectDef> effects; // what the chain was built of
    uint64_t round = 0;  // TapGate::rounds when it was cut or stopped
    double until = 0.0;  // a tail: it ends then at the latest
    bool cut = false;    // a tail that goes silent now
};

struct MusicTrack {
    std::string name;
    std::string bus;
    ma_sound stems[kMaxStems];
    float weights[kMaxStems] = {};
    uint32_t stemCount = 0;
    uint64_t start = 0;        // engine frame the track starts at
    uint64_t from = 0;         // frame of the stems it starts at (playMusicFrom)
    int64_t origin = 0;        // engine frame of beat 0 (start + offset - from: before 0 for a track that began in its middle)
    uint64_t end = UINT64_MAX; // engine frame it's silent after (stopping)
    float heard = 1.0f;        // as Voice::heard
    // For the listeners
    uint64_t until = UINT64_MAX; // engine frame another one takes over, or its fade out begins
    uint64_t noticed = 0;        // beats and markers before this frame are told
    bool told = false, over = false; // its start, its end
    bool goesOn = false;         // restartMusic: another one plays on in its place, and it has no end
};

struct Clip {
    std::string file;
    bool decoded = false;
    uint64_t bytes = 0; // decoded
    int64_t length = -1; // frames at the engine's rate, -1: not asked yet (Impl::clipFrames)
    ma_sound source; // pre-decoded source (copied to play, only when decoded)
};

constexpr const char* kAuditionEvent = "\x01" "audition"; // Mixer::playFile

// What was picked before, for the next pick of an event or group
struct History {
    uint32_t last = kMissing;
    std::vector<uint32_t> recent; // the last ones, newest at the end (avoid over 1)
    std::vector<uint32_t> bag;    // shuffle: what hasn't played yet
    uint32_t bagOf = 0;           // out of how many the bag was filled
};

struct EventInfo {
    EventDef def;
    std::vector<uint32_t> clips; // m->clips indices (kMissing for missing clips)
    uint32_t bus = 0;
    std::vector<uint32_t> sendTo; // buses of def.sends
    double lastPlay = -1e9;
    History history;
    std::unique_ptr<Program> program; // only with parameters, modulators, curves or parts
    std::vector<History> groups; // with a program: of each holder ([0] is unused, the event has `history`)
    double length = -1.0; // of its timeline, seconds; -1: not worked out yet
    bool warned = false; // played while its bank wasn't loaded
};

// A parameter the game set: on a sound, a waiting line, or for all sounds. A state is looked up in the event that uses it
struct GivenParam {
    std::string name;
    float value = 0.0f;
    std::string state;
};

struct Layer {
    ma_sound sound;
    LowpassNode lpf;
    bool sound_ = false;
    bool lpf_ = false;
    float cutoff = 0.0f; // the lowpass currently applied (not rebuilt if the same)
};

// One clip that a sound with a Program plays
struct PartVoice {
    Layer layer;
    Slice slice;
    ClipCut cut;       // how the slice was opened
    bool cutFades = false; // Impl::fadeCuts: a short fade ends at its cut
    bool whole = false;    // it needs none: its loop comes out whole there, and what follows is its beginning
    uint32_t pick = 0; // which of Instance::picks
};

// The clock of a sound whose event has a timeline (Timeline.cpp). Second s of the round that plays is engine frame origin + s * rate
struct Timeline {
    bool placed = false;  // the frames below are known (from its first update on)
    double rate = 48000.0;
    double length = 0.0, loopStart = 0.0; // seconds
    int64_t begin = 0;    // engine frame all of it begins at: its start part, or the body
    int64_t origin = 0;
    int64_t endAt = 0;    // its end part
    int64_t round = 0;    // which one plays, 0 = the first
    int64_t picked = 0;   // the last one whose clips are picked
    bool bodyLater = false; // the first round is picked when the start part is nearly over
    bool ending = false;  // stop() came and the end part plays
    bool noBody = false;  // stop() came during the start part
    bool unborn = false;  // and the body hadn't begun
    double stoppedAt = 0.0; // seconds, when it came
    bool heard = false, failed = false; // a clip was opened, one couldn't be
    bool over = false;
    int64_t frame(double seconds) const { return std::llround(std::clamp(seconds, -1e7, 1e7) * rate); } // no file means more, and nothing overflows
    int64_t span() const { return std::max(frame(length) - frame(loopStart), frame(0.02)); } // from one round to the next
};

// Where in the timeline an engine frame is
double headSeconds(const Timeline& t, bool loop, int64_t frame);

// What a playing sound of an event with a Program has besides its Voice
struct Instance {
    struct Pick { // a clip chosen for this play. It stays chosen while the sound is virtual
        uint32_t holder = 0, child = 0;
        bool loop = false;
        bool again = false;  // its loop came round: its fade in is over
        double cursor = 0.0; // where to open it (seconds of the clip, from where it is cut)
        float volumeRandom = 1.0f, pitchRandom = 1.0f; // of the clip and all it is in, for this play
        // of this update: what the curves, the parts it is in and their blends make of it
        float gain = 1.0f, reach = 1.0f, pitch = 1.0f, lowpass = 0.0f;
        float inner = 1.0f; // gain without the curves on the volume of the event
        // With a timeline
        Part part = Part::Body;
        uint32_t track = 0;  // its number in EventDef::nodes + 1
        int64_t round = 0;   // Timeline::round it belongs to
        double at = 0.0;     // seconds after its round (start and end parts: after they) begin
        double into = 0.0;   // seconds of the clip it starts at (a loop that began before Timeline::loopStart)
        double length = 0.0; // of the clip, as it is cut (seconds)
        int64_t start = 0, end = kForever; // engine frames. end: only where it is cut
        int64_t counted = 0; // the engine frame `cursor` is of
        double speed = 1.0;  // since then
        bool open = false;   // it has a PartVoice
        bool done = false;   // played, or never will. It stays for a seek until its round is over
    };
    Motion motion;
    std::vector<Pick> picks;
    std::unique_ptr<Timeline> timeline; // while one plays
    std::vector<std::unique_ptr<PartVoice>> parts; // the first `mixed` are open. miniaudio needs them to stay where they are
    size_t mixed = 0;
    bool unmatched = false; // a switch had nothing for the value, or a part missed its chance
    bool missed = false;    // it was the chance
    bool missing = false;   // a clip isn't there
};

struct Voice {
    uint32_t generation = 1;
    bool used = false;
    bool pending = true; // waiting for the update() after play()
    bool real = false;   // being mixed
    std::string eventName;
    uint32_t event = 0;
    bool spatial = false;
    Vec3 position;
    Vec3 offset; // scatter: from there to where it sounds
    std::vector<GivenParam> params;
    float strength = 0.0f; // strength for same-frame grouping (curve parameter, volume if none)
    float volumeScale = 1.0f, pitchScale = 1.0f;
    uint32_t clip = 0; // clip chosen by random/switch (all for blend)
    Layer layers[kMaxLayers];
    uint32_t layerCount = 0;
    double startTime = 0.0;
    double virtualCursor = 0.0; // playback position counted by a virtual voice (seconds)
    double fadeStart = 0.0, fadeEnd = 0.0;
    bool fading = false;
    float audibility = 0.0f;
    float distance = 0.0f;
    float occlusion = 0.0f, occlusionTarget = 0.0f;
    uint64_t startAt = 0; // stinger, delay: engine frame to start at (0 = right away)
    bool waiting = false; // repeating event between two clips
    double nextAt = 0.0;  // when the next one plays
    bool paused = false;
    uint64_t pausedAt = 0; // engine frame
    double from = 0.0;     // point of the clip it starts at (seek before it is mixed), seconds
    Vec3 lastPosition, velocity; // m/s, eased (Doppler)
    std::unique_ptr<Instance> live; // the event has a Program
    float heard = 1.0f; // 0 while Mixer::setAudition silences it. It doesn't count as less audible
    bool onlySends = false; // another bus is soloed: only what goes there is heard of it
    float hdr = 1.0f;   // gain by the HDR of its bus
    bool begun = false; // its Started is told, or came before anybody listened. Right while somebody does
    MarkClock marks;
    std::unique_ptr<Wire> wire; // while it is mixed, only with effects or sends. The gain of the whole sound is on it then, not on the layers
};

// A dialogue line that waits for its turn
struct Line {
    std::string event;
    bool spatial = false;
    Vec3 position;
    std::vector<GivenParam> params;
    uint32_t priority = 0;
    double asked = 0.0;
};

inline float lerpf(float a, float b, float t) { return a + (b - a) * t; }

inline Vec3 placeOf(const Voice& v) { return {v.position.x + v.offset.x, v.position.y + v.offset.y, v.position.z + v.offset.z}; }

inline float distanceOf(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

// Speed of something that moved from `last` to `position`, eased over 50 ms
void follow(Vec3& velocity, Vec3& last, Vec3 position, double dt);

// Every open layer of a voice
template <class V, class Each>
void eachLayer(V& v, Each&& each) {
    if (v.live)
        for (size_t i = 0; i < v.live->mixed; ++i) each(v.live->parts[i]->layer);
    else
        for (uint32_t i = 0; i < v.layerCount; ++i) each(v.layers[i]);
}

// Every clip of an event
template <class Each>
void eachClip(const EventInfo& e, Each&& each) {
    for (const uint32_t c : e.clips)
        if (c != kMissing) each(c);
    if (e.program)
        for (const uint32_t c : e.program->clips) each(c);
}

inline bool together(Container c) { return c == Container::Blend || c == Container::Layer; } // all its clips play

inline bool repeats(const EventDef& d) { return !d.loop && (d.repeatMin > 0.0f || d.repeatMax > 0.0f); }

// A mono float PCM stream played through a miniaudio data source (voice chat): one writer (game thread), one reader (audio thread)
struct PcmStream {
    ma_data_source_base base;
    ma_sound sound;
    bool soundOk = false;
    uint32_t rate = 48000;
    uint32_t id = 0;
    uint32_t bus = 0;
    float heard = 1.0f; // as Voice::heard
    static constexpr uint32_t kRing = 1u << 16;
    std::vector<float> ring = std::vector<float>(kRing, 0.0f);
    std::atomic<uint64_t> write{0};
    std::atomic<uint64_t> readPos{0};
};

struct Mixer::Impl {
    std::vector<std::unique_ptr<PcmStream>> streams;
    uint32_t nextStream = 1;
    ma_engine engine;
    ReaderVfs vfs;
    bool ready = false;
    bool muted = false;
    Desc desc;
    std::vector<std::unique_ptr<Bus>> buses; // [0] = master
    std::vector<std::unique_ptr<Clip>> clips;
    std::unordered_map<std::string, uint32_t> clipOf; // file → clips
    std::unordered_map<std::string, KnownFile> files; // openable()
    std::vector<StreamedFile> streamed;
    std::vector<EventInfo> events;
    std::unique_ptr<Voice[]> voices;
    uint32_t firstGeneration = 1; // of the voices of the next init(): a handle never points to a sound of a later one
    std::vector<GivenParam> globals;
    std::vector<std::string> told; // warnings that are logged once
    std::deque<CullInfo> culls;
    uint64_t cullCount = 0;
    Stats stats;
    Random rng;
    double time = 0.0;
    std::vector<Subtitle> subtitles;
    Vec3 listener, listenerForward{0.0f, 0.0f, 1.0f};
    std::vector<SnapshotState> snapshots;
    std::vector<SetTarget> setTargets; // each thing once
    bool setsWritten = false; // a snapshot moved some of them
    bool snapshotsGiven = false;
    std::string output; // Mixer::setOutput
    TapGate gate;
    std::vector<std::unique_ptr<Wire>> tails, resting; // still ringing, and ready to be used again
    std::vector<std::pair<uint64_t, std::unique_ptr<Chain>>> retired; // chains of buses, and the round they were taken away in
    std::unordered_map<std::string, std::shared_ptr<const Impulse>> impulses; // by file. Null: it can't be read
    bool hdrOn = false; // a bus has a window
    bool hdrMoved = false; // it was on: there are tops
    std::vector<MusicDef> music;
    std::vector<std::unique_ptr<MusicTrack>> tracks; // in start order (the last one not stopping is the current track)
    ReverbParams reverbFrom, reverbNow, reverbTarget;
    float reverbElapsed = 0.0f, reverbSeconds = 0.0f;
    std::vector<std::string> loadedBanks;
    uint64_t clipBytes = 0;
    bool overBudget = false;
    Vec3 listenerLast, listenerVelocity;
    bool listenerPlaced = false;
    std::vector<Line> lines; // waiting, in the order they were asked for
    Handle line;             // the one playing
    uint32_t linePriority = 0;
    bool lineStarted = false; // its subtitle doesn't have the line's length yet
    double lineFree = 0.0;    // the next one may start
    std::unordered_set<std::string> muteEvents, soloEvents, muteBuses, soloBuses; // Mixer::setAudition
    bool auditioning = false; // there are some, or a sound still comes back
    std::unique_ptr<SpectrumTap> tap; // from the first setSpectrum on
    uint32_t noticeMask = 0; // noticeBit of what anybody listens to
    std::vector<std::unique_ptr<Ear>> ears; // in the order they were added
    uint32_t nextEar = 1;
    std::vector<Noticed> noticed; // for the end of the next update
    uint64_t noticeCount = 0;
    uint64_t updates = 0;
    bool telling = false; // listeners are being called

    void log(LogLevel level, const std::string& text) const;
    void tell(std::string text); // a warning, only the first time

    void cull(const std::string& event, const char* reason);

    // ---------------------------------------------------------------- Buses
    uint32_t bus(std::string_view name);
    void applyBusVolume(Bus& b) { ma_sound_group_set_volume(&b.group, b.volume * b.mix * b.duck * b.snapshot * b.audition); }
    void setBuses(const std::vector<BusDef>& given);
    void applyNumbers(Bus& b); // Bus::now to its effects
    void setEffects(Bus& b, const std::vector<EffectDef>& effects); // before Bus::def takes them
    void route(const std::vector<uint32_t>& parents, const std::vector<uint32_t>& order); // attaches the buses to their parents and sends

    // ---------------------------------------------------------------- Sends and effects of a sound (MixerSends.cpp)
    ChainNeeds needs(const Bus* own); // own: the bus the chain is on
    std::shared_ptr<const Impulse> impulse(const std::string& file);
    void freeImpulses(); // those no definition uses
    void reloadImpulse(const std::string& file);
    void openWire(Voice& v); // if its event asks for one
    void turnWire(Voice& v); // gains and curves of this update
    void dropWire(std::unique_ptr<Wire> wire); // no sound goes in any more: what is in it rings on
    void rest(std::unique_ptr<Wire> wire);
    void rewire(Voice& v, bool anew); // the event was redefined, or (anew) its impulse is another
    void cutTail(Wire& w);
    void runTails();
    ma_node* wayOut(const Voice& v) const { return v.wire ? static_cast<ma_node*>(&v.wire->tap.base) : &buses[events[v.event].bus]->group; }

    // ---------------------------------------------------------------- Events/clips
    uint32_t clip(const std::string& file, bool stream);
    // Disk files bigger than Desc::maxFileBytes are refused (files from a pack are checked when they are read)
    bool tooBig(const std::string& path);
    bool inWhole() const { return desc.readFile || desc.streamFromMemory; } // files are read whole, also for streams
    bool readWhole(const std::string& path, std::vector<uint8_t>& out) const; // any thread. false: missing, or bigger than Desc::maxFileBytes
    // In the very way the resource manager does. miniaudio's other ways to open an OGG take one that ends just after its headers, and this one doesn't
    bool opens(const std::string& path);
    // Whether a decoder can open the file as it is now. Every file is asked before miniaudio's resource manager sees it: opening one it can't read
    // leaves it writing to freed memory (0.11.25). A file is tried again when its stamp changed
    bool openable(const std::string& path);
    int64_t clipFrames(uint32_t clip); // its length at the engine's rate, 0 = it can't be read
    // Sound effects are decoded into memory when definitions are received (no disk reads at playback)
    void decode(Clip& c);

    // ---------------------------------------------------------------- Banks
    bool bankLoaded(std::string_view name) const { return name.empty() || std::find(loadedBanks.begin(), loadedBanks.end(), name) != loadedBanks.end(); }
    bool inMemory(const EventDef& d) const { return !d.stream && bankLoaded(d.bank); }
    // Frees decoded clips no loaded event uses. Playing sounds hold their own reference to the data
    void freeUnused();
    void loadBank(std::string_view name);
    void setEvents(std::vector<EventDef> defs);
    void give(Voice* v, std::string_view name, float value); // v null: for all sounds
    void giveState(Voice* v, std::string_view name, std::string_view state);
    // Defines (or redefines) the hidden audition event for one file and stops what it was playing
    void setAudition(const std::string& file, float volume, bool loop);
    const EventInfo* find(std::string_view name) const;

    // ---------------------------------------------------------------- Voices
    float param(const Voice& v, const std::string& name, float fallback) const;
    // 0..1 position of a curve parameter
    float curveT(const Voice& v, const EventDef& d) const;
    // Lowpass of a voice: parameter curve and occlusion (the lower one). Nearly open when neither applies
    float cutoffOf(const Voice& v, const EventDef& d, float t, float curves = 0.0f) const; // curves: another lowpass (Hz, 0 = none)
    float occlusionGain(const Voice& v, const EventDef& d) const { return v.spatial ? lerpf(1.0f, d.occlusionVolume, v.occlusion) : 1.0f; }
    void unrealize(Voice& v);
    void release(Voice& v);
    // Moves a layer to a point of its clip (seconds): a loop wraps around, a sound that plays once ends
    void place(Layer& l, double seconds, bool loop);
    void pause(Voice& v, bool on);
    void seek(Voice& v, double seconds);
    Playhead playhead(const Voice& v) const;
    bool realize(Voice& v, double cursor);
    // Opens a clip on a layer, silent until it is started: through a lowpass if needed, and through the slice of a part if given
    bool openLayer(Layer& l, const Voice& v, uint32_t clip, bool lowpass, float cutoff, bool loop, double cursor, PartVoice* part = nullptr,
                   bool again = false);
    void closeLayer(Layer& l);
    void setLayer(Layer& l, const Voice& v, float volume, float pitch, float cutoff);
    // Puts parameters/position/fades into the real voice
    void apply(Voice& v);
    float wideGain(const Voice& v) const; // of a sound with a Wire: what turns all of it
    float estimate(Voice& v) const; // volume × distance attenuation (virtual voice/limit decisions)
    bool finished(const Voice& v) const;
    void keepPlace(Voice& v); // before it goes virtual: where its clips are
    void start(Voice& v, bool sounds = true); // false: a repeating event whose first chance missed
    // The clip and the random volume and pitch of one play (a repeating event picks again each time)
    void pick(Voice& v);
    // Whether it sounds this time (chance 1: nothing is drawn)
    bool lucky(float chance) { return chance >= 1.0f || rng.range(0.0f, 1.0f) < chance; }
    // The next of n (over 1) of a random or shuffle container
    uint32_t next(Container c, uint32_t avoid, const std::vector<float>& weights, uint32_t n, History& h);
    void scatter(Voice& v);
    // One of n by weight. The last one isn't picked again unless it's the only one with a weight
    uint32_t weighted(const std::vector<float>& weights, uint32_t n, uint32_t last);
    // A repeating event waits for its next clip
    void rest(Voice& v);
    Handle handleOf(uint32_t index) const { return {index, voices[index].generation}; }
    Voice* voiceOf(Handle h) const;
    Handle request(std::string_view name, bool spatial, Vec3 position, std::initializer_list<Param> params);
    Handle request(std::string_view name, bool spatial, Vec3 position, const Param* params, size_t count);
    void stop(Handle h, float fadeSeconds);
    // Requests waiting to start: per-event cooldown, concurrency limit (what to cut on overflow), same-frame grouping (loudest first)
    void startPending();
    // Picking voices to actually mix: priority × audibility. Other loops become virtual (only the playback position is counted), short sounds are cut
    void manageVoices(double dt);

    // ---------------------------------------------------------------- Sounds of events with a Program (MixerParts.cpp)
    float paramTarget(const Voice& v, const ParamDef& p) const; // what the parameter moves to
    void begin(Voice& v);
    // keep: the play goes on after its event was redefined, with the same clip if it still can
    void pickParts(Voice& v, bool keep = false);
    struct Path { // what a pick gets from the parts it is in
        float volume = 1.0f, pitch = 1.0f;
        double at = 0.0;
        uint32_t track = 0;
        Part part = Part::Body;
        int64_t round = 0;
        double from = 0.0, until = 0.0; // seconds of the timeline that play (until 0: all)
        bool keep = false;
    };
    void choose(Voice& v, uint32_t holder, const Path& path);
    // Moves parameters and modulators by dt and works out what the curves and parts make of them
    void advance(Voice& v, double dt);
    float holderValue(const Voice& v, const Program::Holder& h, float fallback) const;
    void weigh(Voice& v); // of the picks: gain, pitch, lowpass
    float pitchOf(const Voice& v, const EventDef& d) const { return d.pitch * v.pitchScale * lerpf(d.pitchAtMin, d.pitchAtMax, curveT(v, d)); }
    void openParts(Voice& v);
    bool openPart(Voice& v, PartVoice& part);
    bool filtered(const Voice& v, const Instance::Pick& p) const; // it needs a lowpass
    // How the clip is cut and faded
    ClipCut cutOf(const EventDef& d, const Program& p, const Instance::Pick& pick) const;
    void turn(const EventInfo& e, Instance::Pick& p); // counts the cursor of a loop from its last time round, before its length changes
    // After setEvents: `was` is the voice's old event, v.event the new one
    void rebind(Voice& v, const EventInfo& was);
    bool loops(const Voice& v) const; // goes on until it is stopped
    const ClipRef& clipRef(const EventDef& d, const Program& p, const Instance::Pick& pick) const;
    void values(const Voice& v, std::vector<ValueInfo>& out) const;
    void parts(const Voice& v, std::vector<PartInfo>& out) const;
    void listenToBuses(); // takes the levels followers read
    void followBuses();   // turns the metering on for buses a modulator follows

    // ---------------------------------------------------------------- Timelines (Timeline.cpp)
    double timelineSeconds(EventInfo& e); // seconds: EventDef::length, or where its last part ends at the pitches the event and its parts have
    double playedOf(const EventInfo& e, const Instance::Pick& p); // seconds of its clip, as it is cut
    int64_t margin(); // frames ahead that sounds are opened which have to begin together
    void pickBody(Voice& v, int64_t round, bool keep);
    void pickRound(Voice& v, int64_t round, bool keep = false); // round 0: also the start part
    void placeTimeline(Voice& v);
    void placePick(const Timeline& t, Instance::Pick& p) const; // its frames
    void setCuts(const Voice& v); // the ends of looping clips
    void count(Voice& v, int64_t frame); // moves the cursors of what plays
    void runTimeline(Voice& v);
    void openDue(Voice& v); // opens what plays, or will soon
    void schedule(Voice& v, PartVoice& part); // start, fade in and cut of an open clip
    void fadeCuts(Voice& v);
    void dropDone(Voice& v);
    void seekTimeline(Voice& v, double seconds);
    void resumeTimeline(Voice& v, int64_t frames);
    bool endTimeline(Voice& v); // stop(): its end part begins. false: it has none
    void keepTimeline(Voice& v); // its event was redefined
    Playhead timelineHead(const Voice& v) const;

    // ---------------------------------------------------------------- Listeners (MixerNotices.cpp)
    bool wants(NoticeKind k) const { return (noticeMask & noticeBit(k)) != 0; }
    void notify(Notice notice); // nothing if nobody listens. It only goes into the queue
    uint32_t listen(Ear ear);
    void hear();
    void dropEars();
    void tellListeners();
    // Tells the end of a voice and releases it. look: what came before that is told too, which needs its event
    void endVoice(Voice& v, EndReason why, bool look = true);
    // Of one the mixer takes: a voice that is new in this update was never heard
    static EndReason taken(const Voice& v) { return v.real || v.begun ? EndReason::Cut : EndReason::Dropped; }
    Notice noticeOf(const Voice& v, NoticeKind kind, uint64_t frame) const;
    void watchVoices(); // notices what they did up to now: once per update, and before something changes
    void watch(Voice& v, uint64_t now);
    void begun(Voice& v, uint64_t now);
    void watchTimeline(Voice& v, uint64_t now);
    void watchClip(Voice& v, uint64_t now);
    void moveMarks(Voice& v);
    void tellMarker(const Voice& v, const MarkerDef& marker, uint64_t frame);
    void tellSkipped(const char* kind, const std::string& name);
    uint64_t trackEnd(const MusicTrack& t) const; // engine frame, of one that doesn't loop
    void watchMusic();
    void tellBeats(const MusicTrack& t, const MusicDef& d, uint64_t from, uint64_t to);
    void tellMusicMarkers(const MusicTrack& t, const MusicDef& d, uint64_t from, uint64_t to);

    // ---------------------------------------------------------------- Dialogue lines
    void say(std::string_view name, bool spatial, Vec3 position, std::initializer_list<Param> params);
    // The waiting line that plays next: the highest priority, then the first asked for
    size_t nextLine() const;
    // Stops a line; its subtitle goes with it
    void stopLine(float fadeSeconds);
    void updateLines();
    // The subtitle of a line that just started lasts as long as the line
    void timeLineSubtitle();

    // ---------------------------------------------------------------- Mix: snapshots, ducking, reverb
    void updateMix(double dt);
    void writeSends(Bus& b); // their amounts, and what solo leaves of them
    void setSnapshots(std::vector<SnapshotDef> defs);
    void chooseOutput(); // turns the preset called `output` on, the others off
    void findTargets(); // after snapshots or buses changed
    void writeSets();
    void setTarget(const SetTarget& target, float value);
    void setEffect(std::string_view bus, std::string_view effect, std::string_view key, float value);
    void dropHdr(); // when no window is left
    void moveHdr(const std::vector<uint32_t>& active, double dt); // Hdr.cpp

    // ---------------------------------------------------------------- For tools (MixerTools.cpp)
    bool silences() const { return !muteEvents.empty() || !soloEvents.empty() || !muteBuses.empty() || !soloBuses.empty(); }
    bool soloing() const { return !soloEvents.empty() || !soloBuses.empty(); }
    bool sendsOnly(const EventInfo& e) const { // solo is on, and only the sends of this event can lead to it
        return soloing() && !buses[e.bus]->under && !soloEvents.contains(e.def.name) && e.def.name != kAuditionEvent;
    }
    void findWays(); // of the buses, after the routing, the events or setAudition changed
    bool heard(const EventInfo* event, uint32_t bus) const; // by setAudition. event null: music or a stream
    void audition(double dt); // eases Voice::heard and the others
    bool reload(const std::string& file);
    bool letGo(Voice& v, uint32_t clip); // closes a voice that plays the clip and keeps its place. false: it isn't to be opened again
    void restartMusic(const std::string& file, uint64_t length); // the tracks with this stem, whose new length that is

    // ---------------------------------------------------------------- Music
    uint64_t engineFrame() const { return ma_engine_get_time_in_pcm_frames(&engine); }
    uint64_t lookahead() const { return static_cast<uint64_t>(kLookahead * ma_engine_get_sample_rate(&engine)); }
    uint64_t frames(float seconds) const { return static_cast<uint64_t>(std::max(seconds, 0.0f) * ma_engine_get_sample_rate(&engine)); }
    const MusicDef* findMusic(std::string_view name) const;
    MusicTrack* current() const; // the last track not stopping
    double beatFrames(const MusicDef& d) const { return 60.0 / std::max(d.bpm, 1.0f) * ma_engine_get_sample_rate(&engine); }
    // Next beat/bar of a track after now (+ lookahead)
    uint64_t boundary(const MusicTrack& t, Quantize at) const;
    float stemWeight(const MusicDef& d, uint32_t stem, uint32_t count) const;
    void stopTrack(MusicTrack& t, uint64_t at, uint64_t fade);
    void freeTrack(MusicTrack& t);
    bool startTrack(const MusicDef& d, uint64_t at, uint64_t from = 0, bool fades = true); // false: no stem of it could be opened
    void playMusic(std::string_view name, const Quantize* at);
    void playMusicFrom(std::string_view name, double seconds);
    // Position in the stems of a track that plays, from the frames it has played (a stream's own cursor runs ahead of what is heard)
    double musicSeconds(const MusicTrack& t, const MusicDef& d, uint64_t length) const;
    // Frame of the stems after `at` frames from their beginning: a loop has gone round
    uint64_t musicFrame(const MusicDef& d, uint64_t at, uint64_t length) const;
    void stopMusic(float fadeSeconds);
    void updateMusic(double dt);
};

} // namespace mkaudio
