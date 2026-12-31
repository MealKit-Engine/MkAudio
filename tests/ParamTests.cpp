// Parameters, modulators, curves and groups as they sound, and that events without them stay on the plain path
#include "Format2Golden.h"
#include "TestKit.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"

#include "../tool/Shorthand.h"
#include "../src/Program.h" // whether an event has one, and how many were made

#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kEvents = std::string(MKAUDIO_TESTS_DIR) + "/golden/format3.events", kGolden3 = std::string(MKAUDIO_TESTS_DIR) + "/golden/format3.golden";
constexpr float kFull = 16000.0f / 32768.0f; // peak of writeWav's sines

// Clips of these tests: a long 1000 Hz tone, and short tones told apart by their pitch
const char* const kTone = "mkaudio_p_tone.wav";
std::string clipFile(const std::string& name) { return name == "tone" ? kTone : "mkaudio_p_" + name + ".wav"; }

std::vector<EventDef> events(const std::string& text) {
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\n" + text, f, &messages) && messages.empty());
    for (const ParseMessage& m : messages) std::printf("  line %u: %s\n", m.line, m.text.c_str());
    resolveClips(f, clipFile);
    return f.events;
}

float value(const Mixer& mixer, Handle h, const char* name) {
    std::vector<ValueInfo> all;
    mixer.values(h, all);
    for (const ValueInfo& v : all)
        if (v.name == name) return v.value;
    CHECK(false);
    return -1.0f;
}

// Peak of each 10 ms
std::vector<float> envelope(const std::vector<float>& s) {
    std::vector<float> out;
    for (size_t at = 0; at + 480 <= s.size(); at += 480) {
        float peak = 0.0f;
        for (size_t i = at; i < at + 480; ++i) peak = std::fmax(peak, std::fabs(s[i]));
        out.push_back(peak);
    }
    return out;
}

void testCurves() {
    Quiet q;
    q.mixer.setEvents(events("event e\nspatial false\nclips tone\nloop true\nparameter x\nx.max 10\n"
                             "curve x volume 0:0.2 5:1 10:0.5\ncurve x pitch 0:1 5:1 10:2\n\n"
                             "event dark\nspatial false\nclips tone\nloop true\nparameter x\ncurve x lowpass 0:0 1:100\n\n"
                             "event twice\nspatial false\nclips tone\nloop true\nparameter x\nparameter y\ncurve x volume 0:0.5 1:1\ncurve y volume 0:0.5 1:1\n"));
    const auto play = [&](const char* event, std::initializer_list<Param> params) {
        q.mixer.stopAll();
        q.mixer.play2D(event, params);
        return renderLeft(q.mixer, 0.3);
    };
    CHECK(closeTo(peakOf(play("e", {{"x", 0.0f}}), 0.1, 0.3), 0.2 * kFull, 0.005));
    CHECK(closeTo(peakOf(play("e", {{"x", 2.5f}}), 0.1, 0.3), 0.6 * kFull, 0.005));
    CHECK(closeTo(peakOf(play("e", {{"x", 5.0f}}), 0.1, 0.3), kFull, 0.005));
    const std::vector<float> high = play("e", {{"x", 7.5f}});
    CHECK(closeTo(peakOf(high, 0.1, 0.3), 0.75 * kFull, 0.01) && closeTo(hzOf(high, 0.1, 0.3), 1500.0, 5.0));
    CHECK(closeTo(peakOf(play("e", {{"x", 99.0f}}), 0.1, 0.3), 0.5 * kFull, 0.01)); // stays in its range
    CHECK(closeTo(peakOf(play("dark", {}), 0.1, 0.3), kFull, 0.01) && peakOf(play("dark", {{"x", 1.0f}}), 0.1, 0.3) < 0.02f * kFull);
    CHECK(closeTo(peakOf(play("twice", {}), 0.1, 0.3), 0.25 * kFull, 0.005)); // two on one target multiply
}

void testParams() {
    Quiet q;
    q.mixer.setEvents(events("event e\nspatial false\nclips tone\nloop true\n"
                             "parameter x\nx.min 1\nx.max 3\nx.default 2\nx.speed 2\nparameter wet\nwet.state dry 0\nwet.state damp 0.5\nwet.state soaked 1\n"
                             "curve x pitch 1:1 3:2\ncurve wet volume 0:1 1:0.1\n\n"
                             "event short\nspatial false\nclips tone\nloop true\nparam p\nparamMin 0\nparamMax 4\nvolumeAtMin 0\nvolumeAtMax 1\n\n"
                             "event both\nspatial false\nclips tone\nloop true\nparam p\nparameter p\np.max 4\np.speed 4\nvolumeAtMin 0\nvolumeAtMax 1\n"));
    Mixer& m = q.mixer;
    Handle h = m.play2D("e");
    std::vector<ValueInfo> all;
    m.values(h, all);
    CHECK(all.empty()); // not before the first update
    frame(m);
    m.values(h, all);
    CHECK(all.size() == 2 && all[0].name == "x" && all[0].value == 2.0f && all[1].name == "wet" && all[1].value == 0.0f && all[0].kind == ValueKind::Parameter);

    // 2 units a second, inside the range: 0.5 s to the top
    m.setParam(h, "x", 50.0f);
    std::vector<float> s = renderLeft(m, 0.25);
    CHECK(closeTo(value(m, h, "x"), 2.5, 0.001));
    s = renderLeft(m, 0.5);
    CHECK(value(m, h, "x") == 3.0f && closeTo(hzOf(s, 0.35, 0.5), 2000.0, 10.0));
    m.setParam(h, "x", -5.0f);
    renderLeft(m, 1.5);
    CHECK(value(m, h, "x") == 1.0f);
    m.setParam(h, "x", std::nanf("")); // no number: the last one stays
    m.setParam(h, "x", std::numeric_limits<float>::infinity());
    renderLeft(m, 1.0);
    CHECK(value(m, h, "x") == 1.0f);
    m.setParam(h, "x", 2.0f);
    renderLeft(m, 0.6);
    CHECK(value(m, h, "x") == 2.0f);

    // States: on the sound, for all, at the play; unknown ones are ignored
    m.setGlobalParam("wet", "soaked");
    frame(m);
    CHECK(value(m, h, "wet") == 1.0f);
    m.setParam(h, "wet", "damp");
    frame(m);
    CHECK(value(m, h, "wet") == 0.5f);
    m.setParam(h, "wet", "flooded"); // no such state: the last value stays, and the log says so once
    m.setParam(h, "wet", "flooded");
    frame(m);
    CHECK(value(m, h, "wet") == 0.5f);
    const auto told = [&](const char* text) { return std::count_if(q.log.begin(), q.log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; }); };
    CHECK(told("wet has no state flooded") == 1);
    m.setParam(h, "wet", 0.25f);
    frame(m);
    CHECK(value(m, h, "wet") == 0.25f);
    h = m.play2D("e", {stateParam("wet", "damp"), {"x", 3.0f}});
    frame(m);
    CHECK(value(m, h, "wet") == 0.5f && value(m, h, "x") == 3.0f); // starts at its value, however slow
    m.stopAll();

    // The short form: as before, and moving when the event declares the parameter
    h = m.play2D("short", {{"p", 2.0f}});
    CHECK(closeTo(peakOf(renderLeft(m, 0.2), 0.1, 0.2), 0.5 * kFull, 0.005) && value(m, h, "p") == 2.0f);
    m.stopAll();
    h = m.play2D("both", {{"p", 2.0f}});
    CHECK(closeTo(peakOf(renderLeft(m, 0.2), 0.1, 0.2), 0.5 * kFull, 0.005));
    m.setParam(h, "p", 4.0f);
    renderLeft(m, 0.25);
    CHECK(closeTo(value(m, h, "p"), 3.0, 0.001));
}

void testBuiltIns() {
    Quiet q;
    q.mixer.setEvents(events("event e\nclips tone\nloop true\nminDistance 100\nmaxDistance 200\nocclusionLowpass 0\n"
                             "parameter far\nfar.max 100\nfar.source distance\nparameter side\nside.max 180\nside.source angle\n"
                             "parameter fast\nfast.max 100\nfast.source speed\ncurve far lowpass 0:20000 50:100\n"));
    Mixer& m = q.mixer;
    m.setListener({0, 0, 0}, {0, 0, 2});
    Handle h = m.play("e", {0, 0, 1});
    std::vector<float> s = renderLeft(m, 0.3);
    const float near = peakOf(s, 0.1, 0.3);
    CHECK(value(m, h, "far") == 1.0f && value(m, h, "side") == 0.0f && value(m, h, "fast") == 0.0f);
    m.setPosition(h, {0, 0, 50});
    renderLeft(m, 0.3); // still inside minDistance: only the lowpass changes
    s = renderLeft(m, 0.3);
    CHECK(value(m, h, "far") == 50.0f && near > 0.1f && peakOf(s, 0.1, 0.3) < near * 0.05f);
    m.setPosition(h, {3, 0, 0});
    frame(m);
    CHECK(closeTo(value(m, h, "side"), 90.0, 0.01));
    m.setPosition(h, {0, 0, -3});
    frame(m);
    CHECK(closeTo(value(m, h, "side"), 180.0, 0.05));
    float x = 0.0f;
    renderLeft(m, 0.5, [&](int) { m.setPosition(h, {x += 0.5f, 0, 0}); }); // 30 m/s
    CHECK(closeTo(value(m, h, "fast"), 30.0, 0.5));
    m.setParam(h, "far", 7.0f); // the game's value (a preview) wins
    m.setGlobalParam("side", 10.0f); // but not one for all sounds
    frame(m);
    CHECK(value(m, h, "far") == 7.0f && value(m, h, "side") != 10.0f);
    h = m.play2D("e");
    frame(m);
    CHECK(value(m, h, "far") == 0.0f && value(m, h, "side") == 0.0f && value(m, h, "fast") == 0.0f);
}

void testModulators() {
    // Shapes
    CHECK(closeTo(lfoValue(LfoShape::Sine, 0.0), 0.5, 1e-6) && closeTo(lfoValue(LfoShape::Sine, 3.25), 1.0, 1e-6) && closeTo(lfoValue(LfoShape::Sine, 0.75), 0.0, 1e-6));
    CHECK(lfoValue(LfoShape::Triangle, 0.0) == 0.0f && lfoValue(LfoShape::Triangle, 0.5) == 1.0f && lfoValue(LfoShape::Triangle, 0.75) == 0.5f);
    CHECK(lfoValue(LfoShape::Square, 0.2) == 1.0f && lfoValue(LfoShape::Square, 0.6) == 0.0f && lfoValue(LfoShape::Saw, 5.25) == 0.25f);
    float low = 1.0f, high = 0.0f;
    for (int i = 0; i < 200; ++i) {
        const float v = lfoValue(LfoShape::Random, i + 0.1, 3);
        CHECK(v == lfoValue(LfoShape::Random, i + 0.9, 3) && v >= 0.0f && v < 1.0f);
        low = std::fmin(low, v);
        high = std::fmax(high, v);
    }
    CHECK(low < 0.05f && high > 0.95f && lfoValue(LfoShape::Random, 1.0, 3) != lfoValue(LfoShape::Random, 1.0, 4));

    // Smooth random starts each cycle at the value random steps have, and goes on to the next one without a jump
    for (int i = 0; i < 20; ++i) {
        CHECK(closeTo(lfoValue(LfoShape::Noise, i + 0.0, 3), lfoValue(LfoShape::Random, i + 0.0, 3), 1e-6));
        CHECK(closeTo(lfoValue(LfoShape::Noise, i + 0.9999, 3), lfoValue(LfoShape::Noise, i + 1.0, 3), 1e-3));
    }

    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(events("event wave\nspatial false\nclips tone\nloop true\nmodulator w lfo\nw.rate 4\nw.shape triangle\ncurve w volume 0:0 1:1\n\n"
                       "event life\nspatial false\nclips tone\nloop true\nmodulator a adsr\na.attack 0.2\na.decay 0.2\na.sustain 0.5\na.release 0.3\ncurve a volume 0:0 1:1\n\n"
                       "event once\nspatial false\nclips low\nmodulator a adsr\na.attack 0.05\ncurve a volume 0:0 1:1\n\n"
                       "event late\nspatial false\nclips tone\nloop true\ndelay 0.5\nmodulator a adsr\na.attack 0.2\ncurve a volume 0:0 1:1\n\n"
                       "event noise\nspatial false\nclips tone\nloop true\nbus voice\n\n"
                       "event ear\nspatial false\nclips tone\nloop true\nbus ui\nvolume 0\nmodulator f follower\nf.bus voice\nf.min -40\nf.max 0\nf.attack 0\nf.release 0.1\ncurve f volume 0:1 1:0\n"));
    m.play2D("wave");
    std::vector<float> s = renderLeft(m, 2.0);
    m.stopAll();
    const std::vector<float> env = envelope(s);
    int rises = 0;
    for (size_t i = 1; i < env.size(); ++i) rises += env[i - 1] < 0.5f * kFull && env[i] >= 0.5f * kFull;
    CHECK(rises == 8); // 4 a second
    // No steps: a 1000 Hz tone moves at most this much from sample to sample, and the volume adds a little
    float step = 0.0f;
    for (size_t i = 1; i < s.size(); ++i) step = std::fmax(step, std::fabs(s[i] - s[i - 1]));
    CHECK(step < kFull * 0.1309f * 1.02f);

    Handle h = m.play2D("life");
    s = renderLeft(m, 0.7);
    CHECK(peakOf(s, 0.0, 0.01) < 0.05f && closeTo(peakOf(s, 0.1, 0.117), 0.5 * kFull, 0.05) && closeTo(peakOf(s, 0.19, 0.22), kFull, 0.04));
    CHECK(closeTo(peakOf(s, 0.5, 0.7), 0.5 * kFull, 0.01) && closeTo(value(m, h, "a"), 0.5, 1e-6));
    m.stop(h); // its release, although neither the call nor the event has a fade
    s = renderLeft(m, 0.4);
    CHECK(closeTo(peakOf(s, 0.14, 0.16), 0.25 * kFull, 0.03) && peakOf(s, 0.32, 0.4) == 0.0f && !m.playing(h));
    h = m.play2D("life");
    renderLeft(m, 0.5);
    m.stop(h);
    renderLeft(m, 0.05);
    m.stop(h, 0.05f); // stopped again, faster
    s = renderLeft(m, 0.1);
    CHECK(!m.playing(h) && peakOf(s, 0.08, 0.1) == 0.0f);

    h = m.play2D("once"); // silent at first, but not dropped as inaudible
    CHECK(peakOf(renderLeft(m, 0.15), 0.08, 0.15) > 0.9f * kFull && culls(m, "once", "inaudible") == 0);
    m.stopAll();
    m.play2D("late"); // the attack waits for the delay
    s = renderLeft(m, 0.8);
    CHECK(peakOf(s, 0.02, 0.49) == 0.0f && peakOf(s, 0.5, 0.51) < 0.2f * kFull && peakOf(s, 0.75, 0.8) > 0.95f * kFull); // (what the engine had mixed ahead of stopAll comes first)
    m.stopAll();

    // The follower: volume 0 keeps it off its own meter
    m.setEvents(events("event noise\nspatial false\nclips tone\nloop true\nbus voice\n\n"
                       "event ear\nspatial false\nclips high\nloop true\nbus ui\nmodulator f follower\nf.bus voice\nf.min -40\nf.max 0\nf.attack 0\nf.release 0.1\ncurve f volume 0:1 1:0.1\n"));
    const Handle ear = m.play2D("ear");
    renderLeft(m, 0.2);
    CHECK(value(m, ear, "f") == 0.0f);
    const Handle noise = m.play2D("noise");
    renderLeft(m, 0.1);
    CHECK(closeTo(value(m, ear, "f"), 1.0 + 20.0 * std::log10(kFull) / 40.0, 0.01));
    m.update(1.0 / 60.0);
    m.update(1.0 / 60.0); // nothing mixed in between: not silence
    CHECK(value(m, ear, "f") > 0.8f);
    m.stop(noise);
    renderLeft(m, 0.1);
    const float falling = value(m, ear, "f");
    CHECK(falling > 0.2f && falling < 0.5f);
    renderLeft(m, 0.8);
    CHECK(value(m, ear, "f") < 0.01f);
}

void testNested() {
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(events("event step\nspatial false\ncontainer switch\nparam ground\nparameter ground\nground.max 5\nground.state grass 0\nground.state wood 1\nground.state metal 2\n"
                       "group g random\ng.when grass\ng.clips low mid high\ngroup w sequence\nw.when wood\nw.clips c d\nw.volume 0.5\nclip m tone\nm.when metal\n\n"
                       "event engine\nspatial false\nloop true\nparam rpm\nparameter rpm\nrpm.max 8000\ngroup b blend\n"
                       "clip idle tone\nidle.in b\nidle.when 1000\nclip run tone\nrun.in b\nrun.when 5000\nrun.pitch 2\n\n"
                       "event own\nspatial false\nclips tone low\nclip far high\nfar.weight 0\nmodulator x lfo\ncurve x volume 0:1 1:1\n\n"
                       "event all\nspatial false\ncontainer layer\nclips low tone\nclip t mid\nt.loop true\n\n"
                       "event plainLayer\nspatial false\ncontainer layer\nclips low tone\n\n"
                       "event lane\nspatial false\ntrack t\nclip c tone\nc.in t\n"));
    const auto partsOf = [&](Handle h) {
        std::vector<PartInfo> parts;
        m.parts(h, parts);
        return parts;
    };
    const auto step = [&](const char* state) {
        const Handle h = m.play2D("step", {stateParam("ground", state)});
        frame(m);
        const std::vector<PartInfo> parts = partsOf(h);
        m.stopAll();
        return parts.size() == 1 ? parts[0] : PartInfo{};
    };
    std::string last;
    bool seen[3] = {};
    for (int i = 0; i < 40; ++i) {
        const PartInfo p = step("grass");
        CHECK(p.node == "g" && (p.clip == "low" || p.clip == "mid" || p.clip == "high") && p.clip != last); // not twice in a row
        last = p.clip;
        seen[p.clip == "low" ? 0 : p.clip == "mid" ? 1 : 2] = true;
        CHECK(step("wood").clip == (i % 2 ? "d" : "c")); // each group counts for itself
    }
    CHECK(seen[0] && seen[1] && seen[2] && step("metal").node == "m");
    const Handle none = m.play2D("step", {{"ground", 4.0f}});
    frame(m);
    CHECK(!m.playing(none) && culls(m, "step", "nothing picked") == 1);

    // Halfway between two clips both play at half volume
    Handle h = m.play2D("engine", {{"rpm", 3000.0f}});
    frame(m);
    CHECK(partsOf(h).size() == 2);
    std::vector<float> s = renderLeft(m, 0.3);
    CHECK(peakOf(s, 0.1, 0.3) > 0.8f * kFull && peakOf(s, 0.1, 0.3) < 1.01f * kFull);
    m.setParam(h, "rpm", 500.0f); // below the first: only it, at full volume
    s = renderLeft(m, 0.3);
    CHECK(closeTo(hzOf(s, 0.1, 0.3), 1000.0, 5.0) && closeTo(peakOf(s, 0.1, 0.3), kFull, 0.005));
    m.setParam(h, "rpm", 8000.0f);
    s = renderLeft(m, 0.3);
    CHECK(closeTo(hzOf(s, 0.1, 0.3), 2000.0, 10.0) && closeTo(peakOf(s, 0.1, 0.3), kFull, 0.01));
    m.stopAll();

    for (int i = 0; i < 20; ++i) { // the event's own clips and its parts are picked from together, by weight
        h = m.play2D("own");
        frame(m);
        const std::vector<PartInfo> parts = partsOf(h);
        CHECK(parts.size() == 1 && parts[0].node.empty() && parts[0].clip != last); // the part with weight 0 never
        if (!parts.empty()) last = parts[0].clip;
        m.stopAll();
    }
    h = m.play2D("all"); // the looping clip keeps it going
    renderLeft(m, 0.5);
    std::vector<VoiceInfo> voices;
    m.voices(voices);
    CHECK(partsOf(h).size() == 3 && m.playing(h) && voices.size() == 1 && voices[0].loop);
    m.stopAll();
    h = m.play2D("plainLayer");
    frame(m);
    CHECK(partsOf(h).size() == 2);
    m.stopAll();
    m.play2D("lane"); // tracks are in StructureTests.cpp
    frame(m);
    CHECK(culls(m, "lane", "missing clip") == 0 && m.stats().realVoices == 1);
}

// Going out of hearing and back, seeking, pausing, repeating: as plain events do
void testTransport() {
    Quiet q;
    Mixer& m = q.mixer;
    const std::string wave = "modulator w lfo\nw.rate 0\ncurve w volume 0:1 1:1\n";
    m.setEvents(events("event hum\nclips tone\nloop true\nmaxDistance 10\n" + wave + "\nevent slow\nspatial false\nclips tone\n" + wave +
                       "\nevent birds\nspatial false\nclips low mid\nrepeatMin 0.05\nrepeatMax 0.05\n" + wave + "\nevent fade\nspatial false\nclips tone\nfadeIn 0.2\n" + wave));
    Handle h = m.play("hum", {0, 0, 1});
    renderLeft(m, 0.3);
    double before = m.playhead(h).seconds;
    m.setPosition(h, {0, 0, 50});
    renderLeft(m, 0.5);
    CHECK(m.playing(h) && m.stats().virtualVoices == 1 && closeTo(m.playhead(h).seconds, before + 0.5, 0.05));
    m.setPosition(h, {0, 0, 1});
    renderLeft(m, 0.1);
    CHECK(m.stats().realVoices == 1 && closeTo(m.playhead(h).seconds, before + 0.6, 0.05));
    m.stopAll();

    h = m.play2D("slow");
    m.seek(h, 1.5); // before it starts
    frame(m);
    CHECK(closeTo(m.playhead(h).seconds, 1.5, 0.05) && closeTo(m.playhead(h).length, 2.0, 0.001));
    m.seek(h, 0.5);
    frame(m);
    m.pause(h);
    before = m.playhead(h).seconds;
    CHECK(peakOf(renderLeft(m, 0.2), 0.05, 0.2) == 0.0f && closeTo(m.playhead(h).seconds, before, 0.03) && m.playhead(h).paused);
    m.pause(h, false);
    CHECK(peakOf(renderLeft(m, 0.2), 0.05, 0.2) > 0.9f * kFull);
    m.seek(h, 1.9);
    renderLeft(m, 0.2);
    CHECK(!m.playing(h)); // ended

    h = m.play2D("birds");
    int plays = 0;
    bool waiting = true;
    for (int i = 0; i < 120; ++i) {
        frame(m);
        const Playhead p = m.playhead(h);
        plays += waiting && !p.waiting;
        waiting = p.waiting;
    }
    CHECK(m.playing(h) && plays > 6);
    m.stopAll();
    m.play2D("fade");
    const std::vector<float> s = renderLeft(m, 0.4);
    CHECK(peakOf(s, 0.0, 0.02) < 0.15f * kFull && closeTo(peakOf(s, 0.09, 0.1), 0.5 * kFull, 0.05) && peakOf(s, 0.25, 0.4) > 0.98f * kFull);
}

// An event that gets a parameter must not sound different: the same samples as long as nothing moves
void testSameAsPlain() {
    const char* const kinds[] = {"clips tone\n", "clips tone\nloop true\n", "clips tone\nloop true\nfadeIn 0.1\npitch 1.3\nvolumeRandom 0.3\npitchRandom 0.2\n",
                                 "clips tone\nfadeIn 0.1\ndelay 0.05\ndelayRandom 0.1\n", "clips low mid high\nweights 1 2 1\nrepeatMin 0.01\nrepeatMax 0.1\n",
                                 "clips low mid high\nrepeatMin 0.05\nrepeatMax 0.05\nvolumeRandom 0.2\n", "clips low mid high\ncontainer sequence\nrepeatMin 0\nrepeatMax 0.02\n",
                                 "clips low mid tone\ncontainer blend\nparam p\nloop true\n", "clips low mid gone\ncontainer layer\n",
                                 "clips low mid tone\ncontainer switch\nparam p\nparamMax 4\nlowpassAtMin 200\nlowpassAtMax 4000\nvolumeAtMin 0.2\npitchAtMax 2\n",
                                 "clips tone\nloop true\nfalloff inverse\ndoppler 1\n", "clips tone\nloop true\nstream true\n"};
    for (const char* kind : kinds)
        for (const bool flat : {true, false}) {
            const bool stream = std::strstr(kind, "stream") != nullptr;
            std::vector<float> sound[2];
            for (int twin = 0; twin < 2; ++twin) {
                const auto play = [&](std::chrono::milliseconds wait) {
                    Quiet q;
                    q.mixer.setEvents(events(std::string("event e\n") + kind + (twin ? "parameter other\ncurve other volume 0:1 1:0\n" : "")));
                    const std::initializer_list<Param> params = {{"p", 0.7f}};
                    const Handle h = flat ? q.mixer.play2D("e", params) : q.mixer.play("e", {3, 0, 5}, params);
                    float x = 3.0f;
                    return renderLeft(q.mixer, 1.0, [&](int) { q.mixer.setPosition(h, {x += stream ? 0.0f : 0.01f, 0, 5}); }, wait);
                };
                sound[twin] = stream ? steady(0.02, play) : play({});
            }
            float most = 0.0f, peak = 0.0f;
            // A looping stream seeks as it starts, and the thread that reads it may or may not manage that within the first chunk: then it is the same
            // sound up to an update later, so these are compared from their first sample on
            size_t start[2] = {0, 0};
            if (stream)
                for (int twin = 0; twin < 2; ++twin)
                    while (start[twin] < sound[twin].size() && sound[twin][start[twin]] == 0.0f) ++start[twin];
            for (size_t i = 0; i + std::max(start[0], start[1]) < sound[0].size(); ++i) {
                const float a = sound[0][start[0] + i], b = sound[1][start[1] + i];
                most = std::fmax(most, std::fabs(a - b));
                peak = std::fmax(peak, std::fabs(a));
            }
            // A changing distance is a changing volume of the event with these falloffs, and that ramps
            const float allowed = !flat && std::strstr(kind, "falloff") ? 0.002f : 1e-5f;
            CHECK(sound[0].size() == sound[1].size() && peak > 0.01f && most <= allowed);
            if (most > allowed) std::printf("  %s %s: differs by %g\n", flat ? "2D" : "3D", kind, static_cast<double>(most));
        }
}

// A streamed clip goes through the same slice
void testStreamed() {
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(events("event e\nspatial false\nclips mid\nstream true\nloop true\nparameter x\ncurve x volume 0:1 1:0.25\n"));
    const Handle h = m.play2D("e");
    frame(m);
    // Looping a file of 0.15 s: gaps would show as quiet 10 ms. The reader thread gets time (a stream is read while it plays)
    std::vector<float> s;
    for (int i = 0; i < 40; ++i) {
        const std::vector<float> more = renderLeft(m, 1.0 / 60.0);
        s.insert(s.end(), more.begin(), more.end());
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(m.playing(h) && peakOf(s, 0.3, 0.6) > 0.95f * kFull);
    m.setParam(h, "x", 1.0f);
    renderLeft(m, 0.05);
    CHECK(closeTo(peakOf(renderLeft(m, 0.05), 0.0, 0.05), 0.25 * kFull, 0.01));
}

// The event changes while it plays (a tool): values go on where they were, clips too
void testRedefined() {
    Quiet q;
    Mixer& m = q.mixer;
    const std::string head = "event e\nspatial false\nclips tone\nloop true\n", x = "parameter x\nx.speed 1\n";
    const auto playhead = [&](Handle h) { return m.playhead(h).seconds; };
    m.setEvents(events(head));
    const Handle h = m.play2D("e");
    renderLeft(m, 0.5);
    double at = playhead(h);
    m.setEvents(events(head + x + "curve x volume 0:0.5 1:1\n")); // plain → with a parameter
    CHECK(closeTo(peakOf(renderLeft(m, 0.2), 0.1, 0.2), 0.5 * kFull, 0.01) && closeTo(playhead(h), at + 0.2, 0.04));
    m.setParam(h, "x", 1.0f);
    renderLeft(m, 0.5);
    const float value_ = value(m, h, "x");
    at = playhead(h);
    m.setEvents(events(head + "modulator w lfo\n" + x + "curve x volume 0:1 1:1\ncurve x lowpass 0:50 1:50\n"));
    CHECK(value(m, h, "x") == value_ && peakOf(renderLeft(m, 0.4), 0.2, 0.4) < 0.05f && closeTo(playhead(h), at + 0.4, 0.04)); // a lowpass it didn't have
    m.setEvents(events("event e\nspatial false\nclips low mid\nloop true\n" + x)); // its clip is gone: another one plays
    renderLeft(m, 0.1);
    std::vector<PartInfo> parts;
    m.parts(h, parts);
    CHECK(m.playing(h) && parts.size() == 1 && parts[0].clip != "tone");
    m.setEvents(events(head)); // back to plain
    CHECK(peakOf(renderLeft(m, 0.2), 0.1, 0.2) > 0.95f * kFull && m.playing(h));

    // Parts by name, also when their order changes; one that is taken out goes silent
    m.stopAll();
    m.setEvents(events("event e\nspatial false\nloop true\ncontainer layer\nclip a tone\na.volume 0.5\nclip b tone\nb.volume 0.25\nb.pitch 2\n"));
    const Handle two = m.play2D("e");
    renderLeft(m, 0.2);
    m.setEvents(events("event e\nspatial false\nloop true\ncontainer layer\nclip z tone\nclip b tone\nb.volume 1\nb.pitch 2\n"));
    const std::vector<float> s = renderLeft(m, 0.2);
    m.parts(two, parts);
    CHECK(parts.size() == 1 && parts[0].node == "b" && closeTo(hzOf(s, 0.1, 0.2), 2000.0, 20.0) && closeTo(peakOf(s, 0.1, 0.2), kFull, 0.02));

    // Many changes in a row, also while paused, waiting or silent: nothing breaks
    const std::string shapes[] = {head, head + x, "event e\nspatial false\ncontainer blend\nclips low tone mid\n" + x, "event e\nspatial false\ncontainer switch\nclip a low\na.when 3\n",
                                  "event e\nspatial false\nclips low mid\nrepeatMin 0.01\nrepeatMax 0.02\n" + x, "event e\nspatial false\nclips gone\n" + x,
                                  "event e\nspatial false\ngroup g random\ng.clips low mid\ngroup k layer\nk.in g\nk.clips tone high\nmodulator w lfo\nw.shape random\ncurve w g.pitch 0:1 1:2\n",
                                  "event other\nclips tone\n"};
    std::mt19937 bits(7); // the same everywhere, unlike the distributions
    const auto below = [&](uint32_t n) { return static_cast<uint32_t>(bits() % n); };
    const auto upTo = [&](float top) { return top * static_cast<float>(bits() % 1000) / 1000.0f; };
    for (int i = 0; i < 600; ++i) {
        const Handle one = m.play2D("e", {{"x", upTo(1.0f)}});
        if (below(4) == 0) m.pause(one);
        if (below(4) == 0) m.seek(one, static_cast<double>(upTo(3.0f)));
        frame(m);
        m.setEvents(events(shapes[below(8)]));
        if (below(5) == 0) m.stop(one, upTo(0.1f));
        if (below(3)) frame(m);
        if (below(20) == 0) m.stopAll();
    }
}

// Changed between two clips of a repeating event: what it picked belongs to the old event
void testRedefinedWaiting() {
    Quiet q;
    Mixer& m = q.mixer;
    const std::string head = "event e\nspatial false\nrepeatMin 1\nrepeatMax 1\n";
    m.setEvents(events(head + "clip c low\n"));
    const Handle h = m.play2D("e");
    renderLeft(m, 0.5);
    CHECK(m.playing(h) && m.playhead(h).waiting);
    m.setEvents(events(head + "parameter x\n"));
    renderLeft(m, 1.5);
    m.stopAll();
    m.setEvents(events(head + "clip c low\nclip d mid\n"));
    const Handle again = m.play2D("e");
    renderLeft(m, 0.5);
    m.setEvents(events(head + "clip c high\n"));
    CHECK(m.playing(again) && m.playhead(again).waiting);
    const std::vector<float> s = renderLeft(m, 0.9);
    CHECK(m.playing(again) && peakOf(s, 0.0, 0.5) == 0.0f && peakOf(s, 0.5, 0.9) > 0.9f * kFull);
}

// A sound stopped before it starts never starts, whatever it would do at its end
void testStoppedInDelay() {
    for (const char* text : {"loop true\nmodulator env adsr\nenv.release 2\ncurve env volume 0:0 1:1\n", "loop true\nfadeOut 3\n", "fadeOut 3\nparameter x\n"}) {
        Quiet q;
        q.mixer.setEvents(events(std::string("event e\nspatial false\nclips tone\ndelay 1\n") + text));
        const Handle h = q.mixer.play2D("e");
        CHECK(peakOf(renderLeft(q.mixer, 0.1), 0.0, 0.1) == 0.0f && q.mixer.playing(h));
        q.mixer.stop(h);
        CHECK(!q.mixer.playing(h) && peakOf(renderLeft(q.mixer, 1.5), 0.0, 1.5) == 0.0f);
    }
}

// A lowpass that moves on every update
void testMovingLowpass() {
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(events("event e\nspatial false\nclips tone\nloop true\nparameter x\ncurve x lowpass 0:50 1:20000\n"));
    const Handle h = m.play2D("e", {{"x", 0.0f}});
    CHECK(peakOf(renderLeft(m, 0.3), 0.1, 0.3) < 0.05f);
    const std::vector<float> s = renderLeft(m, 1.0, [&](int i) { m.setParam(h, "x", static_cast<float>(i) / 60.0f); });
    CHECK(peakOf(s, 0.8, 1.0) > 0.95f * kFull && peakOf(s, 0.0, 1.0) < 1.05f * kFull);
    m.setParam(h, "x", 0.0f);
    CHECK(peakOf(renderLeft(m, 0.4), 0.2, 0.4) < 0.05f);
}

// The end of a stopped loop is in a rendered file, however long it is
void testRenderedRelease() {
    EventFile f;
    CHECK(parseEvents("@format audio-events 3\n\nevent e\nspatial false\nclips tone\nloop true\nmodulator env adsr\nenv.release 3\ncurve env volume 0:0 1:1\n\n"
                      "event forever\nspatial false\nclips tone\nloop true\nmodulator env adsr\nenv.release 500\ncurve env volume 0:0 1:1\n\n"
                      "event plain\nspatial false\nclips tone\nloop true\nfadeOut 3\n", f));
    resolveClips(f, clipFile);
    GoldenOptions options;
    options.loopSeconds = 0.5f;
    Rendered sound;
    std::string error;
    const auto seconds = [&] { return static_cast<double>(sound.samples.size()) / sound.channels / sound.sampleRate; };
    CHECK(renderEvent(f, "e", sound, error, options) && closeTo(seconds(), 3.5, 0.1)); // without the silence at its end
    float last = 0.0f;
    for (size_t i = sound.samples.size() - sound.samples.size() / 100; i < sound.samples.size(); ++i) last = std::fmax(last, std::fabs(sound.samples[i]));
    CHECK(last < 0.02f * kFull);
    CHECK(renderEvent(f, "forever", sound, error, options) && closeTo(seconds(), 30.5, 0.5)); // up to a limit
    CHECK(renderEvent(f, "plain", sound, error, options) && closeTo(seconds(), 0.5 + options.tailSeconds, 0.1)); // as its goldens were recorded
}

// "Add parameter" in the tool: a group without its own param goes by the event's, so what its children wait for is in the range
void testDeclaredForGroup() {
    std::vector<EventDef> all = events("event e\nspatial false\nparam s\ngroup g switch\nclip a low\na.in g\na.when 1\nclip b mid\nb.in g\nb.when 3\n");
    for (const bool declared : {false, true}) {
        if (declared) CHECK(tool::declareParam(all[0]));
        Quiet q;
        q.mixer.setEvents(all);
        q.mixer.play2D("e", {{"s", 3.0f}});
        CHECK(closeTo(hzOf(renderLeft(q.mixer, 0.14), 0.02, 0.14), 600.0, 10.0));
    }
    EventDef& e = all[0];
    e.nodes[1].when = "far";
    tool::renameState(e, "s", "far", "near");
    CHECK(e.nodes[1].when == "near");
    tool::renameState(e, "other", "near", "far");
    CHECK(e.nodes[1].when == "near");
    e.nodes[0].param = "own"; // now its children go by that one
    tool::renameState(e, "s", "near", "far");
    CHECK(e.nodes[1].when == "near");
}

void testParamChecks() {
    EventFile f;
    CHECK(parseEvents("@format audio-events 3\n\nevent bad\nclips tone\ncurve nothing volume 0:0 1:1\nparameter x\nx.min 5\nx.max 5\nparameter y\ny.default 3\nparameter z\nz.state far 9\n"
                      "curve y speed 0:0 1:1\ncurve y gone.volume 0:0 1:1\ncurve y volume 0:0 1:1 0.5:1\nmodulator idle lfo\nmodulator quick lfo\nquick.rate 40\ncurve quick volume 0:0 1:1\n\n"
                      "event pick\ncontainer switch\nparam y\nparameter y\ny.state wood 1\nclip a tone\na.when wood\nclip b tone\nb.when stone\nclip c tone\nc.when 0\n"
                      "group g switch\ng.when 0\ng.clips tone tone\n\n"
                      "event orphan\ngroup g blend\ng.clips tone tone\n",
                      f));
    resolveClips(f, clipFile);
    const std::vector<Problem> problems = checkEvents(f);
    const auto count = [&](Issue issue, const char* name, const char* detail) {
        return std::count_if(problems.begin(), problems.end(), [&](const Problem& p) { return p.issue == issue && p.name == name && p.detail == detail; });
    };
    CHECK(count(Issue::UnknownSource, "bad", "nothing") == 1 && count(Issue::UnknownTarget, "bad", "speed") == 1 && count(Issue::UnknownTarget, "bad", "gone.volume") == 1);
    CHECK(count(Issue::CurveOrder, "bad", "y -> volume") == 1 && count(Issue::UnusedModulator, "bad", "idle") == 1 && count(Issue::LfoFast, "bad", "quick (40 Hz)") == 1);
    CHECK(count(Issue::ParamRange, "bad", "x") == 1 && count(Issue::ParamRange, "bad", "y") == 1 && count(Issue::ParamRange, "bad", "z") == 1);
    CHECK(count(Issue::UnknownState, "pick", "b.when stone") == 1);
    CHECK(count(Issue::NoParam, "orphan", "blend") == 1); // `pick`'s group goes by the event's parameter
    CHECK(problems.size() == 11);
    if (problems.size() != 11)
        for (const Problem& p : problems) std::printf("  %s: %s %s\n", p.name.c_str(), issueText(p.issue), p.detail.c_str());
}

void testOffCostsNothing() {
    writeFormat2Clips();
    EventFile f;
    CHECK(parseEvents(readText(std::string(MKAUDIO_TESTS_DIR) + "/golden/format2.events"), f) && !f.events.empty());
    resolveClips(f, format2Clip);
    for (const EventDef& e : f.events) CHECK(!needsProgram(e));
    Quiet q;
    const uint32_t before = programsCompiled();
    q.mixer.setBuses(f.buses);
    q.mixer.setEvents(f.events);
    std::vector<Handle> handles;
    for (const EventDef& e : f.events) handles.push_back(q.mixer.play2D(e.name));
    frame(q.mixer);
    CHECK(programsCompiled() == before);
    std::vector<ValueInfo> all;
    for (size_t i = 0; i < handles.size(); ++i) {
        q.mixer.values(handles[i], all);
        CHECK(all.size() <= 1 && (all.empty() || all[0].name == f.events[i].param)); // the short form's one parameter
    }
    f.events[0].params.emplace_back();
    q.mixer.setEvents(f.events);
    CHECK(programsCompiled() == before + 1); // only the event that has one
    removeFormat2Clips();
}

// Defining many events is about their number, not its square
void testManyEvents() {
    std::vector<EventDef> defs;
    for (int i = 0; i < 20000; ++i) {
        defs.push_back(event(("e" + std::to_string(i)).c_str(), "none" + std::to_string(i) + ".wav"));
        defs.back().stream = true;
    }
    Quiet q;
    q.mixer.setEvents(defs);
    const auto start = std::chrono::steady_clock::now();
    q.mixer.setEvents(defs);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::printf("20000 events defined again in %.1f ms\n", seconds * 1e3);
    CHECK(seconds < 1.0);
}

void testFormat3Sound() {
    writeFormat2Clips();
    std::vector<Envelope> now;
    renderFormat2(readText(kEvents), &now);
    const std::string recorded = readText(kGolden3);
    size_t n = 0;
    for (size_t at = recorded.find("@format"); at != std::string::npos; ++n) {
        const size_t next = recorded.find("@format", at + 1);
        Envelope then;
        std::string error;
        CHECK(parseEnvelope(recorded.substr(at, next - at), then, error) && n < now.size());
        if (n >= now.size()) break;
        const GoldenDiff diff = compareEnvelopes(then, now[n], 0.5f);
        CHECK(then.event == now[n].event && diff.same);
        if (!diff.same) std::printf("  %s: %s\n", then.event.c_str(), diff.reason.c_str());
        at = next;
    }
    CHECK(n == now.size() && n == 16);
    removeFormat2Clips();
}

} // namespace

int updateGolden() {
    writeFormat2Clips();
    const std::string text = "# The sound of every event of format3.events. mkaudio_tests --update-golden writes it\n" + renderFormat2(readText(kEvents));
    removeFormat2Clips();
    if (g_failed) return 1;
    std::ofstream(kGolden3, std::ios::binary) << text;
    std::printf("written: %s\n", kGolden3.c_str());
    return 0;
}

void paramTests() {
    CHECK(writeWav(clipFile("tone"), 2.0, 1000.0) && writeWav(clipFile("low"), 0.21, 300.0) && writeWav(clipFile("mid"), 0.15, 600.0));
    CHECK(writeWav(clipFile("high"), 0.1, 1800.0) && writeWav(clipFile("c"), 0.1, 400.0) && writeWav(clipFile("d"), 0.1, 500.0));
    testCurves();
    testParams();
    testBuiltIns();
    testModulators();
    testNested();
    testTransport();
    testSameAsPlain();
    testStreamed();
    testRedefined();
    testRedefinedWaiting();
    testStoppedInDelay();
    testMovingLowpass();
    testRenderedRelease();
    testDeclaredForGroup();
    testParamChecks();
    testOffCostsNothing();
    testManyEvents();
    testFormat3Sound();
    for (const char* name : {"tone", "low", "mid", "high", "c", "d"}) std::remove(clipFile(name).c_str());
}
