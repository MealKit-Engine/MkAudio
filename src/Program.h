#pragma once

// What an event with parameters, modulators, curves or parts is made into when it is defined: names looked up, children in lists. An event without them
// has no Program and plays on its own, older path. Motion is what one playing sound of it changes from update to update.
// Both know nothing of miniaudio: MixerParts.cpp plays them
#include "mkaudio/Mixer.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace mkaudio {

constexpr uint32_t kMissing = 0xFFFFFFFFu; // no clip, no parameter, no bus
constexpr uint32_t kEffectSlots = kEffectValues + 1;
constexpr uint32_t kMaxParts = 32;         // clips one sound plays together

struct Program {
    // Something a holder picks: one of its plain clips, or a clip or group inside it
    struct Child {
        uint32_t holder = 0; // its own (0: a plain clip)
        uint32_t clip = kMissing; // the mixer's clip; kMissing also for a group
        uint32_t ref = 0; // plain clip: its number in the event's or group's list
        const SynthDef* synth = nullptr; // a sound without a file: clip is kMissing then
        const ClipRef* event = nullptr; // an event that starts in its place
        bool group = false;
        bool hasWhen = false;
        float when = 0.0f; // switch, blend (NaN: a state nobody knows, never picked)
        float below = 0.0f, above = 0.0f; // blend: where the neighbours are full (itself: no neighbour)
    };
    // The event (0) and each of its parts (its number in EventDef::nodes + 1). After them come three that aren't in the file: what is right in the
    // event but beside its own container, all of it playing together
    struct Holder {
        uint32_t parent = 0, slot = 0; // which child of which holder it is
        Container container = Container::Random;
        std::vector<Child> children;
        std::vector<float> weights; // empty: all the same
        bool whens = false;         // a child has a `when`
        std::string param;          // switch, blend
        float min = 0.0f, max = 1.0f; // of that parameter
        bool lowpass = false; // a curve turns its lowpass
        bool loop = false;    // a clip that loops by itself
        double at = 0.0;      // seconds after what it is in begins (0 where NodeDef::at doesn't count)
        uint32_t avoid = 1;
        bool placed = false;  // it is in the event or in another holder (its place may still be nowhere: a group inside itself)
    };
    enum class Target : uint8_t { Volume, Pitch, Lowpass, Send, Effect, Flat, Spread, Synth };
    struct Curve {
        const CurveDef* def = nullptr;
        uint32_t from = 0; // EventDef::params, or modulators
        bool modulator = false;
        uint32_t holder = 0;
        Target target = Target::Volume;
        uint32_t index = 0; // of EventDef::sends, Motion::effects or Motion::synths
        float peak = 0.0f; // its highest value
        bool life = false; // an adsr on the event's volume
    };
    std::vector<Holder> holders;
    std::vector<Curve> curves;
    std::vector<uint32_t> buses; // by modulator: the bus a follower listens to
    std::vector<uint32_t> clips; // the mixer's clips of the parts (the event's own are in EventInfo)
    uint32_t tracks = 0, starts = 0, ends = 0; // holders: tracks, start parts, end parts
    bool timeline = false; // hasTimeline
    bool rounds = false;   // comesRound
    uint32_t sends = 0, effects = 0, synths = 0; // sizes of the lists in Motion, 0 without a curve on one
    bool space = false;   // a curve on flat or spread
    float release = 0.0f; // the longest release of an adsr that turns the event's volume, seconds
};

bool needsProgram(const EventDef& d);
// d must stay where it is as long as the Program lives (EventInfo keeps both). own: the mixer's clips of d.clips
std::unique_ptr<Program> compile(const EventDef& d, const std::vector<uint32_t>& own, const std::function<uint32_t(const ClipRef&)>& clip,
                                 const std::function<uint32_t(const std::string&)>& bus);
uint32_t programsCompiled(); // since the start (a test: plain events make none)

// Part id → its number + 1; parameter or modulator name → its number (kMissing: none)
uint32_t partNamed(const EventDef& d, const std::string& id);
uint32_t paramNamed(const EventDef& d, const std::string& name);
// The value of a state. false: the parameter has no such state
bool stateValue(const ParamDef& p, std::string_view state, float& out);
// Which children play now: how full each of a blend's is at a value of its parameter
float blendWeight(const Program::Holder& h, uint32_t child, float value);
// The child of a switch for a value (kMissing: none)
uint32_t switchChild(const Program::Holder& h, float value);

// The moving values of one sound
struct Motion {
    struct Modulator {
        double age = 0.0;   // lfo: cycles. adsr: seconds since it started, or since its release
        float value = 0.0f; // 0..1
        float from = 0.0f;  // adsr: where its release began
        uint32_t seed = 0;  // random lfo
    };
    struct Gain { // what the curves of one holder make
        float volume = 1.0f, pitch = 1.0f, lowpass = 0.0f;
        float reach = 1.0f; // the volume with every modulator where it is loudest: whether the sound can be heard at all
    };
    std::vector<float> params;
    std::vector<Modulator> modulators;
    std::vector<Gain> gains; // by holder
    std::vector<float> sends;   // times the amount of each
    std::vector<float> effects; // kEffectSlots of each effect: its values, then `on`. NaN: no curve turns it
    std::vector<float> synths;  // kSynthValues of each part (its number in EventDef::nodes). NaN: no curve turns it
    float flat = 0.0f, spread = 0.0f; // the highest of the curves on them
    float life = 1.0f; // the event's volume by its adsr. Not in gains: an end part plays after them
    bool fresh = true;       // nothing moved yet
    bool released = false;   // stop() was called: adsr go down
};
// params must have moved already (Impl::advance). heard: the level of a bus (0..1+). dt 0 while the sound waits to begin
void moveModulators(Motion& m, const EventDef& d, const Program& p, const std::function<float(uint32_t bus)>& heard, double dt);
void applyCurves(Motion& m, const Program& p);
void releaseModulators(Motion& m);

} // namespace mkaudio
