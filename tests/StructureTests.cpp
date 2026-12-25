// Timelines, start and end parts, trimmed clips, and how clips are picked and placed, as they sound
#include "TestKit.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

constexpr float kHalf = 0.5f; // what the flat clips hold
constexpr size_t kBlocks[] = {64, 480, 800, 1111, 4800};

std::string clipFile(const std::string& name) { return "mkaudio_s_" + name + ".wav"; }

// A clip whose every sample says where it is from: flat, or rising from 0 to 1 over the file
void writeShape(const std::string& name, size_t frames, bool ramp) {
    Rendered r;
    r.channels = 1;
    r.sampleRate = 48000;
    for (size_t i = 0; i < frames; ++i) r.samples.push_back(ramp ? static_cast<float>(i) / static_cast<float>(frames) : kHalf);
    const std::string bytes = mkaudio::writeWav(r);
    FILE* f = std::fopen(clipFile(name).c_str(), "wb");
    CHECK(f);
    if (!f) return;
    std::fwrite(bytes.data(), 1, bytes.size(), f);
    std::fclose(f);
}

std::vector<EventDef> events(const std::string& text) {
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\n" + text, f, &messages) && messages.empty());
    for (const ParseMessage& m : messages) std::printf("  line %u: %s\n", m.line, m.text.c_str());
    resolveClips(f, clipFile);
    return f.events;
}

// Left channel, an update every `block` frames
template <class Each>
std::vector<float> render(Mixer& m, double seconds, size_t block, Each&& each) {
    std::vector<float> left, out(block * 2);
    for (int i = 0; left.size() < static_cast<size_t>(seconds * 48000.0); ++i) {
        each(i);
        m.update(static_cast<double>(block) / 48000.0);
        const uint64_t got = m.render(out.data(), block);
        for (uint64_t f = 0; f < got; ++f) left.push_back(out[f * 2]);
    }
    return left;
}
std::vector<float> render(Mixer& m, double seconds, size_t block = 800) {
    return render(m, seconds, block, [](int) {});
}

// miniaudio needs a few frames from a clip to the output, for every sound: the first of a plain event
size_t g_late = 0;
void measureLate() {
    Quiet q;
    q.mixer.setEvents(events("event e\nspatial false\nclips blip\n"));
    q.mixer.play2D("e");
    const std::vector<float> s = render(q.mixer, 0.05);
    while (g_late < s.size() && s[g_late] == 0.0f) ++g_late;
    CHECK(g_late < 8);
}

// Without what the last sound left on its way
void silence(Mixer& m) {
    m.stopAll();
    render(m, 0.05);
}

// Where the level changes by more than a little: the edges of flat clips. One at 0 was there before
std::vector<size_t> edges(const std::vector<float>& s) {
    std::vector<size_t> out;
    for (size_t i = g_late; i < s.size(); ++i) // before it: what a bus still had of the last sound
        if (std::fabs(s[i] - (i > g_late ? s[i - 1] : 0.0f)) > 0.02f) out.push_back(i - g_late);
    return out;
}
// The edges are there, each within a frame
bool edgesAt(const std::vector<float>& s, const std::vector<double>& frames) {
    const std::vector<size_t> is = edges(s);
    bool same = is.size() == frames.size();
    for (size_t i = 0; same && i < is.size(); ++i) same = std::fabs(static_cast<double>(is[i]) - frames[i]) <= 1.0;
    if (!same) {
        std::printf("  edges:");
        for (size_t i = 0; i < is.size() && i < 20; ++i) std::printf(" %zu (%g)", is[i], static_cast<double>(s[is[i] + g_late]));
        std::printf("\n");
    }
    return same;
}

std::vector<PartInfo> partsOf(const Mixer& m, Handle h) {
    std::vector<PartInfo> parts;
    m.parts(h, parts);
    return parts;
}

// The event's fade in goes over all its clips, whenever they start. Streamed clips keep their times too
void testTimelineFades() {
    for (const size_t block : kBlocks) {
        Quiet q;
        q.mixer.setEvents(events("event e\nspatial false\nfadeIn 0.4\ndelay 0.013\ntrack a\nclip c blip\nc.in a\nclip d step\nd.in a\nd.at 0.2\nclip f blip\nf.in a\nf.at 0.5\n"));
        q.mixer.play2D("e");
        const std::vector<float> s = render(q.mixer, 0.6, block);
        const size_t from = 624 + g_late; // the delay
        CHECK(peakOf(s, 0.0, 0.0135) < 0.001f && closeTo(s[from + 1920], 0.05, 0.001) && closeTo(s[from + 9600], 0.25, 0.001) && closeTo(s[from + 14400 - 96], 0.3725, 0.001));
        CHECK(closeTo(s[from + 24000], 0.5, 0.001));
    }
    std::vector<EventDef> defs = events("event e\nspatial false\nloop true\ntrack a\nclip c step\nc.in a\nclip d step\nd.in a\nd.at 0.1\n\n"
                                        "event s\nspatial false\nloop true\nclips step\nclip on step\non.part start\n");
    for (EventDef& e : defs) e.stream = true;
    for (const char* name : {"e", "s"}) {
        const std::vector<float> s = steady(0.02, [&](std::chrono::milliseconds wait) {
            Quiet q;
            q.mixer.setEvents(defs);
            q.mixer.play2D(name);
            return renderLeft(q.mixer, 1.0, [](int) {}, wait);
        });
        CHECK(edgesAt(s, {0})); // one after another without a gap
    }
}

// Times no file means (a slip of the hand, or an edit in code) neither overflow nor hang
void testAbsurdTimes() {
    for (const float far : {1e30f, 1e-30f, -1.0f}) {
        Quiet q;
        std::vector<EventDef> defs = events("event e\nspatial false\nloop true\nlength 1\ntrack a\nclip c blip\nc.in a\nclip d blip\nd.in a\n");
        for (int field = 0; field < 3; ++field) {
            EventDef e = defs[0];
            (field == 0 ? e.length : field == 1 ? e.loopStart : e.nodes.back().at) = far;
            q.mixer.setEvents({e});
            const Handle h = q.mixer.play2D("e");
            render(q.mixer, 0.2);
            q.mixer.seek(h, 0.5);
            const std::vector<float> s = render(q.mixer, 0.2);
            CHECK(std::all_of(s.begin(), s.end(), [](float v) { return std::isfinite(v); }));
            q.mixer.stop(h);
            render(q.mixer, 0.2);
            CHECK(!q.mixer.playing(h));
        }
    }
}

// The same for a ring: its place, and what is measured from it, stay numbers
void testAbsurdScatter() {
    Quiet q;
    std::vector<EventDef> defs = events("event e\nloop true\nclips blip\nparameter way\nway.max 180\nway.source angle\n");
    defs[0].scatterMax = 1e30f;
    q.mixer.setEvents(defs);
    std::vector<ValueInfo> values;
    for (int i = 0; i < 8; ++i) {
        const Handle h = q.mixer.play("e", {1.0f, 0.0f, 0.0f});
        q.mixer.update(1.0 / 60.0);
        q.mixer.values(h, values);
        CHECK(!values.empty() && std::all_of(values.begin(), values.end(), [](const ValueInfo& v) { return std::isfinite(v.value); }));
    }
}

// Clips at their times on tracks, to the frame, whatever the updates are
void testTimeline() {
    const std::string text = "event e\nspatial false\nclips blip\ntrack a\na.volume 0.5\nclip late blip\nlate.in a\nlate.at 0.35\n"
                             "track b\ngroup g layer\ng.in b\ng.at 0.4\nclip deep blip\ndeep.in g\ndeep.at 0.1\nclip deeper blip\ndeeper.in g\ndeeper.at 0.25\ndeeper.volume 0.4\n";
    std::vector<EventDef> defs = events(text);
    CHECK(hasTimeline(defs[0]) && !comesRound(defs[0]) && closeTo(startOf(defs[0], defs[0].nodes[5]), 0.65, 1e-6));
    for (const size_t block : kBlocks) {
        Quiet q;
        q.mixer.setEvents(defs);
        const Handle h = q.mixer.play2D("e");
        const std::vector<float> s = render(q.mixer, 1.0, block);
        // blip is 0.05 s: 2400 frames
        CHECK(edgesAt(s, {0, 2400, 16800, 19200, 24000, 26400, 31200, 33600}));
        CHECK(s[1000] == s[24100] && closeTo(s[17000], 0.5 * s[1000], 1e-4) && closeTo(s[31300], 0.4 * s[1000], 1e-4));
        CHECK(!q.mixer.playing(h));
    }
    // What parts() says
    Quiet q;
    q.mixer.setEvents(defs);
    Handle h = q.mixer.play2D("e");
    render(q.mixer, 0.33);
    std::vector<PartInfo> parts = partsOf(q.mixer, h);
    CHECK(parts.size() == 2);
    for (const PartInfo& p : parts) {
        CHECK(p.waiting && p.part == Part::Body && (p.node == "late" || p.node == "deep"));
        CHECK(p.node == "late" ? p.track == "a" && closeTo(p.start, 0.35, 1e-6) : p.track == "b" && closeTo(p.start, 0.5, 1e-6));
    }
    Playhead at = q.mixer.playhead(h);
    CHECK(at.valid && at.timeline && at.part == Part::Body && closeTo(at.seconds, 1.0 / 3.0, 1e-6) && closeTo(at.length, 0.7, 1e-4));
    q.mixer.stopAll();

    // Event pitch changes clips, not their times; a delay moves everything
    defs = events("event e\nspatial false\npitch 2\ndelay 0.1\ntrack a\nclip c blip\nc.in a\nc.at 0.2\nclip d blip\nd.in a\n");
    q.mixer.setEvents(defs);
    q.mixer.play2D("e");
    CHECK(edgesAt(render(q.mixer, 0.6), {4800, 6000, 14400, 15600}));

    // An event without a track: a layer with `at`
    q.mixer.setEvents(events("event e\nspatial false\ncontainer layer\nclips blip\nclip c blip\nc.at 0.1\n"));
    q.mixer.play2D("e");
    CHECK(edgesAt(render(q.mixer, 0.3), {0, 2400, 4800, 7200}));

    // More clips than play together: 60 one after another
    std::string many = "event e\nspatial false\ntrack a\n";
    for (int i = 0; i < 60; ++i) {
        const std::string id = "c" + std::to_string(i);
        many += "clip " + id + " blip\n" + id + ".in a\n" + id + ".at " + std::to_string(i * 0.1) + "\n";
    }
    q.mixer.setEvents(events(many));
    q.mixer.play2D("e");
    CHECK(edges(render(q.mixer, 6.2)).size() == 120);
    // Ends at its length, not at its last sound
    q.mixer.setEvents(events("event e\nspatial false\nclips blip\nlength 0.5\n"));
    h = q.mixer.play2D("e");
    render(q.mixer, 0.45);
    CHECK(q.mixer.playing(h));
    render(q.mixer, 0.1);
    CHECK(!q.mixer.playing(h));
}

void testLoop() {
    // The whole comes round: 0.3 s first, then 0.1..0.3 again and again. A clip over the seam rings on, one at the end or later never plays
    const std::vector<EventDef> defs = events("event e\nspatial false\nloop true\nlength 0.3\nloopStart 0.1\ntrack a\nclip intro blip\nintro.in a\nclip c blip\nc.in a\nc.at 0.15\n"
                                              "clip never blip\nnever.in a\nnever.at 0.3\n\n"
                                              "event over\nspatial false\nloop true\nlength 0.1\ntrack a\nclip c blip\nc.in a\nc.at 0.08\nc.volume 0.5\n\n"
                                              "event cut\nspatial false\nloop true\nlength 0.1\ntrack a\nclip c rise\nc.in a\nc.loop true\n\n"
                                              "event whole\nspatial false\nloop true\nlength 0.1\ntrack a\nclip c blip\nc.in a\nc.loop true\n\n"
                                              "event drone\nspatial false\nloop true\nlength 0.3\nloopStart 0.1\ntrack a\nclip c blip\nc.in a\nc.loop true\n\n"
                                              "event odd\nspatial false\nloop true\nlength 0.7\nloopStart 0.2\ntrack a\nclip c rise\nc.in a\nc.to 0.5\nc.loop true\n\n"
                                              "event auto\nspatial false\nloop true\ntrack a\nclip c blip\nc.in a\nc.at 0.05\nclip d blip\nd.in a\n");
    CHECK(comesRound(defs[0]));
    for (const size_t block : kBlocks) {
        Quiet q;
        q.mixer.setEvents(defs);
        Handle h = q.mixer.play2D("e");
        std::vector<double> want{0, 2400};
        for (int round = 0; round < 5; ++round) want.insert(want.end(), {7200.0 + round * 9600, 9600.0 + round * 9600});
        CHECK(edgesAt(render(q.mixer, 1.1, block), want));
        CHECK(q.mixer.playing(h));
        const Playhead at = q.mixer.playhead(h);
        CHECK(at.seconds >= 0.1 && at.seconds < 0.3001 && closeTo(at.length, 0.3, 1e-6));
        silence(q.mixer);

        q.mixer.play2D("over"); // 0.08..0.13, the last 0.03 in the next round
        CHECK(edgesAt(render(q.mixer, 0.4, block), {3840, 6240, 8640, 11040, 13440, 15840, 18240}));
        silence(q.mixer);
        // A looping clip is cut at the seam and begins again
        q.mixer.play2D("cut");
        const std::vector<float> s = render(q.mixer, 0.5, block);
        for (const size_t seam : {4800u, 9600u, 14400u, 19200u}) {
            CHECK(std::fabs(s[seam - 1]) < 0.01f && std::fabs(s[seam]) < 0.01f && std::fabs(s[seam + 1200] - s[1200]) < 1e-3f);
            CHECK(s[seam - 300] > 0.05f);
        }
        silence(q.mixer);
        // One that comes out whole has no seam at all, and neither has a length that is the end of the last clip
        q.mixer.play2D("whole");
        CHECK(edgesAt(render(q.mixer, 0.5, block), {0}));
        silence(q.mixer);
        q.mixer.play2D("drone"); // nor one that began before the point it comes back to
        CHECK(edgesAt(render(q.mixer, 1.0, block), {0}));
        silence(q.mixer);
        q.mixer.play2D("odd"); // half a second of rise, back at 0.2 with 0.2 of it: as if nothing had been
        const std::vector<float> odd = render(q.mixer, 1.8, block);
        bool goesOn = true;
        for (size_t i = 0; i + g_late < odd.size(); ++i) goesOn = goesOn && std::fabs(odd[i + g_late] - static_cast<float>(i % 24000) / 48000.0f) < 0.001f;
        CHECK(goesOn);
        silence(q.mixer);
        q.mixer.play2D("auto");
        CHECK(edgesAt(render(q.mixer, 0.5, block), {0}));
    }

    // Every round is picked again, and one that chance leaves out keeps its time
    Quiet q;
    q.mixer.setEvents(events("event e\nspatial false\nloop true\nlength 0.1\ntrack a\ngroup g sequence\ng.in a\ng.clips blip quiet\n\n"
                             "event rare\nspatial false\nloop true\nlength 0.1\ntrack a\nclip c blip\nc.in a\nc.chance 0.5\n"));
    q.mixer.play2D("e");
    std::vector<float> s = render(q.mixer, 0.6);
    for (int i = 0; i < 6; ++i) CHECK(closeTo(s[static_cast<size_t>(i) * 4800 + 1000], i % 2 ? 0.1 : 0.5, 0.001));
    silence(q.mixer);
    const Handle h = q.mixer.play2D("rare");
    s = render(q.mixer, 20.0);
    int heard = 0;
    for (size_t i = 0; i < 200; ++i) heard += s[i * 4800 + 1000] > 0.4f;
    CHECK(q.mixer.playing(h) && heard > 70 && heard < 130);
}

void testTimelineTransport() {
    const std::vector<EventDef> defs = events("event e\nmaxDistance 10\ntrack a\nclip c rise\nc.in a\nc.at 0.2\nclip d blip\nd.in a\nd.at 1.5\n");
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(defs);
    // Into a clip, and back before it
    Handle h = m.play("e", {0, 0, 1});
    m.seek(h, 0.7);
    std::vector<float> s = render(m, 0.1);
    const float full = s[24] / 0.5005f; // rise is 1 s, 0.5 s into it
    CHECK(s[24] > 0.1f && closeTo(s[2400] / full, 0.55, 0.002) && closeTo(m.playhead(h).seconds, 0.8, 1e-6));
    m.seek(h, 0.1);
    s = render(m, 0.2);
    CHECK(peakOf(s, 0.001, 0.1) == 0.0f && s[4900] > 0.0f && closeTo(s[7200] / full, 0.05, 0.002));
    m.seek(h, 1.1);
    s = render(m, 0.5);
    CHECK(closeTo(s[24] / full, 0.9, 0.002) && peakOf(s, 0.102, 0.399) < 1e-6f && s[19200 + 100] > 0.1f && peakOf(s, 0.452, 0.5) < 1e-6f);
    render(m, 0.1);
    CHECK(!m.playing(h));

    // Paused before a clip and inside one
    h = m.play("e", {0, 0, 1});
    render(m, 0.15);
    m.pause(h);
    CHECK(peakOf(render(m, 0.4), 0.001, 0.4) == 0.0f && closeTo(m.playhead(h).seconds, 0.15, 1e-6) && m.playhead(h).paused);
    m.pause(h, false);
    s = render(m, 0.25);
    CHECK(peakOf(s, 0.0, 0.05) == 0.0f && closeTo(s[7200] / full, 0.1, 0.002) && closeTo(m.playhead(h).seconds, 0.4, 1e-6));
    m.pause(h);
    render(m, 0.3);
    m.pause(h, false);
    s = render(m, 0.1);
    CHECK(closeTo(s[2400] / full, 0.25, 0.003));

    // Out of hearing and back: its clock went on, though nothing loops
    m.setPosition(h, {0, 0, 50});
    render(m, 0.2);
    CHECK(m.playing(h) && m.stats().virtualVoices == 1 && closeTo(m.playhead(h).seconds, 0.7, 1e-6));
    m.setPosition(h, {0, 0, 1});
    s = render(m, 0.1);
    CHECK(closeTo(s[2400] / full, 0.55, 0.003));
    m.setPosition(h, {0, 0, 50});
    render(m, 1.0);
    CHECK(!m.playing(h)); // it ends out there too

    // A loop that nobody heard for a while is where it would be
    m.setEvents(events("event e\nmaxDistance 10\nloop true\nlength 0.5\ntrack a\nclip c rise\nc.in a\nc.to 0.5\n"));
    h = m.play("e", {0, 0, 50});
    render(m, 2.6);
    CHECK(closeTo(m.playhead(h).seconds, 0.1, 1e-6));
    m.setPosition(h, {0, 0, 1});
    s = render(m, 0.1);
    CHECK(closeTo(s[2400] / full, 0.15, 0.003));
    m.seek(h, 10.2); // wraps
    s = render(m, 0.1);
    CHECK(closeTo(s[2400] / full, 0.25, 0.003));
    silence(m);

    // Edited while it plays: a clip that hasn't begun moves, one that plays goes on
    std::string text = "event e\nspatial false\ntrack a\nclip c rise\nc.in a\nclip d blip\nd.in a\nd.at ";
    m.setEvents(events(text + "0.5\n"));
    h = m.play2D("e");
    render(m, 0.35);
    m.setEvents(events(text + "0.6\n"));
    s = render(m, 0.4);
    CHECK(m.playing(h) && edgesAt(s, {0, 12000, 14400}) && closeTo(s[2400], 0.4, 0.002));
    m.setEvents(events("event e\nspatial false\nclips rise\n")); // no timeline any more: at the same place
    s = render(m, 0.1);
    CHECK(m.playing(h) && !m.playhead(h).timeline && closeTo(s[2400], 0.8, 0.02));
    m.setEvents(events("event e\nspatial false\ntrack a\nclip c rise\nc.in a\n")); // and back
    s = render(m, 0.05);
    CHECK(m.playing(h) && m.playhead(h).timeline && closeTo(s[1200], 0.875, 0.02));
}

void testStartSustainEnd() {
    // start 0.1 s (0.5 high), body looping at 0.1, end 0.05 s
    const std::string parts = "clip on step\non.part start\nclip off blip\noff.part end\n";
    const std::vector<EventDef> defs = events("event e\nspatial false\nloop true\nclips quiet\n" + parts + "\nevent high\nspatial false\nloop true\npitch 2\nclips quiet\n" + parts +
                                              "\nevent once\nspatial false\nclips quiet\n" + parts + "\nevent bend\nspatial false\nloop true\nclips quiet\n" + parts +
                                              "parameter p\np.min 1\np.max 2\ncurve p pitch 1:1 2:2\n\nevent ring\nspatial false\nloop true\nclips quiet\n" + parts +
                                              "modulator life adsr\nlife.release 0.1\ncurve life volume 0:0 1:1\n");
    CHECK(hasTimeline(defs[0]) && !comesRound(defs[0]));
    for (const size_t block : kBlocks) {
        Quiet q;
        Mixer& m = q.mixer;
        m.setEvents(defs);
        Handle h = m.play2D("e");
        std::vector<float> s = render(m, 0.02, block);
        CHECK(block > 1111 || (m.playhead(h).part == Part::Start && m.playhead(h).seconds == 0.0));
        const std::vector<float> rest = render(m, 0.45, block);
        s.insert(s.end(), rest.begin(), rest.end());
        CHECK(edgesAt(s, {0, 4800}) && m.playhead(h).part == Part::Body); // no gap, and none where the body loops
        m.stop(h);
        CHECK(m.playing(h));
        s = render(m, 0.04, block);
        CHECK(m.playhead(h).part == Part::End && s[24] > 0.4f);
        s = render(m, 0.3, block);
        CHECK(!m.playing(h));
        silence(m);
        h = m.play2D("high");
        s = render(m, 0.3, block);
        CHECK(edgesAt(s, {0, 2400}) && m.playing(h));
        silence(m);
    }
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(defs);
    // The end plays by itself, 10 ms after the body is faded out
    Handle h = m.play2D("e");
    render(m, 0.5);
    m.stop(h);
    std::vector<float> s = render(m, 0.2);
    CHECK(closeTo(s[1200], 0.5, 0.001) && edgesAt(s, {0, 2400}) && peakOf(s, 0.051, 0.2) == 0.0f);
    silence(m);
    // Stopped during the start: the body never comes. Stopped once more: at once
    h = m.play2D("e");
    render(m, 0.05);
    m.stop(h);
    s = render(m, 0.2);
    CHECK(edges(s).back() < 2402 && peakOf(s, 0.051, 0.2) == 0.0f && !m.playing(h));
    h = m.play2D("e");
    render(m, 0.3);
    m.stop(h);
    frame(m);
    CHECK(m.playing(h));
    m.stop(h);
    CHECK(!m.playing(h));
    silence(m);
    // Without a stop there is no end part
    h = m.play2D("once");
    s = render(m, 0.6);
    CHECK(edgesAt(s, {0, 4800, 9600}) && !m.playing(h));
    // Paused: no end part either
    h = m.play2D("e");
    render(m, 0.3);
    m.pause(h);
    m.stop(h);
    CHECK(!m.playing(h));
    silence(m);
    // A pitch that changes while the start plays moves the body with it: half of it at 1, half at 2
    h = m.play2D("bend");
    s = render(m, 0.3, 480, [&](int i) {
        if (i == 5) m.setParam(h, "p", 2.0f);
    });
    CHECK(edgesAt(s, {0, 3600}));
    silence(m);
    // The release of an adsr is the body's
    h = m.play2D("ring");
    render(m, 0.3);
    m.stop(h);
    s = render(m, 0.3);
    CHECK(s[1200] > 0.5f && s[1200] < 0.6f && !m.playing(h));
    // From a point: past the start part. From 0: with it
    h = m.play2D("e");
    m.seek(h, 0.05);
    s = render(m, 0.1);
    CHECK(closeTo(s[10], 0.1, 0.001) && m.playhead(h).part == Part::Body);
    m.seek(h, 0.0);
    s = render(m, 0.3);
    CHECK(closeTo(s[1200], 0.5, 0.001) && closeTo(s[6000], 0.1, 0.001));
    silence(m);
}

// A loop that is stopped fades out over its seams like a plain one, and with an end part beside it
void testFadeOverSeam() {
    const std::string loop = "spatial false\nloop true\nlength 0.5\ntrack a\nclip c long\nc.in a\nc.to 0.5\n", release = "modulator life adsr\nlife.release 1\ncurve life volume 0:0 1:1\n";
    const std::vector<EventDef> defs = events("event plain\nspatial false\nloop true\nclips step\n\nevent once\n" + loop + "\nevent held\n" + loop + "c.loop true\n\nevent adsr\n" + loop +
                                              release + "\nevent plainadsr\nspatial false\nloop true\nclips step\n" + release + "\nevent ends\nfadeIn 0.9\n" + loop +
                                              "clip off blip\noff.part end\noff.volume 0.2\n\nevent late\n" + loop + "clip on long\non.part start\non.to 0.3\n");
    for (const size_t block : {size_t{480}, size_t{800}, size_t{1111}}) {
        const auto fade = [&](const char* name, float seconds) {
            Quiet q;
            q.mixer.setEvents(defs);
            const Handle h = q.mixer.play2D(name);
            render(q.mixer, 1.1, block);
            q.mixer.stop(h, seconds);
            std::vector<float> s = render(q.mixer, 1.2, block);
            CHECK(!q.mixer.playing(h));
            return s;
        };
        const std::vector<float> plain = fade("plain", 1.0f), plainAdsr = fade("plainadsr", 0.0f);
        CHECK(plain[36000] > 0.1f && plainAdsr[36000] > 0.05f);
        for (const char* name : {"once", "held", "adsr"}) {
            const bool adsr = std::string(name) == "adsr";
            const std::vector<float> s = fade(name, adsr ? 0.0f : 1.0f), &want = adsr ? plainAdsr : plain;
            float off = 0.0f;
            for (size_t i = 100; i < 48000; ++i) off = std::max(off, std::fabs(s[i] - want[i]));
            CHECK(off < 0.02f); // a step of the fade at most
        }
        // The end part is over long before the fade; a new round doesn't fade in again
        const std::vector<float> s = fade("ends", 1.0f);
        CHECK(closeTo(s[1200], plain[1200] + 0.1, 0.02) && std::fabs(s[24000] - plain[24000]) < 0.02f && std::fabs(s[36000] - plain[36000]) < 0.02f);
    }
    // Stopped during the start part: no round ever comes
    Quiet q;
    q.mixer.setEvents(defs);
    const Handle h = q.mixer.play2D("late");
    render(q.mixer, 0.2);
    q.mixer.stop(h, 2.0f);
    const std::vector<float> s = render(q.mixer, 1.0);
    CHECK(s[2400] > 0.3f && peakOf(s, 0.11, 1.0) == 0.0f && !q.mixer.playing(h));
}

// Edited while it is paused: it goes on at the very same place
void testEditedInPause() {
    // Clips that are changed themselves (by less than a frame, not to be heard) are opened again, at the place that was counted
    const auto text = [](const std::string& fadeOut, bool clips) {
        const auto of = [&](const char* id) { return clips ? std::string(id) + ".fadeOut " + fadeOut + "\n" : std::string(); };
        return "event one\nspatial false\nfadeOut " + fadeOut + "\ntrack a\nclip c slow\nc.in a\n" + of("c") + "\nevent three\nspatial false\nfadeOut " + fadeOut +
               "\nloop true\nclips quiet\nclip on long\non.part start\non.to 0.5\n" + of("on") + "clip off long\noff.part end\noff.to 0.5\n" + of("off");
    };
    for (const auto& kind : {std::pair<size_t, bool>{480, false}, {800, false}, {480, true}, {800, true}}) {
        const size_t block = kind.first;
        const bool reopened = kind.second;
        Quiet q;
        Mixer& m = q.mixer;
        const auto pauseAndEdit = [&](Handle h) { // twice, so nothing adds up
            m.pause(h);
            for (const char* fadeOut : {"0.000001", "0.000002"}) {
                render(m, 1.0, block);
                m.setEvents(events(text(fadeOut, reopened)));
            }
            render(m, 0.5, block);
            m.pause(h, false);
        };
        m.setEvents(events(text("0", false)));
        Handle h = m.play2D("one"); // rises to 1 in 4 s
        render(m, 0.5, block);
        pauseAndEdit(h);
        CHECK(closeTo(m.playhead(h).seconds, 0.5, 0.001));
        std::vector<float> s = render(m, 0.5, block);
        CHECK(closeTo(s[12000], 0.1875, 0.001) && closeTo(m.playhead(h).seconds, 1.0, 0.03));
        render(m, 2.9, block);
        CHECK(m.playing(h));
        render(m, 0.2, block);
        CHECK(!m.playing(h));
        // In its start part: the body comes when that is over
        h = m.play2D("three");
        render(m, 0.2, block);
        const double left = 0.5 - 0.2;
        pauseAndEdit(h);
        s = render(m, 0.6, block);
        CHECK(m.playhead(h).part == Part::Body && closeTo(s[2400], 0.5, 0.001) && edgesAt(s, {0, left * 48000.0}));
        // In its end part: that plays to its end
        m.stop(h);
        render(m, 0.2, block);
        CHECK(m.playhead(h).part == Part::End);
        pauseAndEdit(h);
        s = render(m, 0.25, block);
        CHECK(m.playing(h) && closeTo(s[2400], 0.5, 0.001) && closeTo(s[11000], 0.5, 0.001));
        s = render(m, 0.2, block);
        CHECK(!m.playing(h) && peakOf(s, 0.1, 0.2) == 0.0f);
        silence(m);
    }
}

// What comes after a start part is picked when that is nearly over
void testBodyPickedLate() {
    const std::string parts = "clip on long\non.part start\non.to 0.6\nparameter wet\nwet.max 1\ngroup g switch\ng.param wet\nclip dry quiet\ndry.in g\ndry.when 0\nclip rain step\nrain.in g\nrain.when 1\nrain.volume 0.5\n";
    for (const char* loop : {"loop true\n", "loop true\nlength 0.1\n"}) {
        for (const size_t block : kBlocks) {
            Quiet q;
            Mixer& m = q.mixer;
            m.setEvents(events("event e\nspatial false\n" + (loop + parts)));
            const auto levelAfter = [&](double changed) {
                const Handle h = m.play2D("e");
                render(m, changed, block);
                m.setParam(h, "wet", 1.0f);
                const size_t done = static_cast<size_t>(std::ceil(changed * 48000.0 / static_cast<double>(block))) * block;
                const std::vector<float> s = render(m, 0.7 - changed, block);
                const size_t at = 28800 - done;
                CHECK(s[at - 100] > 0.49f); // the start part to its end
                const float level = s[at + 1000];
                silence(m);
                return level;
            };
            CHECK(closeTo(levelAfter(0.2), 0.25, 0.001));
            CHECK(closeTo(levelAfter(0.5), 0.1, 0.001)); // too late
            // A seek needs it at once
            const Handle h = m.play2D("e");
            render(m, 0.1, block);
            m.seek(h, 0.05);
            const std::vector<float> s = render(m, 0.05, block);
            CHECK(closeTo(s[1000], 0.1, 0.001) && m.playhead(h).part == Part::Body);
            silence(m);
        }
    }
}

void testClipShape() {
    const std::string text = "event cut\nspatial false\nclip c rise\nc.from 0.25\nc.to 0.75\n\n"
                             "event faded\nspatial false\nclip c long\nc.from 0.1\nc.to 0.6\nc.fadeIn 0.1\nc.fadeOut 0.2\n\n"
                             "event round\nspatial false\nclip c rise\nc.from 0.25\nc.to 0.5\nc.loop true\nc.fadeIn 0.1\nc.fadeOut 0.1\n\n"
                             "event nothing\nspatial false\nclip c rise\nc.from 5\n";
    for (const bool stream : {false, true}) {
        std::vector<EventDef> defs = events(text);
        for (EventDef& e : defs) e.stream = stream;
        const auto play = [&](const char* name, double seconds, bool& ended) {
            const auto once = [&](std::chrono::milliseconds wait) {
                Quiet q;
                q.mixer.setEvents(defs);
                const Handle h = q.mixer.play2D(name);
                std::vector<float> s = renderLeft(q.mixer, seconds, [](int) {}, wait);
                while (!s.empty() && s.back() == 0.0f) s.pop_back(); // steady() is about what comes before
                ended = !q.mixer.playing(h);
                return s;
            };
            return stream ? steady(0.02, once) : once({});
        };
        bool ended = false;
        std::vector<float> s = play("cut", 0.6, ended);
        CHECK(ended && edgesAt(s, {0}) && closeTo(static_cast<double>(s.size() - g_late), 24000, 1.0));
        CHECK(closeTo(s[g_late], 0.25, 0.001) && closeTo(s[12000], 0.5, 0.001) && closeTo(s[23999], 0.75, 0.001));
        s = play("faded", 0.45, ended);
        CHECK(!ended && s[0] < 0.001f && closeTo(s[2400], 0.25, 0.002) && closeTo(s[4800], 0.5, 0.002) && closeTo(s[14000], 0.5, 0.001) && closeTo(s[19200], 0.25, 0.002));
        s = play("round", 2.6, ended); // loops without a gap, over more than one page of a stream; fades in once, never out
        CHECK(!ended && closeTo(s[2400], 0.15, 0.002) && closeTo(s[11999], 0.5, 0.001));
        bool right = true;
        for (size_t i = 12000; i + g_late < s.size(); ++i) right = right && std::fabs(s[i + g_late] - (0.25f + static_cast<float>(i % 12000) / 48000.0f)) < 0.001f;
        CHECK(right);
    }
    Quiet q;
    q.mixer.setEvents(events(text));
    q.mixer.play2D("nothing");
    frame(q.mixer);
    CHECK(culls(q.mixer, "nothing", "missing clip") == 1);
    const Handle h = q.mixer.play2D("cut");
    frame(q.mixer);
    const std::vector<PartInfo> parts = partsOf(q.mixer, h); // of the whole file
    CHECK(parts.size() == 1 && closeTo(parts[0].seconds, 0.25 + 800.0 / 48000.0, 0.01) && closeTo(parts[0].length, 1.0, 1e-4));
}

void testPicking() {
    Quiet q;
    Mixer& m = q.mixer;
    const std::string clips = "clips a b c d e\n", groups = "group g GROUP\ng.clips a b c d e\n";
    const auto sequence = [&](const std::string& event, int plays) {
        m.stopAll();
        m.setEvents({});
        m.setEvents(events("event e\nspatial false\n" + event));
        std::vector<std::string> out;
        for (int i = 0; i < plays; ++i) {
            const Handle h = m.play2D("e");
            m.update(1.0 / 60.0);
            const std::vector<PartInfo> parts = partsOf(m, h);
            CHECK(parts.size() == 1);
            out.push_back(parts.empty() ? "" : parts[0].clip);
            m.stopAll();
        }
        return out;
    };
    for (const std::string& event : {"container shuffle\n" + clips, std::string("group g shuffle\ng.clips a b c d e\n")}) {
        const std::vector<std::string> s = sequence(event, 500);
        for (size_t bag = 0; bag + 5 <= s.size(); bag += 5) CHECK(std::set<std::string>(s.begin() + static_cast<long>(bag), s.begin() + static_cast<long>(bag) + 5).size() == 5);
        size_t twice = 0;
        for (size_t i = 1; i < s.size(); ++i) twice += s[i] == s[i - 1];
        CHECK(twice == 0);
    }
    for (const std::string& event : {"avoid 2\n" + clips, std::string("group g random\ng.avoid 2\ng.clips a b c d e\n"), "avoid 3\nweights 1 1 1 5 1\n" + clips}) {
        const size_t avoid = event.find("avoid 3") == std::string::npos ? 2 : 3;
        const std::vector<std::string> s = sequence(event, 500);
        std::map<std::string, int> count;
        bool again = false;
        for (size_t i = 0; i < s.size(); ++i) {
            ++count[s[i]];
            for (size_t back = 1; back <= avoid && back <= i; ++back) again = again || s[i] == s[i - back];
        }
        CHECK(!again && count.size() == 5);
        if (avoid == 3) CHECK(count["d"] > count["a"]);
    }
    std::vector<std::string> s = sequence("avoid 9\nclips a b c\n", 30); // more than there are: a round, as it began
    for (size_t i = 3; i < s.size(); ++i) CHECK(s[i] == s[i - 3]);
    s = sequence("avoid 0\nclips a b\n", 200);
    size_t twice = 0;
    for (size_t i = 1; i < s.size(); ++i) twice += s[i] == s[i - 1];
    CHECK(twice > 60 && twice < 140);

    // Chance, of an event and of its parts
    m.setEvents(events("event never\nspatial false\nclips a\nchance 0\n\nevent half\nspatial false\nclips a\nchance 0.5\n\nevent parts\nspatial false\ncontainer layer\nclips a\n"
                       "clip c b\nc.chance 0.5\n\nevent all\nspatial false\nclip c b\nc.chance 0\n\n"
                       "event rain\nspatial false\nclips a\nchance 0.5\nrepeatMin 0.05\nrepeatMax 0.05\n\n"
                       "event drops\nspatial false\nclip c a\nc.chance 0.5\nrepeatMin 0.05\nrepeatMax 0.05\n"));
    int sounded = 0, both = 0;
    for (int i = 0; i < 400; ++i) {
        const Handle never = m.play2D("never"), half = m.play2D("half"), parts = m.play2D("parts");
        m.update(1.0 / 60.0);
        CHECK(!m.playing(never) && m.playing(parts));
        sounded += m.playing(half);
        both += partsOf(m, parts).size() == 2;
        m.stopAll();
    }
    CHECK(sounded > 150 && sounded < 250 && both > 150 && both < 250);
    CHECK(!m.culls().empty() && culls(m, "never", "chance") > 0);
    m.play2D("all");
    m.update(1.0 / 60.0);
    CHECK(culls(m, "all", "nothing picked") == 1);
    for (const char* name : {"rain", "drops"}) { // goes on after a miss
        const Handle h = m.play2D(name);
        int waits = 0, plays = 0;
        bool waiting = false;
        for (int i = 0; i < 1200; ++i) {
            frame(m);
            const Playhead p = m.playhead(h);
            waits += p.waiting && !waiting;
            plays += !p.waiting && waiting;
            waiting = p.waiting;
        }
        CHECK(m.playing(h) && plays > 30 && plays < 160);
        m.stopAll();
    }
}

void testScatter() {
    Quiet q;
    Mixer& m = q.mixer;
    const std::string text = "scatterMin 3\nscatterMax 6\nscatterHeight 1\nclips a\n";
    m.setEvents(events("event e\nmaxInstances 100\n" + text + "\nevent track\nmaxInstances 100\ntrack t\nclip c a\nc.in t\n" + "scatterMin 3\nscatterMax 6\nscatterHeight 1\n"));
    for (const char* name : {"e", "track"}) {
        double inner = 0.0, count = 0.0;
        float left = 0.0f, right = 0.0f, most = 0.0f;
        for (int round = 0; round < 10; ++round) {
            for (int i = 0; i < 30; ++i) m.play(name, {10, 2, 0});
            m.update(1.0 / 60.0);
            std::vector<Emitter> emitters;
            m.emitters(emitters);
            CHECK(emitters.size() == 30);
            for (const Emitter& e : emitters) {
                const float x = e.position.x - 10, y = e.position.y - 2, z = e.position.z, r = std::sqrt(x * x + z * z);
                CHECK(r >= 2.999f && r <= 6.001f && std::fabs(y) <= 1.0f);
                most = std::fmax(most, std::fabs(y));
                left = std::fmin(left, x);
                right = std::fmax(right, x);
                inner += r < std::sqrt((9.0f + 36.0f) / 2.0f); // half of the area
                ++count;
            }
            m.stopAll();
        }
        CHECK(inner / count > 0.4 && inner / count < 0.6 && left < -5.0f && right > 5.0f && most > 0.8f);
    }
    std::vector<VoiceInfo> voices;
    m.play2D("e");
    frame(m);
    m.voices(voices);
    CHECK(voices.size() == 1 && voices[0].distance == 0.0f);
}

// Values that are no numbers and states nobody has leave the last value alone
void testGiven() {
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(events("event e\nspatial false\nloop true\nclips long\nparameter surface\nsurface.max 5\nsurface.default 1\nsurface.state wood 3\n\n"
                       "event plain\nspatial false\nloop true\nclips long\nparam p\nvolumeAtMin 0\nvolumeAtMax 1\n"));
    const auto surface = [&](Handle h) {
        m.update(1.0 / 60.0);
        std::vector<ValueInfo> values;
        m.values(h, values);
        return values.empty() ? -1.0f : values[0].value;
    };
    const auto told = [&] { return std::count_if(q.log.begin(), q.log.end(), [](const std::string& l) { return l.find("has no state") != std::string::npos; }); };
    Handle h = m.play2D("e", {stateParam("surface", "typo")});
    CHECK(surface(h) == 1.0f && told() == 0); // the default
    m.stopAll();
    h = m.play2D("e");
    m.setParam(h, "surface", 2.0f);
    m.setParam(h, "surface", "typo");
    CHECK(surface(h) == 2.0f && told() == 1);
    m.setParam(h, "surface", "typo");
    m.setParam(h, "surface", std::nanf(""));
    m.setParam(h, "surface", std::numeric_limits<float>::infinity());
    CHECK(surface(h) == 2.0f && told() == 1);
    m.setParam(h, "surface", "wood");
    CHECK(surface(h) == 3.0f);
    m.stopAll();
    m.setGlobalParam("surface", 4.0f);
    m.setGlobalParam("surface", "typo");
    m.setGlobalParam("surface", -std::numeric_limits<float>::infinity());
    h = m.play2D("e");
    CHECK(surface(h) == 4.0f && told() == 2);
    m.stopAll();
    h = m.play2D("plain", {{"p", 0.5f}});
    m.setParam(h, "p", std::nanf(""));
    CHECK(closeTo(peakOf(render(m, 0.1), 0.05, 0.1), 0.25, 0.001));
    m.stopAll();
    m.play2D("plain", {{"p", std::nanf("")}}); // as if it weren't given
    CHECK(peakOf(render(m, 0.1), 0.05, 0.1) == 0.0f);
    m.stopAll();
    // "send.<bus>" is one name, whatever dots the bus has: not a volume of a part "send.hall"
    m.setEvents(events("event e\nspatial false\nclips long\nparameter p\ncurve p send.hall.volume 0:0 1:0\n"));
    m.play2D("e");
    CHECK(closeTo(peakOf(render(m, 0.1), 0.05, 0.1), 0.5, 0.001));
}

// The files and measures of golden renders go to the real end
void testRenderedEnd() {
    EventFile f;
    f.events = events("event e\nspatial false\nloop true\nclips quiet\nclip off long\noff.part end\n\nevent tracks\nspatial false\ntrack a\nclip c blip\nc.in a\nc.at 1.2\nchance 0.01\n\n"
                      "event cut\nspatial false\nlength 0.5\nclip c blip\nc.loop true\n");
    Rendered r;
    std::string error;
    GoldenOptions options;
    options.loopSeconds = 0.5;
    const auto seconds = [&] { return static_cast<double>(r.samples.size() / r.channels) / r.sampleRate; };
    CHECK(renderEvent(f, "e", r, error, options) && closeTo(seconds(), 0.5 + 2.0, 0.03)); // `long` is 2 s
    CHECK(renderEvent(f, "tracks", r, error, options) && closeTo(seconds(), 1.25, 0.03));
    CHECK(renderEvent(f, "cut", r, error, options) && closeTo(seconds(), 0.5, 0.03));
}

void testStructureChecks() {
    EventFile f;
    f.events = events("event bad\nspatial false\nscatterMax 5\nchance 0\nlength 1\nloop true\nloopStart 1\nclips a\nclip never a\nnever.weight 0\nclip silent a\nsilent.chance 0\n"
                      "clip gone rise\ngone.from 2\nclip short rise\nshort.from 0.5\nshort.to 0.4\nclip long rise\nlong.to 3\nclip early a\nearly.at 1\n"
                      "track t\nclip late a\nlate.in t\nlate.at 1\ngroup g layer\ng.in t\ng.at 1.5\nclip inner a\ninner.in g\n\n"
                      "event good\nscatterMax 5\nlength 1\nloop true\nclips a\nclip c rise\nc.from 0.2\nc.to 1\ntrack t\nclip d a\nd.in t\nd.at 0.5\ngroup h random\nh.in t\nclip x a\nx.in h\n");
    const std::vector<Problem> problems = checkEvents(f);
    const auto count = [&](Issue issue, const std::string& detail, bool error = false) {
        return std::count_if(problems.begin(), problems.end(), [&](const Problem& p) { return p.issue == issue && p.name == "bad" && p.error == error && p.detail.starts_with(detail); });
    };
    CHECK(count(Issue::ScatterFlat, "") == 1 && count(Issue::LoopRegion, "1.00 s to 1.00 s") == 1);
    CHECK(count(Issue::NeverPlays, "chance") == 1 && count(Issue::NeverPlays, "never") == 1 && count(Issue::NeverPlays, "silent") == 1);
    CHECK(count(Issue::TrimOutside, "gone", true) == 1 && count(Issue::TrimOutside, "short", true) == 1 && count(Issue::TrimOutside, "long") == 1);
    CHECK(count(Issue::PastEnd, "late") == 1 && count(Issue::PastEnd, "g") == 1 && count(Issue::PastEnd, "") == 2 && count(Issue::TimelineIgnored, "early") == 1);
    CHECK(problems.size() == 11);
    if (problems.size() != 11)
        for (const Problem& p : problems) std::printf("  %s: %s %s\n", p.name.c_str(), issueText(p.issue), p.detail.c_str());
}

} // namespace

void structureTests() {
    writeShape("blip", 2400, false);
    writeShape("step", 4800, false);
    writeShape("long", 96000, false);
    writeShape("rise", 48000, true);
    writeShape("slow", 192000, true);
    for (const char* name : {"a", "b", "c", "d", "e"}) writeShape(name, 2400, false);
    { // a flat one at 0.1
        Rendered r;
        r.channels = 1;
        r.sampleRate = 48000;
        r.samples.assign(4800, 0.1f);
        const std::string bytes = mkaudio::writeWav(r);
        if (FILE* f = std::fopen(clipFile("quiet").c_str(), "wb")) {
            std::fwrite(bytes.data(), 1, bytes.size(), f);
            std::fclose(f);
        }
    }
    measureLate();
    testTimeline();
    testTimelineFades();
    testAbsurdTimes();
    testAbsurdScatter();
    testLoop();
    testTimelineTransport();
    testStartSustainEnd();
    testFadeOverSeam();
    testEditedInPause();
    testBodyPickedLate();
    testClipShape();
    testPicking();
    testScatter();
    testGiven();
    testRenderedEnd();
    testStructureChecks();
    for (const char* name : {"blip", "step", "long", "rise", "slow", "quiet", "a", "b", "c", "d", "e"}) std::remove(clipFile(name).c_str());
}
