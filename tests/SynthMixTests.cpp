// Sounds without a file in events: beside clips, turned by curves, and what happens to them in the mixer. SynthTests.cpp has them by themselves
#include "Format2Golden.h"
#include "TestKit.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kGolden = std::string(MKAUDIO_TESTS_DIR) + "/golden/synth", kClip = "mkaudio_s_clip.wav";

std::vector<EventDef> eventsOf(const std::string& text) {
    EventFile file;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(text, file, &messages) && messages.empty());
    for (const ParseMessage& m : messages) std::printf("  %s\n", m.text.c_str());
    resolveClips(file, [](const std::string& name) { return name; });
    return file.events;
}
float steps(const std::vector<float>& s) {
    float most = 0.0f;
    for (size_t i = 1; i < s.size(); ++i) most = std::fmax(most, std::fabs(s[i] - s[i - 1]));
    return most;
}
std::string playing(const Mixer& m) {
    std::vector<VoiceInfo> voices;
    m.voices(voices);
    return voices.empty() ? "" : voices[0].clip;
}

void testContainers() { // each beside a clip
    for (const char* container : {"random", "switch", "blend", "sequence", "shuffle", "layer"}) {
        Quiet q;
        q.mixer.setEvents(eventsOf(std::string("event e\nspatial false\ncontainer ") + container +
                                   "\nparam p\nparameter p\nclip c " + kClip + "\nsynth s ui\ns.freq 1000\ns.length 0.2\ns.decay 1\n"));
        bool clip = false, synth = false;
        for (int i = 0; i < 12; ++i) {
            const Handle h = q.mixer.play2D("e", {{"p", i % 2 ? 1.0f : 0.0f}});
            q.mixer.update(1.0 / 60.0);
            std::vector<PartInfo> parts;
            q.mixer.parts(h, parts);
            CHECK(!parts.empty());
            for (const PartInfo& p : parts) {
                clip = clip || (p.node == "c" && p.clip == kClip);
                synth = synth || (p.node == "s" && p.clip == "synth:s" && closeTo(p.length, 0.2, 1e-3));
            }
            CHECK(peakOf(renderLeft(q.mixer, 0.4), 0.0, 0.2) > 0.05f && !q.mixer.playing(h));
        }
        CHECK(clip && synth && q.log.empty());
    }
}

void testPlays() {
    const std::string wind = "event w\nspatial false\nloop true\nsynth air wind\n";
    { // the end of one that doesn't loop, without a step
        Quiet q;
        q.mixer.setEvents(eventsOf("event w\nspatial false\nsynth air wind\nair.length 0.5\n"));
        const Handle h = q.mixer.play2D("w");
        const std::vector<float> s = renderLeft(q.mixer, 0.8);
        CHECK(peakOf(s, 0.1, 0.4) > 0.02f && peakOf(s, 0.55, 0.8) == 0.0f && !q.mixer.playing(h));
    }
    { // one that does plays on, and fades out when it is stopped
        Quiet q;
        q.mixer.setEvents(eventsOf(wind));
        const Handle h = q.mixer.play2D("w");
        CHECK(peakOf(renderLeft(q.mixer, 5.0), 4.0, 5.0) > 0.02f && q.mixer.playing(h) && playing(q.mixer) == "synth:air");
        q.mixer.stop(h, 0.2f);
        const std::vector<float> s = renderLeft(q.mixer, 0.5);
        CHECK(peakOf(s, 0.3, 0.5) == 0.0f && !q.mixer.playing(h));
    }
    { // seed 0: another one each time, but the same again with the mixer's seed. A seed of its own: always the same
        const auto twice = [](const std::string& seed) {
            Quiet q;
            q.mixer.setEvents(eventsOf("event w\nspatial false\nsynth air wind\nair.length 0.3\n" + seed));
            std::vector<std::vector<float>> out;
            for (int i = 0; i < 2; ++i) {
                q.mixer.play2D("w");
                out.push_back(renderLeft(q.mixer, 0.5));
            }
            return out;
        };
        const auto free = twice(""), again = twice(""), own = twice("air.seed 7\n");
        CHECK(free[0] != free[1] && free == again && own[0] == own[1]);
    }
    { // a tone repeats when its event loops. The first update of a loop moves it on by its own time, 1/60 s
        Quiet q;
        q.mixer.setEvents(eventsOf("event t\nspatial false\nloop true\nsynth a ui\na.length 0.1\na.decay 0.02\n"));
        q.mixer.play2D("t");
        const std::vector<float> s = renderLeft(q.mixer, 1.0);
        for (const double at : {0.08, 0.28, 0.78}) CHECK(peakOf(s, at, at + 0.03) > 0.1f && peakOf(s, at + 0.05, at + 0.09) < 0.01f);
    }
    { // on a timeline, with a mark
        Quiet q;
        q.mixer.setEvents(eventsOf("event t\nspatial false\ncontainer layer\nmarker hit 0.35\nsynth a ui\na.length 0.1\nsynth b ui\nb.at 0.3\nb.length 0.1\n"));
        int hits = 0;
        const uint32_t listening = q.mixer.listen(noticeBit(NoticeKind::Marker), "", [&](const Notice&) { ++hits; });
        q.mixer.play2D("t");
        const std::vector<float> s = renderLeft(q.mixer, 0.7);
        CHECK(peakOf(s, 0.0, 0.05) > 0.1f && peakOf(s, 0.15, 0.28) == 0.0f && peakOf(s, 0.3, 0.35) > 0.1f && peakOf(s, 0.45, 0.7) == 0.0f && hits == 1);
        q.mixer.unlisten(listening);
    }
    { // a mark in one without an end, at its time and once
        Quiet q;
        q.mixer.setEvents(eventsOf(wind + "marker late 2.5\n"));
        int hits = 0;
        const uint32_t listening = q.mixer.listen(noticeBit(NoticeKind::Marker), "", [&](const Notice&) { ++hits; });
        q.mixer.play2D("w");
        renderLeft(q.mixer, 2.3);
        CHECK(hits == 0);
        renderLeft(q.mixer, 3.0);
        CHECK(hits == 1);
        q.mixer.unlisten(listening);
    }
    { // a bank with nothing to load
        Quiet q;
        q.mixer.setEvents(eventsOf(wind + "bank level\n"));
        CHECK(q.mixer.bankLoaded("level") && q.mixer.bankProgress("level") == 1.0f && !q.mixer.bankLoaded("other"));
        q.mixer.play2D("w");
        renderLeft(q.mixer, 0.1);
        CHECK(q.log.empty() && q.mixer.stats().clipBytes == 0);
    }
    { // a kind of a newer version is silent
        Quiet q;
        q.mixer.setEvents(eventsOf("event n\nspatial false\nsynth a wind2\na.leaves 3\n"));
        q.mixer.play2D("n");
        CHECK(peakOf(renderLeft(q.mixer, 0.2), 0.0, 0.2) == 0.0f);
    }
}

void testSpace() { // far away and back, and through a lowpass
    Quiet q;
    q.mixer.setListener({}, {0.0f, 0.0f, 1.0f});
    q.mixer.setEvents(eventsOf("event m\nloop true\nminDistance 1\nmaxDistance 20\nlowpassAtMax 500\nparameter rpm\nsynth motor engine\nmotor.rpm 3000\nmotor.noise 0\nmotor.load 0\n"));
    const Handle h = q.mixer.play("m", {0.0f, 0.0f, 2.0f});
    CHECK(peakOf(renderLeft(q.mixer, 0.5), 0.2, 0.5) > 0.01f);
    q.mixer.setPosition(h, {0.0f, 0.0f, 200.0f});
    CHECK(peakOf(renderLeft(q.mixer, 1.0), 0.5, 1.0) == 0.0f);
    std::vector<VoiceInfo> voices;
    q.mixer.voices(voices);
    CHECK(voices.size() == 1 && voices[0].virtualVoice);
    q.mixer.setPosition(h, {0.0f, 0.0f, 2.0f});
    CHECK(peakOf(renderLeft(q.mixer, 0.6), 0.3, 0.6) > 0.01f && q.mixer.playing(h));
}

void testCurves() {
    const std::string car = "event car\nspatial false\nloop true\nparameter rpm\nrpm.max 1\nsynth motor ui\nmotor.length 5\nmotor.attack 0\nmotor.decay 5\nmotor.freq 300\ncurve rpm motor.freq 0:300 1:1200\n";
    Quiet q;
    q.mixer.setEvents(eventsOf(car));
    const Handle h = q.mixer.play2D("car", {{"rpm", 1.0f}});
    const std::vector<float> high = renderLeft(q.mixer, 0.5); // from its first frame on
    CHECK(closeTo(hzOf(high, 0.0, 0.2), 1200.0, 30.0));
    q.mixer.setParam(h, "rpm", 0.0f);
    const std::vector<float> low = renderLeft(q.mixer, 0.5);
    CHECK(closeTo(hzOf(low, 0.2, 0.4), 300.0, 15.0) && steps(low) < 0.12f);
    // Edited while it plays: a value moves there, and one that can't move begins again
    std::string other = car;
    other.replace(other.find("0:300 1:1200"), 12, "0:600 1:1200");
    q.mixer.setEvents(eventsOf(other));
    const std::vector<float> now = renderLeft(q.mixer, 0.5);
    CHECK(q.mixer.playing(h) && closeTo(hzOf(now, 0.2, 0.4), 600.0, 20.0) && steps(now) < 0.12f);
    other += "motor.shape square\n";
    q.mixer.setEvents(eventsOf(other));
    CHECK(q.mixer.playing(h) && peakOf(renderLeft(q.mixer, 0.3), 0.1, 0.3) > 0.05f);
    // Another sound in its place
    std::string clip = "event car\nspatial false\nloop true\nclip motor " + kClip + "\n";
    q.mixer.setEvents(eventsOf(clip));
    CHECK(peakOf(renderLeft(q.mixer, 0.3), 0.1, 0.3) > 0.05f && playing(q.mixer) == kClip);
}

void testFile() {
    EventFile file;
    std::vector<ParseMessage> messages;
    const std::string text = "@format audio-events 3\n\npreset engine\nsynth motor engine\nmotor.volume 0.5\nmotor.cylinders 6\nmotor.rough 0.7\n\nevent car\nbase engine\nmotor.cylinders 8\nmotor.rough 0.2\n\n"
                             "event none\nbase engine\nnone structure\n\nevent own\nbase engine\nsynth a ui\na.weight 2\na.freq 440\na.shape square\n\nevent newer\nsynth a rain\na.drops 5\n";
    CHECK(parseEvents(text, file, &messages) && messages.empty());
    CHECK(file.events.size() == 4 && file.events[0].nodes.size() == 1 && file.events[1].nodes.empty() && file.events[2].nodes.size() == 1);
    const NodeDef& motor = file.events[0].nodes[0];
    CHECK(motor.kind == NodeKind::Synth && motor.volume == 0.5f && synthValue(motor.synth, "cylinders") == 8.0f && synthValue(motor.synth, "rough") == 0.2f);
    CHECK(file.events[3].nodes[0].synth.other == "rain" && eventsFormatOf(file) == 3);
    const std::string written = writeEvents(file);
    for (const char* line : {"\nmotor.cylinders 8\n", "\nmotor.rough 0.2\n", "\nnone structure\n", "\nsynth a ui\n", "\na.shape square\n", "\nsynth a rain\na.drops 5\n"}) CHECK(written.find(line) != std::string::npos);
    EventFile again;
    CHECK(parseEvents(written, again, &messages) && messages.empty() && writeEvents(again) == written);
    // Bad lines
    CHECK(parseEvents("event e\nsynth a\nsynth b ui\nb.freq loud\nb.loop true\n", file, &messages) && messages.size() == 3 && file.events[0].nodes.size() == 1);

    // One edit for several events
    EventFile many;
    CHECK(parseEvents("event a\nsynth s wind\n\nevent b\nsynth s wind\ns.gust 0.9\n\nevent c\nsynth s ui\n", many));
    EventDef after = many.events[0];
    after.nodes[0].synth.values[synthKeyNamed(SynthKind::Wind, "tone")] = 800.0f;
    std::vector<std::string> lost;
    applyChange(many, many.events[0], after, many.events[1], &lost);
    CHECK(lost.empty() && synthValue(many.events[1].nodes[0].synth, "tone") == 800.0f && synthValue(many.events[1].nodes[0].synth, "gust") == 0.9f);
    applyChange(many, many.events[0], after, many.events[2], &lost);
    CHECK(lost.size() == 1);
}

void testChecks() {
    EventFile file;
    CHECK(parseEvents("event fine\nloop true\nparameter p\nsynth a wind\ncurve p a.tone 0:100 1:900\n\nevent newer\nsynth a rain\n\nevent far\nsynth a wind\na.tone 9000\n\n"
                      "event never\nloop true\ncontainer sequence\nsynth a wind\nsynth b ui\n\n"
                      "event two\nloop true\nparameter p\nparameter q\nsynth a wind\ncurve p a.tone 0:100 1:900\ncurve q a.tone 0:100 1:900\n\n"
                      "event target\nloop true\nparameter p\nsynth a engine\ncurve p a.cylinders 0:1 1:8\n\n"
                      "event round\nloop true\nlength 4\ncontainer sequence\nsynth a wind\nsynth b ui\nsynth c engine\nc.part end\n\nevent empty\n", file));
    const auto found = [&](Issue issue) {
        std::string out;
        for (const Problem& p : checkEvents(file, {}))
            if (p.issue == issue) out += p.name + "/" + p.detail + (p.error ? "! " : " ");
        return out;
    };
    CHECK(found(Issue::UnknownSynth) == "newer/a rain! " && found(Issue::SynthRange) == "far/a.tone 9000 (50 to 5000) ");
    CHECK(found(Issue::SynthEndless) == "never/a " && found(Issue::SynthTwoCurves) == "two/a.tone " && found(Issue::UnknownTarget) == "target/a.cylinders ");
    CHECK(found(Issue::SynthRounds) == "round/a ");
    CHECK(found(Issue::NoClips) == "empty/! " && found(Issue::EmptyGroup).empty());
}

// ---------------------------------------------------------------- Golden
std::string renderSynths(std::vector<Envelope>& out) {
    EventFile file;
    CHECK(parseEvents(readText(kGolden + ".events"), file));
    const auto scene = [&](const char* name, const std::function<void(Mixer&, int)>& each) {
        Quiet q;
        q.mixer.setBuses(file.buses);
        q.mixer.setEvents(file.events);
        out.push_back(renderScene(q.mixer, name, 180, [&](int i) { each(q.mixer, i); }));
    };
    scene("storm_rises", [](Mixer& m, int i) {
        if (i == 0) m.play2D("wind");
        if (i == 30) m.setGlobalParam("storm", 1.0f);
    });
    scene("engine_revs", [](Mixer& m, int i) {
        if (i == 0) {
            m.setGlobalParam("rpm", 800.0f);
            m.play2D("car");
        }
        if (i == 60) {
            m.setGlobalParam("rpm", 6000.0f);
            m.setGlobalParam("gas", 1.0f);
        }
    });
    scene("confirm", [](Mixer& m, int i) {
        if (i == 0 || i == 60) m.play2D("ui.confirm");
    });
    std::string text;
    for (const Envelope& e : out) text += writeEnvelope(e);
    return text;
}

void testSynthGolden() {
    std::vector<Envelope> now;
    renderSynths(now);
    CHECK(now.size() == 3);
    for (const Envelope& e : now) CHECK(*std::max_element(e.rms.begin(), e.rms.end()) > -50.0f);
    checkRecorded(kGolden + ".golden", now);
}

} // namespace

int updateSynthGolden() {
    std::vector<Envelope> now;
    const std::string text = "# The scenes of SynthMixTests.cpp with synth.events. mkaudio_tests --update-golden writes it\n" + renderSynths(now);
    if (g_failed) return 1;
    std::ofstream(kGolden + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kGolden.c_str());
    return 0;
}

// Called by main() of MixerTests.cpp
void synthMixTests() {
    CHECK(writeWav(kClip, 0.2, 440.0));
    testContainers();
    testPlays();
    testSpace();
    testCurves();
    testFile();
    testChecks();
    testSynthGolden();
    std::remove(kClip.c_str());
}
