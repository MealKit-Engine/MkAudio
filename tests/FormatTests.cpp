// The event file: format 2 stays what it was, format 3 (presets, parts of an event), bad files, and the checks of its structure
#include "Format2Golden.h"
#include "TestKit.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <random>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kGolden = std::string(MKAUDIO_TESTS_DIR) + "/golden/";

EventFile parsed(const std::string& text, std::vector<ParseMessage>* messages = nullptr) {
    EventFile f;
    CHECK(parseEvents(text, f, messages));
    return f;
}
EventFile clean(const std::string& text) { // reads without a message
    std::vector<ParseMessage> messages;
    EventFile f = parsed(text, &messages);
    CHECK(messages.empty());
    for (const ParseMessage& m : messages) std::printf("  line %u: %s\n", m.line, m.text.c_str());
    return f;
}
std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);) out.push_back(l);
    return out;
}
EventDef* eventNamed(EventFile& f, const char* name) {
    for (EventDef& e : f.events)
        if (e.name == name) return &e;
    CHECK(!"no such event");
    static EventDef none;
    return &none;
}
template <class T>
T* partNamed(std::vector<T>& parts, const std::string& name) {
    for (T& p : parts)
        if constexpr (std::is_same_v<T, NodeDef>) {
            if (p.id == name) return &p;
        } else if (p.name == name) {
            return &p;
        }
    CHECK(!"no such part");
    static T none;
    return &none;
}
bool contains(const std::string& text, const char* part) { return text.find(part) != std::string::npos; }
// The text of one block, header line included
std::string blockOf(const std::string& text, const std::string& header) {
    const size_t at = text.find("\n" + header + "\n");
    if (at == std::string::npos) return {};
    return text.substr(at + 1, text.find("\n\n", at + 1) - at);
}

// ---------------------------------------------------------------- Format 2
void testFormat2Unchanged() {
    const std::string text = readText(kGolden + "format2.events"); // as mkaudio 0.7.0 wrote it
    const EventFile f = clean(text);
    CHECK(eventsFormatOf(f) == 2 && writeEvents(f) == text);
    for (const char* key : {"clips", "weights", "container", "param", "paramMin", "paramMax", "volume", "volumeRandom", "pitch", "pitchRandom", "delay", "delayRandom",
                            "fadeIn", "fadeOut", "repeatMin", "repeatMax", "volumeAtMin", "volumeAtMax", "pitchAtMin", "pitchAtMax", "lowpassAtMin", "lowpassAtMax",
                            "spatial", "minDistance", "maxDistance", "falloff", "doppler", "bus", "loop", "stream", "bank", "priority", "maxInstances", "steal", "cooldown",
                            "subtitle", "subtitleSeconds", "lineWait", "occlusionVolume", "occlusionLowpass", "parent", "reverb", "duckBy", "duckVolume", "duckAttack",
                            "duckRelease", "limiter", "ceiling", "compressor", "sidechain", "highpass", "eqLow", "eqLowHz", "eqMid", "eqMidHz", "eqHigh", "eqHighHz",
                            "compThreshold", "compRatio", "compAttack", "compRelease", "compMakeup", "echoTime", "echoFeedback", "echoMix", "fade", "lowpass", "stems", "bpm",
                            "beatsPerBar", "offset", "transition", "crossfade", "stemParam", "stemFade", "loopStart", "loopEnd"})
        CHECK(contains(text, ("\n" + std::string(key) + " ").c_str()));

    // What 0.7 wrote for values that aren't in the file: a text that was emptied, weights that are all 1
    EventFile odd;
    odd.events.push_back(event("odd", "a.wav"));
    odd.events[0].bus.clear();
    odd.events[0].weights = {1.0f, 1.0f};
    odd.events[0].volume = 1.0000001f;
    CHECK(blockOf(writeEvents(odd), "event odd") == "event odd\nclips odd\nvolume 1\nspatial false\nbus \n");

    // Everything new makes it a 3
    const std::vector<std::function<void(EventFile&)>> added = {
        [](EventFile& g) { g.presets.emplace_back().name = "p"; },
        [](EventFile& g) { g.events[0].base = "gone"; },
        [](EventFile& g) { g.events[0].chance = 0.5f; },
        [](EventFile& g) { g.events[0].avoid = 2; },
        [](EventFile& g) { g.events[0].scatterMax = 3.0f; },
        [](EventFile& g) { g.events[0].length = 3.0f; },
        [](EventFile& g) { g.events[0].container = Container::Shuffle; },
        [](EventFile& g) { g.events[0].container = Container::Layer; },
        [](EventFile& g) { g.events[0].params.emplace_back().name = "rpm"; },
        [](EventFile& g) { g.events[0].markers.push_back({"m", 1.0f}); },
    };
    for (const auto& add : added) {
        EventFile g = f;
        add(g);
        const std::string written = writeEvents(g);
        CHECK(eventsFormatOf(g) == 3 && contains(written, "\n@format audio-events 3\n"));
        EventFile back = parsed(written);
        CHECK(writeEvents(back) == written);
    }
}

void testFormat2Sound() {
    writeFormat2Clips();
    std::vector<Envelope> now;
    renderFormat2(readText(kGolden + "format2.events"), &now);
    const std::string recorded = readText(kGolden + "format2.golden");
    size_t n = 0;
    for (size_t at = recorded.find("@format"); at != std::string::npos; ++n) {
        const size_t next = recorded.find("@format", at + 1);
        Envelope then;
        std::string error;
        CHECK(parseEnvelope(recorded.substr(at, next - at), then, error) && n < now.size());
        if (n >= now.size()) break;
        const GoldenDiff diff = compareEnvelopes(then, now[n], 0.1001f); // one step of the recorded decimal
        CHECK(then.event == now[n].event && diff.same);
        if (!diff.same) std::printf("  %s: %s\n", then.event.c_str(), diff.reason.c_str());
        at = next;
    }
    CHECK(n == now.size() && n == 9);
    CHECK(format2Picks() == "1301323102031230203210313032010302120123 1310121312321313101213102031012101030131 0120323123101021031203231201032020102312 "
                            "021210201020101210121210210121020");
    removeFormat2Clips();
}

// ---------------------------------------------------------------- Format 3
void testFormat3RoundTrip() {
    EventFile f = clean(readText(kGolden + "format3_example.events"));
    CHECK(f.presets.size() == 1 && f.events.size() == 4 && eventsFormatOf(f) == 3);
    const EventDef& step = *eventNamed(f, "step");
    CHECK(step.base == "footstep" && step.volumeRandom == 0.1f && step.maxDistance == 25.0f && step.chance == 0.95f && step.container == Container::Switch);
    CHECK(step.params.size() == 1 && step.params[0].states.size() == 3 && step.params[0].states[2].name == "metal" && step.params[0].states[2].value == 2.0f);
    CHECK(step.paramMin == 0.0f && step.paramMax == 2.0f); // the declared range is the event's
    CHECK(step.nodes.size() == 3 && step.nodes[0].kind == NodeKind::Group && step.nodes[0].container == Container::Shuffle && step.nodes[0].clips.size() == 3);
    CHECK(step.nodes[1].avoid == 2 && step.nodes[1].when == "wood" && step.nodes[2].kind == NodeKind::Clip && step.nodes[2].clip.name == "sounds/step_metal.wav" && step.nodes[2].volume == 0.8f);
    EventDef& car = *eventNamed(f, "car");
    CHECK(partNamed(car.params, "rpm")->speed == 4000.0f && partNamed(car.params, "far")->source == ParamSource::Distance);
    CHECK(car.modulators.size() == 1 && car.modulators[0].kind == ModulatorKind::Lfo && car.modulators[0].rate == 6.0f);
    CHECK(car.curves.size() == 3 && car.curves[0].points.size() == 3 && car.curves[0].points[1].shape == CurveShape::Smooth && car.curves[2].target == "engine.volume");
    CHECK(partNamed(car.nodes, "ignition")->part == Part::Start && partNamed(car.nodes, "off")->part == Part::End && partNamed(car.nodes, "high")->when == "6000");
    EventDef& explosion = *eventNamed(f, "explosion");
    CHECK(explosion.length == 3.0f && explosion.nodes[0].kind == NodeKind::Track && partNamed(explosion.nodes, "rocks")->at == 0.35f && partNamed(explosion.nodes, "boom")->to == 1.2f);
    CHECK(eventNamed(f, "birds")->scatterMax == 20.0f);

    const std::string written = writeEvents(f);
    CHECK(clean(written).events.size() == 4 && writeEvents(clean(written)) == written);
    CHECK(written.find("preset footstep") < written.find("event step"));

    // One setting changed is one line changed
    partNamed(eventNamed(f, "step")->nodes, "wood")->avoid = 3;
    const std::vector<std::string> before = linesOf(written), after = linesOf(writeEvents(f));
    size_t changed = 0;
    CHECK(before.size() == after.size());
    for (size_t i = 0; i < std::min(before.size(), after.size()); ++i) changed += before[i] != after[i];
    CHECK(changed == 1);

    // Every key of every part, in the order it is written; times read back exactly; a path with spaces
    const char* all = "event all\nparameter p\np.min -1\np.max 3\np.default 0.5\np.speed 2\np.source angle\np.state low 0\np.state high 2.5\n"
                      "modulator wave lfo\nwave.rate 2\nwave.shape saw\nwave.phase 0.25\nmodulator life adsr\nlife.attack 0.1\nlife.decay 0.2\nlife.sustain 0.5\nlife.release 0.3\n"
                      "modulator ear follower\near.bus music\near.min -30\near.max -6\near.attack 0.05\near.release 0.4\n"
                      "curve p volume 0:0:hold 1:0.5:smooth 2:1:in 3:0.3:out 4:0.2:exp 5:0.1\n"
                      "track lane\nlane.volume 0.5\nlane.volumeRandom 0.1\nlane.pitch 1.1\nlane.pitchRandom 0.2\n"
                      "group g blend\ng.in lane\ng.clips a.wav b.wav\ng.weights 1 2\ng.param p\ng.avoid 0\ng.at 1.2345678\ng.when low\ng.weight 2\ng.chance 0.5\n"
                      "clip c my sounds/a b.wav\nc.in g\nc.when 0.1\nc.volume 0.9\nc.volumeRandom 0.2\nc.pitch 0.8\nc.pitchRandom 0.1\nc.from 0.1\nc.to 0.7\nc.fadeIn 0.01\nc.fadeOut 0.02\nc.loop true\n"
                      "clip intro i.wav\nintro.part start\nmarker beat 0.33333334\n";
    EventFile g = clean("@format audio-events 3\n\n" + std::string(all));
    CHECK(blockOf(writeEvents(g), "event all") == all);
    CHECK(g.events[0].nodes[1].at == 1.2345678f && g.events[0].markers[0].at == 0.33333334f && g.events[0].nodes[2].clip.name == "my sounds/a b.wav");
    const EventFile defaults = clean("event d\nparameter p\nmodulator f follower\nmodulator a adsr\n");
    CHECK(!defaults.events[0].params[0].hasInitial && defaults.events[0].modulators[0].release == 0.2f && defaults.events[0].modulators[1].release == 0.0f);
    const EventFile counted = clean("event d\nparameter p\np.state a\np.state b\np.state c 7\np.state d\n"); // a state without a value: one more
    const std::vector<ParamState>& s = counted.events[0].params[0].states;
    CHECK(s.size() == 4 && s[0].value == 0.0f && s[1].value == 1.0f && s[3].value == 8.0f);

    // An older reader (it knows version 2) takes the plain keys only: every new line is a word it doesn't know, never a plain key
    for (const std::string& l : linesOf(blockOf(written, "event car"))) {
        const std::string key = l.substr(0, l.find(' '));
        CHECK(key == "event" || key == "maxDistance" || key == "loop" || key == "fadeOut" || key.find('.') != std::string::npos || key == "parameter" || key == "modulator" ||
              key == "curve" || key == "group" || key == "clip");
    }
}

void testPresets() {
    const std::string text = "@format audio-events 3\n\n"
                             "preset loud\nbase common\nvolume 1.5\n\n" // made from one further down
                             "preset common\nclips a.wav b.wav\nweights 1 2\nvolume 0.5\nloop true\nbank level\nchance 0.7\nparameter p\np.max 4\np.default 2\ncurve p volume 0:0 4:1\n"
                             "clip x x.wav\nx.volume 0.5\nclip y y.wav\n\n"
                             "event keeps\nbase common\n\n"
                             "event other\nbase loud\nclips\nweights\nloop false\nbank\np.max 8\np.default\nnone curves\nx.volume 1\ny.at 0.5\n\n"
                             "event own\nbase common\nvolume 0.8\ncurve p pitch 0:1 4:2\nclip z z.wav\nmarker m 1\n";
    EventFile f = clean(text);
    CHECK(f.presets[0].volume == 1.5f && f.presets[0].loop && f.presets[0].clips.size() == 2 && f.presets[0].nodes.size() == 2);
    CHECK(f.events[0].volume == 0.5f && f.events[0].bank == "level" && f.events[0].weights.size() == 2 && f.events[0].curves.size() == 1 && f.events[0].params[0].max == 4.0f);
    const EventDef& other = f.events[1];
    CHECK(other.volume == 1.5f && !other.loop && other.clips.empty() && other.weights.empty() && other.bank.empty() && other.chance == 0.7f);
    CHECK(other.params[0].max == 8.0f && !other.params[0].hasInitial && other.curves.empty() && other.nodes.size() == 2 && other.nodes[0].volume == 1.0f && other.nodes[1].at == 0.5f);
    const EventDef& own = f.events[2];
    CHECK(own.curves.size() == 1 && own.curves[0].target == "pitch" && own.nodes.size() == 1 && own.nodes[0].id == "z" && own.params.size() == 1 && own.markers.size() == 1);
    CHECK(writeEvents(f).substr(writeEvents(f).find("@format")) == text); // only what differs is written

    // A value set to the preset's is no longer an override; a changed list of parts is written whole
    f.events[1].volume = 0.25f;
    f.events[1].loop = true;
    f.events[1].nodes.pop_back();
    CHECK(blockOf(writeEvents(f), "event other") == "event other\nbase loud\nclips\nweights\nvolume 0.25\nbank\np.max 8\np.default\nnone curves\nclip x x.wav\n");
    f.events[1].nodes.clear();
    CHECK(contains(blockOf(writeEvents(f), "event other"), "\nnone structure\n"));
    CHECK(writeEvents(clean(writeEvents(f))) == writeEvents(f));

    // Editing a preset moves what was made from it and keeps what they set themselves
    f = clean(text);
    resolveClips(f, [](const std::string& n) { return "/" + n; });
    EventDef common = *findPreset(f, "common");
    common.name = "base";
    common.volume = 0.9f;
    common.loop = false;
    common.maxDistance = 99.0f;
    common.nodes[1].volume = 0.3f;
    std::vector<std::string> lost;
    CHECK(changePreset(f, "common", common, &lost) && lost.empty());
    CHECK(f.presets[0].base == "base" && f.presets[0].volume == 1.5f && !f.presets[0].loop && f.presets[0].maxDistance == 99.0f && f.presets[1].name == "base");
    CHECK(f.events[0].base == "base" && f.events[0].volume == 0.9f && f.events[0].nodes[1].volume == 0.3f && f.events[0].nodes[1].clip.file == "/y.wav");
    CHECK(f.events[1].base == "loud" && f.events[1].volume == 1.5f && f.events[1].maxDistance == 99.0f && f.events[1].nodes[1].at == 0.5f && f.events[1].nodes[1].volume == 0.3f);
    CHECK(f.events[2].volume == 0.8f && f.events[2].nodes[0].id == "z" && f.events[2].nodes[0].clip.file == "/z.wav");
    common.nodes.erase(common.nodes.begin()); // x is gone, "other" had set its volume
    CHECK(changePreset(f, "base", common, &lost) && lost.size() == 1 && f.events[1].nodes.size() == 1 && f.events[1].nodes[0].at == 0.5f);
    const std::string same = writeEvents(f);
    CHECK(!changePreset(f, "gone", common) && writeEvents(f) == same);
    common.base = "loud"; // loud is made from it
    CHECK(!changePreset(f, "base", common) && writeEvents(f) == same);
    common.base.clear();
    common.name = "loud";
    CHECK(!changePreset(f, "base", common) && writeEvents(f) == same);

    // Another preset for an event, or none
    f = clean(text + "\nevent free\nclips c.wav\npriority 7\n");
    EventDef& own2 = f.events[2];
    CHECK(setBase(f, own2, "loud") && own2.volume == 0.8f && own2.nodes[0].id == "z" && !setBase(f, own2, "gone") && own2.base == "loud");
    EventDef& free = f.events[3];
    CHECK(setBase(f, free, "common") && free.volume == 0.5f && free.priority == 7 && free.clips.size() == 1 && free.weights.size() == 2);
    CHECK(setBase(f, free, "") && free.base.empty() && free.volume == 0.5f && contains(blockOf(writeEvents(f), "event free"), "volume 0.5\n"));

    // Loops and missing presets
    std::vector<ParseMessage> messages;
    f = parsed("preset a\nbase b\nvolume 0.5\n\npreset b\nbase a\npitch 2\n\npreset c\nbase b\n\npreset d\nbase d\n\nevent e\nbase c\n\nevent g\nbase nope\nvolume 3\n", &messages);
    CHECK(messages.size() == 4 && messages[0].line == 2 && messages[1].line == 6 && messages[2].line == 13 && messages[3].line == 19);
    CHECK(f.presets[0].volume == 0.5f && f.presets[0].pitch == 1.0f && f.events[0].pitch == 2.0f && f.events[0].volume == 1.0f && f.events[1].volume == 3.0f);
    CHECK(writeEvents(parsed(writeEvents(f))) == writeEvents(f) && parsed(writeEvents(f)).events[0].pitch == 2.0f);
    std::string chain = "event e\nbase p9999\n"; // deep, last one first
    for (int i = 9999; i > 0; --i) chain += "\npreset p" + std::to_string(i) + "\nbase p" + std::to_string(i - 1) + "\n";
    CHECK(clean(chain + "\npreset p0\nvolume 0.5\n").events[0].volume == 0.5f);
}

// A part of the event has the name of one the preset has, or gets later
void testOwnPartsWin() {
    const auto warned = [](const std::vector<ParseMessage>& messages, uint32_t line) {
        return messages.size() == 1 && !messages[0].error && messages[0].line == line && contains(messages[0].text, "preset 'p'");
    };
    std::vector<ParseMessage> messages;
    EventFile f = parsed("preset p\nclip wood w.wav\nparameter rpm\n\nevent e\nbase p\nclip rpm r.wav\nrpm.volume 0.4\n", &messages);
    const auto kept = [](const EventDef& e, const char* id) { return e.params.empty() && e.nodes.size() == 1 && e.nodes[0].id == id && e.nodes[0].volume == 0.4f; };
    CHECK(warned(messages, 7) && kept(f.events[0], "rpm"));
    CHECK(contains(writeEvents(f), "\nclip rpm r.wav\nrpm.volume 0.4\n") && kept(clean(writeEvents(f)).events[0], "rpm") && writeEvents(clean(writeEvents(f))) == writeEvents(f));

    // Only the part with that name goes, and not for a kind the event replaces anyway
    messages.clear();
    f = parsed("preset p\nparameter a\nparameter b\nclip c c.wav\n\nevent e\nbase p\nmarker a 1\n", &messages);
    CHECK(warned(messages, 8) && f.events[0].params.size() == 1 && f.events[0].params[0].name == "b" && f.events[0].nodes.size() == 1 && f.events[0].markers.size() == 1);
    f = clean("preset p\nclip a a.wav\n\nevent e\nbase p\nparameter a\nclip b b.wav\n");
    CHECK(f.events[0].params.size() == 1 && f.events[0].nodes.size() == 1 && f.events[0].nodes[0].id == "b");

    f = clean("preset p\nvolume 0.5\n\npreset q\nparameter boom\n\nevent e\nbase p\nclip boom b.wav\nboom.volume 0.4\n");
    EventFile g = f;
    EventDef p = f.presets[0];
    p.params.emplace_back().name = "boom";
    std::vector<std::string> lost;
    CHECK(changePreset(f, "p", p, &lost) && lost.size() == 1 && contains(lost[0], "e: ") && contains(lost[0], "preset 'p'") && kept(f.events[0], "boom"));
    CHECK(kept(clean(writeEvents(f)).events[0], "boom"));
    lost.clear();
    CHECK(setBase(g, g.events[0], "q", &lost) && lost.size() == 1 && contains(lost[0], "preset 'q'") && kept(g.events[0], "boom"));
    CHECK(kept(clean(writeEvents(g)).events[0], "boom"));

    f = clean("preset p\nclip wood w.wav\n\npreset q\n\nevent e\nbase p\nwood.volume 0.4\n"); // a setting of a part the new preset doesn't have
    lost.clear();
    CHECK(setBase(f, f.events[0], "q", &lost) && lost.size() == 1 && contains(lost[0], "wood.volume") && setBase(f, f.events[0], "p"));

    f = clean("preset p\nparam x\nparameter x\nx.max 123456.79\n\npreset q\n\nevent e\nbase p\nnone parameters\n"); // the range the preset declared stays exact
    f.presets.erase(f.presets.begin());
    CHECK(parsed(writeEvents(f)).events[0].paramMax == 123456.79f && writeEvents(parsed(writeEvents(f))) == writeEvents(f));

    // Lines that set a part may stand before its header; among themselves the last one counts
    f = clean("event e\nwood.volume 0.4\nrpm.max 9\nwood.volume 0.8\nclip wood w.wav\nparameter rpm\n");
    CHECK(f.events[0].nodes[0].volume == 0.8f && f.events[0].params[0].max == 9.0f);

    // A header that can't be read leaves what the preset has
    for (const char* bad : {"clip a.b x.wav", "clip", "track t extra", "none structures"}) {
        messages.clear();
        f = parsed(std::string("preset p\nclip wood w.wav\n\nevent e\nbase p\nwood.volume 0.4\n") + bad + "\n", &messages);
        CHECK(messages.size() == 1 && messages[0].error && messages[0].line == 7 && kept(f.events[0], "wood"));
    }
    messages.clear();
    f = parsed("preset p\nmodulator m lfo\ncurve m volume 0:0 1:1\nparameter r\nmarker k 1\n\nevent e\nbase p\nmodulator n wobble\ncurve m pitch x\nparameter a b\nmarker z soon\n", &messages);
    const EventDef& e = f.events[0];
    CHECK(messages.size() == 4 && e.modulators.size() == 1 && e.curves.size() == 1 && e.params.size() == 1 && e.markers.size() == 1);

    messages.clear();
    CHECK(!validId("send") && freeId(e, "s/send.wav") == "send_2" && parsed("event e\nclip send s.wav\n", &messages).events[0].nodes.empty() && messages.size() == 1);
    CHECK(clean("event e\nparameter p\np.state send 1\n").events[0].params[0].states.size() == 1); // only parts
}

void testFormat3Bad() {
    std::vector<ParseMessage> messages;
    const EventFile f = parsed("event e\nparameter p\n"
                               "clip p a.wav\n"          // 3 the name is taken
                               "clip a.b a.wav\n"        // 4 a dot
                               "clip\n"                  // 5
                               "nobody.volume 1\n"       // 6 warning
                               "p.volume 1\n"            // 7 warning
                               "p.max high\n"            // 8
                               "p.max inf\n"             // 9
                               "p.state 3 1\n"           // 10 a number as a name
                               "curve p volume\n"        // 11 no points
                               "curve p volume 0:1 1\n"  // 12
                               "curve p volume 0:1:round 1:1\n" // 13
                               "curve p volume 0:1 1:2\n"
                               "curve p volume 0:3\n"    // 15 a second one
                               "modulator m wobble\n"    // 16
                               "modulator w lfo\nw.attack 1\n" // 18 warning
                               "group g heap\n"          // 19 stays random
                               "g.in g\n"
                               "marker k soon\n"         // 21
                               "none sounds\n"           // 22
                               "synth s noise\n"         // 23 a kind of a later version: kept
                               "g.weights 1 -1\n"        // 24
                               "chance nan\n"            // 25
                               "base a b\n"              // 26
                               ".volume 1\n"             // 27 warning
                               "g. 1\n"                  // 28 warning
                               ,
                               &messages);
    const EventDef& e = f.events[0];
    std::vector<uint32_t> errors, warnings;
    for (const ParseMessage& m : messages) (m.error ? errors : warnings).push_back(m.line);
    CHECK(errors == std::vector<uint32_t>({3, 4, 5, 8, 9, 10, 11, 12, 13, 15, 16, 19, 21, 22, 24, 25, 26}));
    CHECK(warnings == std::vector<uint32_t>({6, 7, 18, 27, 28}));
    CHECK(e.params.size() == 1 && e.params[0].max == 1.0f && e.params[0].states.empty() && e.curves.size() == 1 && e.curves[0].points[1].y == 2.0f && e.modulators.size() == 1);
    CHECK(e.nodes.size() == 2 && e.nodes[0].container == Container::Random && e.nodes[0].in == "g" && e.nodes[1].synth.other == "noise" && e.markers.empty() && e.chance == 1.0f && e.base.empty());
    CHECK(writeEvents(clean(writeEvents(f))) == writeEvents(f));

    std::string many = "event big\n";
    for (int i = 0; i < 10000; ++i) many += "clip c" + std::to_string(i) + " a.wav\nc" + std::to_string(i) + ".in c" + std::to_string(i + 1) + "\n";
    messages.clear();
    const EventFile big = parsed(many, &messages);
    CHECK(big.events[0].nodes.size() == 1024 && messages.front().error && writeEvents(clean(writeEvents(big))) == writeEvents(big));
    CHECK(checkEvents(big).size() > 1000);
}

void testStructureChecks() {
    const std::string file = "mkaudio_t_part.wav";
    CHECK(writeWav(file, 0.1, 300.0));
    EventFile f = parsed("preset a\nbase a\nclips nothing.wav\n\npreset b\nbase gone\n\n"
                         "event fine\nbase b\ncontainer blend\nparam p\ntrack t\nclip c used\nc.in t\ngroup g random\ng.in t\ng.clips used used\ng.weights 1 2\nclip s used\ns.part start\n\n"
                         "event parts\nbase nope\ntrack t\ngroup g switch\ng.clips used used\ng.weights 1 2\nclip a used\na.in none\nclip b used\nb.in a\n"
                         "group x random\nx.in y\ngroup y random\ny.in x\nclip lost missing\nmodulator m follower\nm.bus nobus\n\n"
                         "event deep\n" +
                         [] {
                             std::string deep;
                             for (int i = 0; i < 10; ++i) deep += "group g" + std::to_string(i) + "\ng" + std::to_string(i) + ".in " + (i ? "g" + std::to_string(i - 1) : "") + "\n";
                             return deep + "clip c used\nc.in g6\nclip d used\nd.in g9\n";
                         }() +
                         "\nevent none\ngroup g random\n");
    resolveClips(f, [&](const std::string& n) { return n == "used" ? file : std::string(); });
    CheckOptions options;
    options.audioFiles = {"used"};
    const std::vector<Problem> problems = checkEvents(f, options);
    const auto count = [&](Issue issue, const char* name, const char* detail = nullptr) {
        return std::count_if(problems.begin(), problems.end(), [&](const Problem& p) { return p.issue == issue && p.name == name && (!detail || p.detail == detail); });
    };
    CHECK(count(Issue::PresetLoop, "a") == 1 && count(Issue::UnknownPreset, "b", "gone") == 1 && count(Issue::UnknownPreset, "parts", "nope") == 1);
    CHECK(std::none_of(problems.begin(), problems.end(), [](const Problem& p) { return p.name == "fine"; }));
    CHECK(count(Issue::UnknownParent, "parts") == 4 && count(Issue::UnknownParent, "parts", "b") == 1); // a, b, x, y
    CHECK(count(Issue::EmptyGroup, "parts") == 1 && count(Issue::EmptyGroup, "parts", "t") == 1); // x and y hold each other
    CHECK(count(Issue::NoParam, "parts") == 1 && count(Issue::WeightsIgnored, "parts") == 1 && count(Issue::MissingClip, "parts", "missing") == 1);
    CHECK(count(Issue::UnknownBus, "parts", "nobus") == 1);
    CHECK(count(Issue::UnknownParent, "deep") == 2 && count(Issue::UnknownParent, "deep", "g9") == 1 && count(Issue::UnknownParent, "deep", "d") == 1);
    CHECK(count(Issue::NoClips, "none") == 1 && count(Issue::EmptyGroup, "none", "g") == 1);
    CHECK(count(Issue::UnusedModulator, "parts", "m") == 1);
    CHECK(problems.size() == 17);
    for (const Problem& p : problems) {
        CHECK(std::strstr(issueText(p.issue), "%s"));
        if (problems.size() != 17) std::printf("  %s %s: %s %s\n", p.kind.c_str(), p.name.c_str(), issueText(p.issue), p.detail.c_str());
    }
    std::remove(file.c_str());

    options.audioFiles = {"plain.wav", "part.wav", "spare.wav"}; // clips only a preset names
    std::vector<Problem> unused = checkEvents(clean("preset p\nclips plain.wav\nclip c part.wav\n"), options);
    CHECK(unused.size() == 1 && unused[0].issue == Issue::UnusedClip && unused[0].name == "spare.wav");
}

void testClipParts() {
    EventFile f = clean("event e\nclips s/hit.wav s/hit.wav t/2 x.wav\nweights 1 2\nclip last l.wav\nparameter hit\n");
    EventDef& e = f.events[0];
    size_t clips = 0;
    forEachClip(e, [&](ClipRef&) { ++clips; });
    CHECK(clips == 5);
    expandClips(e);
    CHECK(e.clips.empty() && e.weights.empty() && e.nodes.size() == 5 && e.nodes[4].id == "last");
    CHECK(e.nodes[0].id == "hit_2" && e.nodes[1].id == "hit_3" && e.nodes[1].weight == 2.0f && e.nodes[0].clip.name == "s/hit.wav" && e.nodes[2].id == "2");
    EventDef compact = e;
    CHECK(compactClips(compact) && compact.nodes.empty() && compact.clips.size() == 5 && compact.clips[4].name == "l.wav" && compact.weights.size() == 5 && compact.weights[1] == 2.0f);
    CHECK(!compactClips(compact));
    compact = e;
    compact.nodes[1].volume = 0.5f;
    CHECK(!compactClips(compact) && compact.nodes.size() == 5);
    compact = e;
    compact.curves.push_back({"hit", "hit_2.volume", {{0.0f, 1.0f}}});
    CHECK(!compactClips(compact));
    compact = e;
    compact.nodes[0].clip.name = "with space.wav";
    CHECK(!compactClips(compact));

    f = clean("event e\nclip child c.wav\nchild.in g\ngroup g sequence\ng.clips a.wav b.wav\n");
    EventDef& g = f.events[0];
    expandClips(g, "g");
    CHECK(g.nodes.size() == 4 && g.nodes[0].id == "a" && g.nodes[0].in == "g" && g.nodes[1].id == "b" && g.nodes[2].id == "child" && g.nodes[3].clips.empty());
    CHECK(compactClips(g, "g") && g.nodes.size() == 1 && g.nodes[0].clips.size() == 3 && g.nodes[0].clips[2].name == "c.wav" && g.nodes[0].weights.empty());
    CHECK(freeId(g, "a/b.c/My (new) clip.ogg") == "My_new_clip" && freeId(g, "g") == "g_2" && freeId(g, "...") == "clip" && validId("a-b_1") && !validId("a.b") && !validId(""));
}

void testCurveValue() {
    const auto at = [](CurveShape shape, float x) { return curveValue({{1.0f, 2.0f, shape}, {3.0f, 8.0f}}, x); };
    for (int s = 0; s <= static_cast<int>(CurveShape::Exp); ++s) {
        const CurveShape shape = static_cast<CurveShape>(s);
        CHECK(at(shape, 0.0f) == 2.0f && at(shape, 1.0f) == 2.0f && at(shape, 3.0f) == 8.0f && at(shape, 9.0f) == 8.0f);
    }
    CHECK(at(CurveShape::Linear, 2.0f) == 5.0f && at(CurveShape::Hold, 2.9f) == 2.0f && at(CurveShape::Smooth, 2.0f) == 5.0f && at(CurveShape::Smooth, 1.5f) < 3.5f);
    CHECK(at(CurveShape::In, 2.0f) == 3.5f && at(CurveShape::Out, 2.0f) == 6.5f && closeTo(at(CurveShape::Exp, 2.0f), 4.0, 1e-5));
    CHECK(curveValue({{0.0f, 0.0f, CurveShape::Exp}, {1.0f, 1.0f}}, 0.5f) == 0.5f && curveValue({}, 3.0f) == 1.0f && curveValue({{5.0f, 7.0f}}, 3.0f) == 7.0f);
    const std::vector<CurvePoint> jump = {{0.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 3.0f}, {2.0f, 4.0f}, {4.0f, 0.0f}}; // two values at 1
    CHECK(curveValue(jump, 0.5f) == 0.5f && curveValue(jump, 1.0f) == 3.0f && curveValue(jump, 1.5f) == 3.5f && curveValue(jump, 3.0f) == 2.0f);
}

// Damaged files: whatever is read must be writable, and what was written must read the same
void testDamagedFiles() {
    const std::string example = readText(kGolden + "format3_example.events") + "\n" + readText(kGolden + "format2.events");
    const std::vector<std::string> lines = linesOf(example);
    std::mt19937 rng(20261224);
    const auto below = [&](size_t n) { return static_cast<size_t>(rng() % n); };
    const auto start = std::chrono::steady_clock::now();
    int rounds = 0;
    for (; rounds < 5000; ++rounds) {
        std::string text;
        switch (rounds % 5) {
        case 0: // random bytes
            for (size_t n = below(2000); n > 0; --n) text += static_cast<char>(rng());
            break;
        case 1: text = example.substr(0, below(example.size())); break;
        case 2: { // lines in any order
            std::vector<std::string> some = lines;
            for (size_t i = some.size(); i > 1; --i) std::swap(some[i - 1], some[below(i)]);
            for (const std::string& l : some) text += l + "\n";
            break;
        }
        case 3: // changed bytes
            text = example;
            for (size_t n = 1 + below(60); n > 0; --n) text[below(text.size())] = static_cast<char>(rng());
            break;
        case 4: // words of one line in another
            for (const std::string& l : lines) {
                const std::string& o = lines[below(lines.size())];
                const size_t a = l.find(' '), b = o.find(' ');
                text += below(4) || a == std::string::npos || b == std::string::npos ? l : l.substr(0, a) + o.substr(b);
                if (below(20)) text += "\n";
            }
            break;
        }
        EventFile f;
        std::vector<ParseMessage> messages;
        if (!parseEvents(text, f, &messages)) continue;
        for (size_t i = 1; i < messages.size(); ++i) CHECK(messages[i - 1].line <= messages[i].line);
        const std::string written = writeEvents(f);
        EventFile back;
        const bool same = parseEvents(written, back) && writeEvents(back) == written;
        CHECK(same);
        if (!same) {
            std::printf("  round %d\n", rounds);
            break;
        }
        checkEvents(f); // no clip is resolved, so nothing is opened
        if (!f.events.empty()) {
            expandClips(f.events[0]);
            compactClips(f.events[0]);
        }
        if (!f.presets.empty()) {
            EventDef p = f.presets[below(f.presets.size())];
            const std::string name = p.name;
            p.volume = 0.5f;
            changePreset(f, name, p);
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("damaged files: %d in %.2f s\n", rounds, seconds);
    CHECK(rounds == 5000);
}

// Tools read and write the whole file at every edit
void testBigFile() {
    std::string text = "@format audio-events 3\n\npreset p\nvolume 0.5\nmaxDistance 60\n";
    for (int i = 0; i < 10000; ++i) {
        const std::string n = std::to_string(i);
        text += "\nevent e" + n + "\nbase p\nclips s/a" + n + ".wav s/b" + n + ".wav s/c" + n + ".wav\npitchRandom 0.1\nvolumeRandom 0.1\npriority 60\nbus world\nparameter x\nx.max 5\n";
    }
    const auto seconds = [](const auto& what) {
        const auto start = std::chrono::steady_clock::now();
        what();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    };
    EventFile f;
    std::string written;
    const double read = seconds([&] { parseEvents(text, f); }), write = seconds([&] { written = writeEvents(f); });
    EventDef p = f.presets[0];
    p.volume = 0.6f;
    const double change = seconds([&] { CHECK(changePreset(f, "p", p)); });
    std::printf("10000 events: read %.1f ms, written %.1f ms, preset changed %.1f ms\n", read * 1e3, write * 1e3, change * 1e3);
    CHECK(f.events.size() == 10000 && f.events[9999].volume == 0.6f && read < 5.0 && write < 5.0 && change < 5.0); // far over what they take, for a slow machine
}

EventFile good(const std::string& text) {
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\n" + text, f, &messages) && messages.empty());
    for (const ParseMessage& m : messages) std::printf("  line %u: %s\n", m.line, m.text.c_str());
    return f;
}
std::string linesOf(const EventFile& file, const EventDef& e) { // of the event alone
    EventFile f;
    f.presets = file.presets;
    f.events = {e};
    const std::string text = writeEvents(f);
    return text.substr(text.find("\nevent ") + 1);
}

// Folder, tags and color (of one event or preset alone), and loop points
void testListKeys() {
    const std::string text = "preset base\nvolume 0.5\nfolder presets\ntag old\ncolor 112233\n\nevent a\nbase base\n\nevent b\nbase base\nfolder weapons/big guns\ntag loud combat\ncolor 00e06c\n"
                             "clip x x.wav\nx.loop true\nx.loopFrom 0.1234567\nx.loopTo 2.0000002\n";
    const EventFile f = good(text);
    CHECK(f.presets[0].folder == "presets" && f.presets[0].tags == std::vector<std::string>{"old"} && f.presets[0].color == 0x112233);
    CHECK(f.events[0].volume == 0.5f && f.events[0].folder.empty() && f.events[0].tags.empty() && !f.events[0].hasColor);
    CHECK(f.events[1].folder == "weapons/big guns" && f.events[1].tags == (std::vector<std::string>{"loud", "combat"}) && f.events[1].hasColor && f.events[1].color == 0xE06C);
    CHECK(f.events[1].nodes[0].loopFrom == 0.1234567f && f.events[1].nodes[0].loopTo == 2.0000002f);
    const std::string written = writeEvents(f);
    CHECK(written.substr(written.find("preset ")) == text);
    // An event that sets the same as its preset keeps its lines: it doesn't have them from there
    EventFile same = f;
    same.events[0].folder = "presets";
    CHECK(linesOf(same, same.events[0]) == "event a\nbase base\nfolder presets\n");
    // ... also through a change of the preset
    EventDef p = f.presets[0];
    p.folder = "other";
    p.volume = 0.6f;
    CHECK(changePreset(same, "base", p) && same.events[0].folder == "presets" && same.events[1].folder == "weapons/big guns" && same.events[1].volume == 0.6f);
    for (const char* key : {"folder x", "tag x", "color 000000"}) {
        EventFile one = good("event a\n" + std::string(key) + "\n");
        CHECK(eventsFormatOf(one) == 3);
    }
    std::vector<ParseMessage> messages;
    EventFile bad;
    for (const char* color : {"red", "12345", "1234567", "0x1234", "-12345"}) { // a warning: the sound is fine
        messages.clear();
        CHECK(parseEvents("@format audio-events 3\n\nevent a\ncolor " + std::string(color) + "\n", bad, &messages) && messages.size() == 1 && !messages[0].error && !bad.events[0].hasColor);
    }
}

// One edit for several events
void testApplyChange() {
    const EventFile f = good("preset soft\nvolume 0.5\npitch 0.8\nparameter speed\nspeed.max 10\n\npreset loud\nvolume 2\npriority 9\n\n"
                             "event a\nbase soft\nclips a.wav\nweights 1\nvolume 0.7\nfadeIn 0.2\nfolder one\ntag x\nclip boom b.wav\nboom.volume 0.3\nboom.at 1\nclip gone c.wav\n"
                             "modulator m lfo\nm.rate 2\ncurve m volume 0:0 1:1\ncurve speed boom.pitch 0:1 1:2\n\n"
                             "event b\nbase soft\nclips other.wav\nvolume 0.9\ncooldown 3\npitchRandom 0.1\nfadeIn 0.4\ntag y\nclip boom d.wav\nboom.volume 0.6\nboom.weight 5\n\n"
                             "event c\nvolume 0.4\nclips a.wav\n");
    std::vector<std::string> lost;
    const auto apply = [&](const EventDef& after, size_t to) {
        EventDef target = f.events[to];
        lost.clear();
        applyChange(f, f.events[0], after, target, &lost);
        return linesOf(f, target);
    };
    const std::string b = linesOf(f, f.events[1]);
    const auto with = [](std::string text, const std::string& from, const std::string& to) {
        CHECK(text.find(from) != std::string::npos);
        return text.replace(text.find(from), from.size(), to);
    };
    CHECK(apply(f.events[0], 1) == b && lost.empty()); // nothing changed
    // Set, and set back to what each one's preset has. The rest is left alone
    EventDef after = f.events[0];
    after.fadeIn = 0.3f;
    after.color = 0xFF;
    after.hasColor = true;
    after.nodes[0].volume = 0.25f;
    CHECK(apply(after, 1) == with(with(with(b, "fadeIn 0.4", "fadeIn 0.3"), "tag y\n", "tag y\ncolor 0000ff\n"), "boom.volume 0.6", "boom.volume 0.25") && lost.empty());
    CHECK(apply(after, 2) == "event c\nclips a.wav\nvolume 0.4\nfadeIn 0.3\ncolor 0000ff\n" && lost == std::vector<std::string>{"c: 'boom.volume' left out: this event has no 'boom'"});
    after = f.events[0];
    after.volume = 0.5f; // the preset's
    after.fadeIn = 0.0f;
    after.tags.clear();
    after.nodes[0].volume = 1.0f;
    CHECK(apply(after, 1) == with(with(with(with(b, "volume 0.9\n", ""), "fadeIn 0.4\n", ""), "tag y\n", ""), "boom.volume 0.6\n", "") && lost.empty());
    CHECK(apply(after, 2) == "event c\nclips a.wav\n" && lost.size() == 1); // no preset: the default
    // Clips only where they are the same
    after = f.events[0];
    after.clips.push_back({"new.wav", {}});
    after.weights = {1.0f, 2.0f};
    CHECK(apply(after, 1) == b && lost.size() == 2);
    CHECK(apply(after, 2) == "event c\nclips a.wav new.wav\nweights 1 2\nvolume 0.4\n" && lost.empty());
    // Another file, and parts that come and go
    after = f.events[0];
    after.nodes[0].clip.name = "z.wav";
    after.nodes.pop_back();
    CHECK(apply(after, 1) == b && lost.size() == 1);
    after = f.events[0];
    after.nodes.push_back(after.nodes[0]);
    after.nodes.back().id = "more";
    CHECK(apply(after, 1) == b && lost.size() == 1);
    // Modulators and curves come and go with what they need
    after = f.events[0];
    after.modulators.push_back(defaultModulator(ModulatorKind::Adsr));
    after.modulators.back().name = "env";
    after.curves.push_back({"env", "boom.volume", {{0.0f, 0.0f}, {1.0f, 1.0f}}});
    after.curves.push_back({"m", "pitch", {{0.0f, 0.0f}, {1.0f, 1.0f}}});
    after.modulators[0].rate = 3.0f;
    CHECK(apply(after, 1) == with(b, "clip boom", "modulator env adsr\ncurve env boom.volume 0:0 1:1\nclip boom") && lost.size() == 2); // it has no m
    const EventFile both = [&] {
        EventFile file = f;
        applyChange(f, f.events[0], after, file.events[1]);
        EventDef back = file.events[1];
        applyChange(f, after, f.events[0], back);
        CHECK(linesOf(f, back) == b);
        return file;
    }();
    CHECK(both.events[1].modulators.size() == 1);
    // A setting of the preset's parameter
    after = f.events[0];
    after.params[0].max = 20.0f;
    after.params[0].states.push_back({"fast", 15.0f});
    CHECK(apply(after, 1) == with(b, "cooldown 3\ntag y\n", "cooldown 3\ntag y\nspeed.max 20\nspeed.state fast 15\n") && lost.empty());
    // Set back to the preset: an event with another preset gets what that one has
    {
        const EventFile two = good("preset p\nparameter speed\nspeed.max 10\n\npreset q\nparameter speed\nspeed.max 5\n\nevent a\nbase p\nspeed.max 20\n\nevent b\nbase q\nspeed.max 7\n");
        EventDef back = two.events[0], to = two.events[1];
        back.params[0].max = 10.0f;
        applyChange(two, two.events[0], back, to);
        CHECK(to.params[0].max == 5.0f && linesOf(two, to) == "event b\nbase q\n");
    }
    // Another preset: each keeps what it set itself
    after = f.events[0];
    CHECK(setBase(f, after, "loud") && after.volume == 0.7f && after.priority == 9);
    after.priority = 4;
    EventDef target = f.events[1];
    lost.clear();
    applyChange(f, f.events[0], after, target, &lost);
    CHECK(target.base == "loud" && target.volume == 0.9f && target.pitch == 1.0f && target.priority == 4 && target.cooldown == 3.0f && target.nodes[0].volume == 0.6f);
    // Files stay with their clips
    EventFile found = f;
    resolveClips(found, [](const std::string& name) { return "/" + name; });
    after = found.events[0];
    after.nodes[0].volume = 0.1f;
    applyChange(found, found.events[0], after, found.events[1]);
    CHECK(found.events[1].nodes[0].clip.file == "/d.wav" && found.events[1].clips[0].file == "/other.wav");
}

// Effects, sends, HDR, and what snapshots set (0.12)
void testMixingLines() {
    const std::string text = "mixbus hall\neffect verb convolution\nverb.ir ir/church.wav\nverb.dry 0\n\n"
                             "mixbus ui.menu\nhdrWindow 30\nhdrRelease 0.25\n\n"
                             "mixbus weapons\nparent sfx\nsend hall 0.25\nsend ui.menu 0.5\neffect glue compressor\nglue.threshold -20\nglue.sidechain voice\neffect grit distortion\ngrit.on false\n\n"
                             "snapshot underwater\nfade 1\npriority 10\nvolume sfx 0.5\nset weapons grit.drive 3\nset ui.menu eqHigh -12\nset weapons send.ui.menu 0.8\nset weapons grit.on true\n\n"
                             "snapshot night\noutput true\nset master ceiling -6\n\n"
                             "preset talk\neffect phone radio\nphone.noise 0.1\neffect side stereo\nsend hall 0.1\n\n"
                             "event call\nbase talk\nclips a.wav\nloudness 12\nphone.mix 0.9\nparameter far\ncurve far send.ui.menu 0:1 1:0\ncurve far phone.noise 0:0 1:1\nsend hall 0.1\nsend ui.menu 0.4\n\n"
                             "event dry\nbase talk\nnone effects\nnone sends\nclips a.wav\n\n"
                             "event own\nbase talk\neffect side echo\nside.time 0.2\nclips a.wav\n";
    const EventFile f = clean(text);
    CHECK(eventsFormatOf(f) == 3 && f.buses.size() == 3 && f.snapshots.size() == 2 && f.events.size() == 3);
    const std::string written = writeEvents(f);
    CHECK(contains(written, "\n@format audio-events 3\n") && writeEvents(clean(written)) == written);
    const BusDef& weapons = f.buses[2];
    CHECK(weapons.effects.size() == 2 && weapons.effects[0].id == "glue" && weapons.effects[0].values[0] == -20.0f && weapons.effects[0].sidechain == "voice");
    CHECK(weapons.effects[1].kind == EffectKind::Distortion && !weapons.effects[1].on && weapons.effects[1].values[0] == 12.0f); // its default
    CHECK(weapons.sends.size() == 2 && weapons.sends[1].bus == "ui.menu" && weapons.sends[1].amount == 0.5f);
    CHECK(f.buses[0].effects[0].ir.name == "ir/church.wav" && f.buses[1].hdrWindow == 30.0f && f.buses[1].hdrRelease == 0.25f);
    const SnapshotDef& wet = f.snapshots[0];
    CHECK(wet.priority == 10 && !wet.output && wet.sets.size() == 4 && wet.buses.size() == 1);
    CHECK(wet.sets[1].bus == "ui.menu" && wet.sets[1].what == "eqHigh" && wet.sets[1].value == -12.0f && wet.sets[2].what == "send.ui.menu" && wet.sets[3].value == 1.0f);
    CHECK(f.snapshots[1].output && f.snapshots[1].sets.size() == 1);
    // Presets: a key changes the preset's effect in place, a header replaces the whole kind, `none` drops it
    const EventDef &call = f.events[0], &dry = f.events[1], &own = f.events[2];
    CHECK(call.loudness == 12.0f && call.effects.size() == 2 && call.effects[0].values[4] == 0.9f && call.effects[0].values[3] == 0.1f && call.sends.size() == 2);
    CHECK(dry.effects.empty() && dry.sends.empty() && own.effects.size() == 1 && own.effects[0].kind == EffectKind::Echo && own.effects[0].values[0] == 0.2f && own.sends.size() == 1);
    CHECK(contains(blockOf(written, "event dry"), "none effects\n") && contains(blockOf(written, "event dry"), "none sends\n"));
    CHECK(contains(blockOf(written, "event call"), "phone.mix 0.9\n") && !contains(blockOf(written, "event call"), "effect phone"));
    CHECK(contains(blockOf(written, "mixbus weapons"), "effect glue compressor\nglue.threshold -20\nglue.sidechain voice\neffect grit distortion\ngrit.on false\n"));
    CHECK(contains(blockOf(written, "snapshot underwater"), "set weapons send.ui.menu 0.8\n"));

    // Each new line alone asks for format 3
    for (const char* line : {"mixbus a\nsend b 0.1\n", "mixbus a\neffect x eq\n", "mixbus a\nhdrWindow 20\n", "mixbus a\nhdrRelease 1\n", "snapshot s\npriority 1\n", "snapshot s\noutput true\n",
                             "snapshot s\nset a eqLow 1\n", "event e\nloudness 3\n", "event e\neffect x eq\n", "event e\nsend b 0.1\n"})
        CHECK(eventsFormatOf(clean(line)) == 3);
    CHECK(eventsFormatOf(clean("mixbus a\neqLow 3\n\nsnapshot s\nvolume a 0.5\n\nevent e\nvolume 0.5\n")) == 2);

    // Keys may stand before the header, the last line of a send or a set counts
    const EventFile late = clean("mixbus a\nx.time 0.5\nsend b 1\neffect x echo\nsend b 2\n\nsnapshot s\nset a eqLow 1\nset a eqLow 2\n");
    CHECK(late.buses[0].effects[0].values[0] == 0.5f && late.buses[0].sends.size() == 1 && late.buses[0].sends[0].amount == 2.0f && late.snapshots[0].sets.size() == 1);
    CHECK(late.snapshots[0].sets[0].value == 2.0f);
}

void testMixingBad() {
    std::vector<ParseMessage> messages;
    const EventFile f = parsed("mixbus a\n"
                               "effect x wobble\n"  // 2 no such kind
                               "effect x echo\n"
                               "effect x eq\n"      // 4 the id is taken
                               "effect a.b eq\n"    // 5
                               "send b\n"           // 6
                               "send b much\n"      // 7
                               "x.time soon\n"      // 8
                               "x.wobble 1\n"       // 9 warning
                               "nobody.time 1\n"    // 10 warning
                               "hdrWindow nan\n"    // 11
                               "\n"
                               "snapshot s\n"
                               "priority high\n"    // 14
                               "priority 1.5\n"     // 15
                               "output maybe\n"     // 16
                               "set a eqLow\n"      // 17
                               "set a eqLow loud\n" // 18
                               "\n"
                               "event e\n"
                               "effect x wobble\n"  // 21
                               "effect send eq\n"   // 22 reserved
                               "send b inf\n"       // 23
                               "loudness loud\n",   // 24
                               &messages);
    std::vector<uint32_t> errors, warnings;
    for (const ParseMessage& m : messages) (m.error ? errors : warnings).push_back(m.line);
    std::sort(errors.begin(), errors.end()); // the dotted lines of a bus are read last
    std::sort(warnings.begin(), warnings.end());
    CHECK(errors == std::vector<uint32_t>({2, 4, 5, 6, 7, 8, 11, 14, 15, 16, 17, 18, 21, 22, 23, 24}));
    CHECK(warnings == std::vector<uint32_t>({9, 10}));
    CHECK(f.buses[0].effects.size() == 1 && f.buses[0].sends.empty() && f.snapshots[0].sets.empty() && f.snapshots[0].priority == 0);
    CHECK(f.events[0].effects.empty() && f.events[0].sends.empty() && f.events[0].loudness == 0.0f);
}

void testMixingChecks() {
    const std::string file = "mkaudio_t_ir.wav";
    CHECK(writeWav(file, 11.0, 300.0));
    std::string many;
    for (int i = 0; i < 9; ++i) many += "effect e" + std::to_string(i) + " eq\n";
    EventFile f = clean("mixbus one\nsend two 1\n\nmixbus two\nsend one 1\nsend nowhere 1\n\nmixbus master\nsend one 1\n\n"
                        "mixbus child\nparent one\nhdrWindow 3\n\nmixbus hall\neffect verb convolution\nverb.ir ir\nverb.wet 2\n" + many + "\n"
                        "mixbus field\nhdrWindow 30\n\nmixbus far\nparent field\n\n"
                        "snapshot s\nset hall verb.wet 0.5\nset hall verb.gone 1\nset hall gone.wet 1\nset hall eqLow 99\nset one send.two 9\nset one send.hall 1\nset gone eqLow 1\n\n"
                        "event own\nclips ir\neffect v convolution\nv.ir missing\nsend two 0.5\nsend hall 1\nloudness 6\nparameter p\ncurve p v.wet 0:0 1:1\ncurve p v.gone 0:0 1:1\ncurve p send.hall 0:0 1:1\n"
                        "curve p send.one 0:0 1:1\n\n"
                        "event heard\nclips ir\nbus far\nloudness 6\n");
    resolveClips(f, [&](const std::string& n) { return n == "ir" ? file : std::string(); });
    const std::vector<Problem> problems = checkEvents(f);
    const auto count = [&](Issue issue, const char* name, const char* detail = nullptr) {
        return std::count_if(problems.begin(), problems.end(), [&](const Problem& p) { return p.issue == issue && p.name == name && (!detail || contains(p.detail, detail)); });
    };
    CHECK(count(Issue::SendLoop, "two", "one") == 1 && count(Issue::SendLoop, "one") == 0 && count(Issue::SendLoop, "master", "one") == 1);
    CHECK(count(Issue::UnknownBus, "two", "nowhere") == 1 && count(Issue::HdrUnused, "child") == 1 && count(Issue::HdrUnused, "field") == 0);
    CHECK(count(Issue::LongImpulse, "hall") == 1 && count(Issue::EffectRange, "hall", "verb.wet") == 1 && count(Issue::EffectCount, "hall", "8") == 1);
    CHECK(count(Issue::UnknownEffect, "s") == 3 && count(Issue::UnknownEffect, "s", "verb.gone") == 1 && count(Issue::UnknownEffect, "s", "gone.wet") == 1 && count(Issue::UnknownEffect, "s", "send.hall") == 1);
    CHECK(count(Issue::EffectRange, "s", "eqLow") == 1 && count(Issue::EffectRange, "s", "send.two") == 1 && count(Issue::UnknownBus, "s", "gone") == 1);
    CHECK(count(Issue::HeavyEffect, "own", "v") == 1 && count(Issue::MissingClip, "own", "missing") == 1 && count(Issue::HdrUnused, "own") == 1 && count(Issue::HdrUnused, "heard") == 0);
    CHECK(count(Issue::UnknownEffect, "own") == 2 && count(Issue::UnknownEffect, "own", "v.gone") == 1 && count(Issue::UnknownEffect, "own", "send.one") == 1 && count(Issue::UnknownTarget, "own") == 0);
    std::remove(file.c_str());
    // A recording only a bus or a preset names is used
    CheckOptions options;
    options.audioFiles = {"a.wav", "b.wav", "spare.wav"};
    const std::vector<Problem> unused = checkEvents(clean("mixbus m\neffect v convolution\nv.ir a.wav\n\npreset p\neffect v convolution\nv.ir b.wav\n"), options);
    CHECK(std::count_if(unused.begin(), unused.end(), [](const Problem& p) { return p.issue == Issue::UnusedClip; }) == 1);
}

void testApplyMixing() {
    const EventFile f = clean("preset p\neffect a eq\na.eqLow 3\nsend hall 0.1\n\n"
                              "event one\nbase p\na.eqMid 2\n\nevent two\nbase p\na.eqLow -6\nsend hall 0.7\nsend cave 0.2\n\nevent three\nclips x.wav\n");
    std::vector<std::string> lost;
    const auto apply = [&](const EventDef& after, size_t to) {
        EventDef target = f.events[to];
        lost.clear();
        applyChange(f, f.events[0], after, target, &lost);
        return target;
    };
    EventDef after = f.events[0];
    after.effects[0].values[3] = 5.0f; // eqMid
    after.effects[0].on = false;
    after.sends[0].amount = 0.4f;
    EventDef t = apply(after, 1);
    CHECK(lost.empty() && t.effects[0].values[1] == -6.0f && t.effects[0].values[3] == 5.0f && !t.effects[0].on && t.sends[0].amount == 0.4f && t.sends[1].amount == 0.2f);
    t = apply(after, 2);
    CHECK(lost.size() == 3 && t.effects.empty() && t.sends.empty());
    after = f.events[0]; // another effect before the one that is there, and a send that goes
    after.effects.insert(after.effects.begin(), defaultEffect(EffectKind::Tremolo));
    after.effects[0].id = "shake";
    after.sends.clear();
    t = apply(after, 1);
    CHECK(lost.empty() && t.effects.size() == 2 && t.effects[0].id == "shake" && t.effects[1].values[1] == -6.0f && t.sends.size() == 1 && t.sends[0].bus == "cave");
    t = apply(after, 2);
    CHECK(lost.empty() && t.effects.size() == 1 && t.effects[0].id == "shake");
}

void testMusicMarkers() {
    const std::string head = "@format audio-events 3\n\n";
    const EventFile f = clean(head + "music song\nstems a.ogg\nmarker drop 32.5\nbpm 96\nmarker again-2 0.1\nmarker late -1\n");
    const MusicDef& m = f.music[0];
    CHECK(m.markers.size() == 3 && m.markers[0].name == "drop" && m.markers[0].at == 32.5f && m.markers[1].name == "again-2" && m.markers[1].at == 0.1f && m.markers[2].at == -1.0f);
    const std::string text = writeEvents(f);
    CHECK(eventsFormatOf(f) == 3 && contains(text, "@format audio-events 3\n"));
    CHECK(blockOf(text + "\n", "music song") == "music song\nstems a.ogg\nbpm 96\nmarker drop 32.5\nmarker again-2 0.1\nmarker late -1\n"); // the old keys as ever, then these in the order of the file
    CHECK(writeEvents(clean(text)) == text);
    // Without one it stays what older readers know
    EventFile plain = f;
    plain.music[0].markers.clear();
    CHECK(eventsFormatOf(plain) == 2 && contains(writeEvents(plain), "@format audio-events 2\n"));

    std::vector<ParseMessage> messages;
    const EventFile bad = parsed("music song\nmarker a 1\nmarker a 2\nmarker b\nmarker send 1\nmarker c soon\nmarker x.y 1\nmarker d 3\n", &messages);
    CHECK(messages.size() == 5 && bad.music[0].markers.size() == 2 && bad.music[0].markers[0].at == 1.0f && bad.music[0].markers[1].name == "d");
    for (const ParseMessage& p : messages) CHECK(p.error);
    CHECK(!messages.empty() && contains(messages[0].text, "duplicate marker 'a'") && messages[0].line == 3);

    // Markers nothing reaches
    const std::string file = "mkaudio_f_second.wav";
    CHECK(writeWav(file, 1.0, 440.0));
    EventFile check = clean("music song\nstems x\nmarker in 0.9\nmarker out 1.5\nmarker before -0.1\n\n"
                            "event plain\nclips x\npitch 0.5\nmarker in 0.9\nmarker out 1\n\n"                          // it goes by the audio, whatever the pitch
                            "event cut\nclip c x\nc.from 0.25\nc.to 0.5\nmarker in 0.2\nmarker out 0.25\n\n"
                            "event timed\nlength 3\ntrack t\nclip c x\nc.in t\nmarker in 2.9\nmarker out 3.1\n");
    resolveClips(check, [&](const std::string&) { return file; });
    std::vector<std::string> outside;
    for (const Problem& p : checkEvents(check))
        if (p.issue == Issue::MarkerOutside && !p.error) outside.push_back(p.kind + " " + p.name + ": " + p.detail);
    CHECK(outside == std::vector<std::string>({"music song: out at 1.50 s", "music song: before at -0.10 s", "event plain: out at 1.00 s", "event cut: out at 0.25 s", "event timed: out at 3.10 s"}));
    std::remove(file.c_str());
}

const char* const kBattle = "music battle\nstems a.ogg b.ogg\nbpm 96\ntempo 48 140 3\ntempo 60 97.3\nmarker drop 32.5\nsection intro 0\nsection a 8\nsection b 24 48\n"
                            "parameter threat\nthreat.state calm 0\nthreat.state boss 1\nstem choir sounds/my choir.wav\nchoir.volume 0.8\nchoir.in voices\nchoir.fade 0\n"
                            "stem solo solo.wav\nsolo.weight 2\nsolo.chance 0.5\ngroup voices random\nvoices.count 2\nvoices.every play\nvoices.avoid 0\n"
                            "curve threat choir.volume 0:0 1:1:smooth\njump a b at bar if threat = boss and threat >= 0.5 chance 0.25 keep fade 0.1 fill drum_roll 2\njump * stop at drop\njump b b\n"
                            "enter explore at bar land same out 1 in 0\nenter boss.phase2 land section a\nenter * land marker drop fill drum_roll 1.5\nstingerDuck 0.5\nstingerAttack 0.1\nstingerRelease 1\n";

void testSpaceLines() {
    const std::string materials = "material wood volume 0.35 lowpass 1200\nmaterial glass volume 0.7\nmaterial default\n";
    const std::string bell = "event bell\nclips a\nvolume 1\nsize 2.5\nconeInner 90\nconeOuter 180\nconeVolume 0.3\nconeLowpass 1500\nparameter p\ncurve p flat 0:0 1:1\ncurve p spread 0:0 1:360\n";
    const EventFile f = clean("@format audio-events 3\n\n" + materials + "\nmixbus sfx\nsub 0.4\n\n" + bell);
    const EventDef& e = f.events[0];
    CHECK(f.materials.size() == 3 && f.materials[0].name == "wood" && f.materials[1].lowpass == 20000.0f && f.materials[2].volume == 0.0f && f.buses[0].sub == 0.4f);
    CHECK(e.size == 2.5f && e.coneInner == 90.0f && e.coneOuter == 180.0f && e.coneVolume == 0.3f && e.coneLowpass == 1500.0f && e.curves.size() == 2);
    const std::string text = writeEvents(f);
    CHECK(text.find(materials) != std::string::npos && contains(blockOf(text, "mixbus sfx"), "sub 0.4\n") && contains(blockOf(text, "event bell"), "size 2.5\nconeInner 90\nconeOuter 180\nconeVolume 0.3\nconeLowpass 1500\n"));
    CHECK(writeEvents(clean(text)) == text);
    for (const char* one : {"material a\n", "mixbus sfx\nsub 1\n", "event a\nsize 1\n", "event a\nconeInner 90\n"}) CHECK(eventsFormatOf(clean(one)) == 3);
}

void testDialogueLines() {
    const std::string hurt = "event hurt\nclips voices/guard/hurt.wav\nsubtitle line.hurt\ndialogue greet\nspeaker guard\nmouth true\nif health < 0.3 and situation = combat\ncue 2.4 line.hurt.2\ncue 2.9 - en\n";
    const EventFile f = clean("@format audio-events 3\n\n" + hurt);
    const EventDef& e = f.events[0];
    CHECK(e.dialogue == "greet" && e.speaker == "guard" && e.mouth && e.conditions.size() == 2 && e.cues.size() == 2);
    CHECK(e.conditions[0].param == "health" && e.conditions[0].op == Compare::Less && e.conditions[0].value == "0.3" && e.conditions[1].op == Compare::Equal && e.conditions[1].value == "combat");
    CHECK(e.cues[0].seconds == 2.4f && e.cues[0].key == "line.hurt.2" && e.cues[0].language.empty() && e.cues[1].key == "-" && e.cues[1].language == "en");
    const std::string text = writeEvents(f);
    CHECK(eventsFormatOf(f) == 3 && blockOf(text, "event hurt") == hurt && writeEvents(clean(text)) == text);
    for (const char* one : {"dialogue a", "speaker a", "mouth true", "if a = 1", "cue 1 b"}) CHECK(eventsFormatOf(clean("event a\n" + std::string(one) + "\n")) == 3);
    CHECK(eventsFormatOf(clean("event a\nsubtitle x\nsubtitleSeconds 3\nlineWait 1\npriority 3\n")) == 2);
    CHECK(clean("event a\nif a = 1\nif b != two\n").events[0].conditions.size() == 2); // all of them

    // What a preset has stays until an event says otherwise
    const std::string made = "@format audio-events 3\n\npreset p\nspeaker guard\nif a = 1\ncue 1 x\n\nevent same\nbase p\n\nevent none\nbase p\nnone if\nnone cue\n\nevent own\nbase p\nif b >= -2.5\ncue 2 y\ncue 3 z\n";
    const EventFile m = clean(made);
    CHECK(m.events[0].speaker == "guard" && m.events[0].conditions.size() == 1 && m.events[0].cues.size() == 1 && m.events[1].conditions.empty() && m.events[1].cues.empty());
    CHECK(m.events[2].conditions.size() == 1 && m.events[2].conditions[0].value == "-2.5" && m.events[2].cues.size() == 2 && m.events[2].cues[1].key == "z");
    const std::string again = writeEvents(m);
    CHECK(blockOf(again, "event same") == "event same\nbase p\n" && blockOf(again, "event none") == "event none\nbase p\nnone if\nnone cue\n" && blockOf(again, "event own") == "event own\nbase p\nif b >= -2.5\ncue 2 y\ncue 3 z\n");

    // One edit for several events
    EventFile edit = m;
    EventDef after = edit.events[2];
    after.conditions[0].value = "7";
    after.cues[0].seconds = 1.5f;
    std::vector<std::string> lost;
    applyChange(edit, edit.events[2], after, edit.events[0], &lost);
    CHECK(edit.events[0].conditions.size() == 1 && edit.events[0].conditions[0].value == "7" && edit.events[0].cues[0].key == "x" && lost.size() == 1);

    // A line with a word that is wrong isn't there at all
    std::vector<ParseMessage> messages;
    const std::vector<std::string> wrong = {"if", "if a", "if a = 1 and", "if a = 1 or b = 2", "if a == 1", "if a.b = 1", "if a = 1 b = 2", "cue 1", "cue x y", "cue 1 a b c", "cue 1 a!"};
    std::string lines = "event bad\n";
    for (const std::string& l : wrong) lines += l + "\n";
    const EventFile bad = parsed(lines, &messages);
    CHECK(messages.size() == wrong.size() && std::all_of(messages.begin(), messages.end(), [](const ParseMessage& p) { return p.error; }) && bad.events[0].conditions.empty() && bad.events[0].cues.empty());

    std::vector<ConditionDef> conditions;
    std::string error;
    CHECK(parseConditions(" a = 1  and b<c = x ", conditions, error) == false && conditions.empty() && !error.empty());
    CHECK(parseConditions("a = 1 and b <= x", conditions, error) && conditions.size() == 2 && error.empty() && !parseConditions("", conditions, error));

    CHECK(voicePath("voices/a.wav", "en") == "voices/en/a.wav" && voicePath("voices/guard/a b.wav", "pt-BR") == "voices/pt-BR/guard/a b.wav");
    CHECK(voicePath("voices/a.wav", "") == "voices/a.wav" && voicePath("sounds/voices/a.wav", "en") == "sounds/voices/a.wav" && voicePath("voices.wav", "en") == "voices.wav");
}

void testCompress() {
    const EventFile f = clean("@format audio-events 3\n\npreset p\ncompress opus 32\n\nevent a\nbase p\n\nevent b\nbase p\ncompress auto\n\nevent c\ncompress none\n\nevent d\ncompress vorbis  10\n");
    CHECK(f.events[0].compress == "opus 32" && f.events[1].compress.empty() && f.events[2].compress == "none" && f.events[3].compress == "vorbis 10");
    const std::string text = writeEvents(f);
    CHECK(blockOf(text, "event a") == "event a\nbase p\n" && blockOf(text, "event b") == "event b\nbase p\ncompress auto\n" && blockOf(text, "event d") == "event d\ncompress vorbis 10\n" && writeEvents(clean(text)) == text);
    CHECK(eventsFormatOf(clean("event a\ncompress none\n")) == 3 && eventsFormatOf(clean("event a\ncompress auto\n")) == 2);
    for (const char* bad : {"opus", "opus 8", "opus 300", "vorbis 0", "vorbis 11", "vorbis x", "none 3", "mp3 128", "vorbis 5 5"}) {
        std::vector<ParseMessage> messages;
        const EventFile b = parsed("event a\ncompress none\ncompress " + std::string(bad) + "\n", &messages);
        CHECK(messages.size() == 1 && messages[0].error && b.events[0].compress == "none");
    }

    // Two wishes for one clip, and names in the code
    EventFile clash = clean("event a\nclips x.wav\ncompress opus 32\n\nevent b\nclips x.wav\ncompress none\n\nevent c\nclips x.wav\n\nevent d\nclips y.wav\ncompress none\n\nmusic song\nstems loop.opus\n");
    resolveClips(clash, [](const std::string& name) { return name; });
    CheckOptions options;
    options.played = {{"d", PlayedKind::Event, 3, false, true, false, "src/A.cpp"}, {"push", PlayedKind::Event, 41, false, true, false, "src/Push.cpp"}, {"a", PlayedKind::Event, 5, false, false, false, "x.scene"},
                      {"lost", PlayedKind::Music, 7, false, true, false, "src/A.cpp"}};
    const auto found = [&](Issue issue) {
        std::string out;
        for (const Problem& p : checkEvents(clash, options))
            if (p.issue == issue) out += p.kind + "/" + p.name + "/" + p.detail + (p.error ? "! " : " ");
        return out;
    };
    CHECK(found(Issue::CompressClash) == "event/b/x.wav (a: opus 32, b: none) " && found(Issue::UnknownPlayed).empty() && found(Issue::NeverPlayed).empty());
    CHECK(contains(found(Issue::UnreadableClip), "music/song/loop.opus! "));
    options.code = true;
    CHECK(found(Issue::UnknownPlayed) == "event//push (src/Push.cpp:41) music//lost (src/A.cpp:7) " && found(Issue::NeverPlayed) == "event/b/b event/c/c ");
}

void testMusicLines() {
    const std::string head = "@format audio-events 3\n\n";
    const EventFile f = clean(head + kBattle + "\nmusic night\ntracks battle battle\norder shuffle\ngap 0.5\nrepeats 3\n");
    const MusicDef& m = f.music[0];
    CHECK(m.stems.size() == 2 && m.tempos.size() == 2 && m.tempos[0].beats == 3 && m.tempos[1].beats == 0 && m.sections.size() == 3 && m.sections[1].to == 0.0f && m.sections[2].to == 48.0f);
    CHECK(m.params.size() == 1 && m.params[0].states.size() == 2 && m.curves.size() == 1 && m.curves[0].target == "choir.volume");
    CHECK(m.stemItems.size() == 2 && m.stemItems[0].clip.name == "sounds/my choir.wav" && m.stemItems[0].fade == 0.0f && m.stemItems[1].fade == -1.0f && m.stemItems[1].chance == 0.5f);
    CHECK(m.groups.size() == 1 && m.groups[0].count == 2 && m.groups[0].everyPlay && m.groups[0].avoid == 0);
    CHECK(m.jumps.size() == 3 && m.jumps[0].at == "bar" && m.jumps[0].conditions.size() == 2 && m.jumps[0].conditions[1].op == Compare::GreaterEqual && m.jumps[0].keep);
    CHECK(m.jumps[0].fill.event == "drum_roll" && m.jumps[0].fill.beats == 2.0f && m.jumps[1].to == "stop" && m.jumps[1].at == "drop" && m.jumps[2].at == "end" && m.jumps[2].fade == 0.005f);
    CHECK(m.enters.size() == 3 && m.enters[0].land == LandKind::Same && m.enters[0].out == 1.0f && m.enters[0].in == 0.0f && m.enters[1].at.empty() && m.enters[1].out < 0.0f && m.enters[2].landName == "drop");
    CHECK(m.stingerDuck == 0.5f && f.music[1].tracks.size() == 2 && f.music[1].order == Container::Shuffle && f.music[1].gap == 0.5f && f.music[1].repeats == 3);
    const std::string text = writeEvents(f);
    CHECK(eventsFormatOf(f) == 3 && blockOf(text, "music battle") == kBattle); // in the order it is documented in
    CHECK(writeEvents(clean(text)) == text);
    // A line may name what is declared further down
    const EventFile turned = clean(head + "music x\nstems a\njump b b if p = high\ns.volume 0.5\np.state high 1\ncurve p s.volume 0:0 1:1\nsection b 1\nstem s c.wav\nparameter p\n");
    CHECK(turned.music[0].stemItems[0].volume == 0.5f && turned.music[0].params[0].states.size() == 1 && turned.music[0].jumps.size() == 1);
    // Without them a file stays what older readers know
    CHECK(eventsFormatOf(clean("music x\nstems a\nbpm 90\nloopStart 1\n")) == 2);

    // A line with a word that is wrong isn't there at all
    std::vector<ParseMessage> messages;
    const std::vector<std::string> wrong = {"jump a b at", "jump a b if threat boss", "jump a b if threat = boss or x = 1", "jump a b soon", "jump end b", "jump a start", "enter * land", "enter * land same same",
                                            "enter * out -1", "section bar 1", "section a", "marker end 1", "tempo 4", "tempo x 120", "stem x.y a.wav", "group g blend", "group g", "order blend", "gap soon", "parameter p 1"};
    std::string lines = "music bad\nstems a\n";
    for (const std::string& l : wrong) lines += l + "\n";
    const EventFile bad = parsed(lines + "section a 1\nsection a 2\nstem p a.wav\ngroup p random\np.every bar\np.volume 2\nq.volume 1\np.speed 1\n", &messages);
    size_t errors = 0;
    for (const ParseMessage& p : messages) errors += p.error ? 1 : 0;
    CHECK(errors == wrong.size() + 2 && messages.size() == errors + 3); // the names used twice; keys nothing has are only warnings
    const MusicDef& b = bad.music[0];
    CHECK(b.jumps.empty() && b.enters.empty() && b.tempos.empty() && b.markers.empty() && b.groups.empty() && b.params.empty() && b.sections.size() == 1 && b.stemItems.size() == 1 && b.stemItems[0].volume == 2.0f);
}

void testMusicChecks() {
    const std::string second = "mkaudio_f_one.wav", bar = "mkaudio_f_bar.wav";
    CHECK(writeWav(second, 1.0, 440.0) && writeWav(bar, 8.0, 440.0));
    const auto found = [&](const std::string& text) {
        EventFile f = clean(text + "\nevent roll\nclips one\n");
        resolveClips(f, [&](const std::string& name) { return name == "one" ? second : name == "bar" ? bar : std::string(); });
        std::vector<std::string> out;
        for (const Problem& p : checkEvents(f))
            if (p.kind == "music") out.push_back(std::string(p.error ? "! " : "") + p.name + ": " + p.detail + " #" + std::to_string(static_cast<int>(p.issue)));
        return out;
    };
    const auto has = [&](const std::vector<std::string>& all, Issue issue, const std::string& what) {
        const bool there = std::find(all.begin(), all.end(), what + " #" + std::to_string(static_cast<int>(issue))) != all.end();
        if (!there)
            for (const std::string& s : all) std::printf("  %s\n", s.c_str());
        return there;
    };
    // 120 beats a minute: a bar is 2 s
    CHECK(found("music song\nstems bar\nsection a 0\nsection b 2\nsection c 6\nmarker m 1\nparameter p\np.state on 1\njump a c at m if p = on fill roll 2\njump b b\nenter * land section b\n\nmusic list\ntracks song\n").empty()); // it can end by c
    std::vector<std::string> all = found("music song\nstems bar\nsection a 0 1.5\nsection b 1 4\nsection c 5 4\nsection d 6 8\njump a a\njump a d\njump x b\njump a y at z\njump b b at end if p = 1 fill gone 1\njump b a at bar fill roll 4\n"
                                         "enter * at beat\nenter *\nenter gone\nenter other.x\nenter other at nowhere land marker q\ntempo 3 0\n\nmusic other\nstems bar\n");
    CHECK(has(all, Issue::SectionOverlap, "song: a, b") && has(all, Issue::SectionRange, "! song: c") && has(all, Issue::SectionBars, "song: a") && has(all, Issue::JumpHidden, "song: a -> d"));
    CHECK(has(all, Issue::UnknownSection, "! song: x") && has(all, Issue::UnknownSection, "! song: y") && has(all, Issue::UnknownSection, "! song: z") && has(all, Issue::UnknownSection, "! song: q"));
    CHECK(has(all, Issue::UnknownSection, "! song: other.x") && has(all, Issue::UnknownSection, "! song: nowhere") && has(all, Issue::UnknownTrack, "! song: gone") && has(all, Issue::JumpHidden, "song: *"));
    CHECK(has(all, Issue::UnknownSource, "song: p") && has(all, Issue::UnknownFill, "! song: b -> b: gone") && has(all, Issue::FillLength, "song: b -> a: roll") && has(all, Issue::TempoOrder, "! song: 3"));
    all = found("music song\nsection a 0 4\nsection b 4 6\nsection c 6\njump a a\nstem s bar\nstem t bar\nt.in nobody\ngroup g random\nparameter p\np.min 0\np.max 1\np.default 2\ncurve p u.volume 1:0 0:1\ncurve q s.volume 0:0 1:1\n\n"
                "music list\ntracks song list nothing\n\nmusic none\nbpm 100\n");
    CHECK(has(all, Issue::NeverReached, "song: b") && has(all, Issue::NeverReached, "song: c") && has(all, Issue::UnknownParent, "! song: t") && has(all, Issue::EmptyGroup, "song: g"));
    CHECK(has(all, Issue::ParamRange, "song: p") && has(all, Issue::UnknownTarget, "song: u.volume") && has(all, Issue::CurveOrder, "song: p -> u.volume") && has(all, Issue::UnknownSource, "song: q"));
    CHECK(has(all, Issue::PlaylistLoop, "! list: list") && has(all, Issue::UnknownTrack, "! list: nothing") && has(all, Issue::NeverEnds, "list: song") && has(all, Issue::NoClips, "! none: "));
    // What comes after the end of a loop is never reached
    all = found("music song\nstems bar\nloopStart 2\nloopEnd 6\nmarker in 5\nmarker out 7\n");
    CHECK(all.size() == 1 && has(all, Issue::MarkerOutside, "song: out at 7.00 s"));
    for (const std::string& file : {second, bar}) std::remove(file.c_str());
}

} // namespace

void formatTests() {
    testFormat2Unchanged();
    testFormat2Sound();
    testFormat3RoundTrip();
    testPresets();
    testOwnPartsWin();
    testFormat3Bad();
    testStructureChecks();
    testClipParts();
    testCurveValue();
    testListKeys();
    testApplyChange();
    testMixingLines();
    testMixingBad();
    testMixingChecks();
    testApplyMixing();
    testMusicMarkers();
    testSpaceLines();
    testDialogueLines();
    testCompress();
    testMusicLines();
    testMusicChecks();
    testDamagedFiles();
    testBigFile();
}
