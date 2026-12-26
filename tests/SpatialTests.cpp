// Sounds in space: size, cones, what walls let through, several listeners, 5.1 and 7.1 (MixerSpace.cpp, Surround.cpp)
#include "Format2Golden.h"
#include "TestKit.h"

#include "mkaudio/Check.h"

#include "../src/Surround.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kTone = "mkaudio_s_tone.wav", kHigh = "mkaudio_s_high.wav", kLow = "mkaudio_s_low.wav";
const std::string kSpatial = std::string(MKAUDIO_TESTS_DIR) + "/golden/spatial";
constexpr float kLevel = 16000.0f / 32768.0f; // of the clips

struct Place { // a mixer without a device, and the peak of every channel
    Mixer mixer;
    explicit Place(Speakers speakers = Speakers::Stereo, uint32_t listeners = 1) {
        Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.speakers = speakers;
        desc.maxListeners = listeners;
        CHECK(mixer.init(desc));
        mixer.setListener({}, {0.0f, 0.0f, 1.0f});
    }
    std::vector<float> run(double seconds) {
        const uint32_t channels = mixer.channels();
        std::vector<float> peaks(channels), out(size_t{480} * channels);
        for (int i = 0; i < static_cast<int>(seconds * 100.0 + 0.5); ++i) {
            mixer.update(0.01);
            CHECK(mixer.render(out.data(), 480) == 480);
            for (size_t s = 0; s < out.size(); ++s) peaks[s % channels] = std::fmax(peaks[s % channels], std::fabs(out[s]));
        }
        return peaks;
    }
    std::vector<float> settled(double seconds = 0.1) { // after what is still on its way
        run(0.3);
        return run(seconds);
    }
};

EventDef placed(const char* name, const std::string& file) { // loops, and isn't quieter up to 50 m
    EventDef e = event(name, file);
    e.spatial = e.loop = true;
    e.minDistance = 50.0f;
    e.maxDistance = 100.0f;
    return e;
}
VoiceInfo only(const Mixer& mixer) {
    std::vector<VoiceInfo> all;
    mixer.voices(all);
    CHECK(all.size() == 1);
    return all.empty() ? VoiceInfo{} : all[0];
}

void testSize() {
    Place p;
    EventDef big = placed("big", kTone);
    big.size = 2.0f;
    p.mixer.setEvents({placed("point", kTone), big});
    Handle h = p.mixer.play("point", {2.0f, 0.0f, 0.0f});
    std::vector<float> s = p.settled();
    CHECK(closeTo(s[1], kLevel, 0.01) && s[0] < 0.21f * kLevel);
    p.mixer.stop(h);
    h = p.mixer.play("big", {2.0f, 0.0f, 0.0f}); // 90 degrees wide
    s = p.settled();
    CHECK(closeTo(only(p.mixer).spread, 90.0, 0.1) && closeTo(s[1], 0.8 * kLevel, 0.01) && closeTo(s[0], 0.2 * kLevel, 0.01)); // together as loud as one ahead
    p.mixer.setPosition(h, {0.001f, 0.0f, 0.0f}); // inside: all around, no louder
    s = p.settled();
    CHECK(only(p.mixer).spread > 359.0f && closeTo(s[0], 0.5 * kLevel, 0.01) && closeTo(s[1], 0.5 * kLevel, 0.01));
    float before = only(p.mixer).spread; // it doesn't jump at its edge
    for (float x = 0.1f; x < 4.0f; x += 0.05f) {
        p.mixer.setPosition(h, {x, 0.0f, 0.0f});
        p.mixer.update(0.01);
        const float now = only(p.mixer).spread;
        CHECK(now < before && before - now < 15.0f);
        before = now;
    }
}

void testCone() {
    Place p;
    EventDef horn = placed("horn", kTone);
    horn.coneInner = 90.0f;
    horn.coneOuter = 180.0f;
    horn.coneVolume = 0.25f;
    EventDef dull = placed("dull", kHigh);
    dull.coneInner = dull.coneOuter = 90.0f;
    dull.coneLowpass = 300.0f;
    p.mixer.setEvents({horn, dull});
    Handle h = p.mixer.play("horn", {0.0f, 0.0f, 3.0f});
    const auto level = [&](double degrees) { // it looks this far off the listener
        const double a = degrees / 57.29577951;
        p.mixer.setDirection(h, {static_cast<float>(std::sin(a)), 0.0f, static_cast<float>(-std::cos(a))});
        return static_cast<double>(p.settled()[0]) / (0.5 * static_cast<double>(kLevel));
    };
    CHECK(closeTo(static_cast<double>(p.settled()[0]), 0.5 * static_cast<double>(kLevel), 0.01)); // nobody said where it looks
    CHECK(closeTo(level(0.0), 1.0, 0.02) && closeTo(level(44.0), 1.0, 0.02) && closeTo(level(67.5), 0.625, 0.02) && closeTo(level(91.0), 0.25, 0.02) && closeTo(level(180.0), 0.25, 0.02));
    p.mixer.stop(h);
    h = p.mixer.play("dull", {0.0f, 0.0f, 3.0f});
    CHECK(level(0.0) > 0.95 && level(180.0) < 0.1 && level(0.0) > 0.95); // the filter came while it played, and opens again
}

void testWalls() {
    Place p;
    EventDef own = placed("own", kHigh), plain = placed("plain", kTone);
    own.occlusionVolume = 0.5f;
    own.occlusionLowpass = 0.0f;
    plain.occlusionLowpass = 0.0f;
    p.mixer.setEvents({own, plain});
    const float open = 0.5f * kLevel;
    Handle h = p.mixer.play("own", {0.0f, 0.0f, 3.0f});
    p.mixer.setOcclusion(h, 1.0f);
    CHECK(closeTo(p.settled()[0], 0.5 * open, 0.01)); // what the event says
    p.mixer.setOcclusion(h, {1.0f, 0.2f, 0.0f});
    CHECK(closeTo(p.settled()[0], 0.2 * open, 0.01) && only(p.mixer).blocked == 1.0f);
    p.mixer.setOcclusion(h, {0.5f, 0.2f, 20000.0f});
    CHECK(closeTo(p.settled()[0], 0.6 * open, 0.01));
    p.mixer.setOcclusion(h, {1.0f, 0.0f, 0.0f}, 1); // nobody hears it there
    CHECK(closeTo(p.settled()[0], 0.6 * open, 0.01));
    p.mixer.setOcclusion(h, {1.0f, 1.0f, 300.0f}); // a lowpass the event has none for
    CHECK(p.settled()[0] < 0.1f * open);
    p.mixer.setOcclusion(h, Occlusion{});
    CHECK(closeTo(p.settled()[0], open, 0.01));
    p.mixer.stop(h);
    // No step when it comes, goes and changes
    h = p.mixer.play("plain", {0.0f, 0.0f, 3.0f});
    const std::vector<float> s = renderLeft(p.mixer, 1.0, [&](int i) {
        if (i == 15) p.mixer.setOcclusion(h, {1.0f, 0.3f, 900.0f});
        if (i == 23) p.mixer.setOcclusion(h, 1.0f); // a wall nobody knows behind one of a material
        if (i == 30) p.mixer.setOcclusion(h, {1.0f, 0.8f, 5000.0f});
        if (i == 45) p.mixer.setOcclusion(h, Occlusion{});
    });
    float step = 0.0f;
    for (size_t i = 4800; i < s.size(); ++i) step = std::fmax(step, std::fabs(s[i] - s[i - 1]));
    CHECK(step < 0.03f); // 440 Hz moves 0.014 at most
}

void testListeners() {
    Place p(Speakers::Stereo, 2);
    p.mixer.setEvents({placed("hum", kTone)});
    const auto ears = [&](float a, float b) {
        const ListenerDef two[] = {{{a, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}}, {{b, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}}};
        p.mixer.setListeners(two);
    };
    ears(0.0f, 10.0f);
    const Handle h = p.mixer.play("hum", {5.2f, 0.0f, 0.0f});
    std::vector<float> s = p.settled();
    CHECK(only(p.mixer).listener == 1 && closeTo(only(p.mixer).distance, 4.8, 0.01) && s[0] > 4.0f * s[1]); // to the left of the second one, heard once
    CHECK(closeTo(s[0], kLevel, 0.01));
    p.mixer.setPosition(h, {4.9f, 0.0f, 0.0f});
    p.run(0.1);
    CHECK(only(p.mixer).listener == 1); // hardly nearer
    p.mixer.setPosition(h, {4.0f, 0.0f, 0.0f});
    s = p.settled();
    CHECK(only(p.mixer).listener == 0 && closeTo(only(p.mixer).distance, 4.0, 0.01) && s[1] > 4.0f * s[0]);
    p.mixer.setPosition(h, {9.0f, 0.0f, 0.0f});
    p.run(0.1);
    CHECK(only(p.mixer).listener == 1);
    p.mixer.setListener({}, {0.0f, 0.0f, 1.0f}); // one again
    p.run(0.1);
    CHECK(only(p.mixer).listener == 0 && closeTo(only(p.mixer).distance, 9.0, 0.01) && closeTo(only(p.mixer).position.x, 9.0, 0.001));
    // A mixer for one takes one
    Place one;
    const ListenerDef two[] = {{{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}}, {{5.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}}};
    one.mixer.setEvents({placed("hum", kTone)});
    one.mixer.setListeners(two);
    one.mixer.play("hum", {5.0f, 0.0f, 0.0f});
    one.run(0.1);
    CHECK(only(one.mixer).listener == 0 && closeTo(only(one.mixer).distance, 4.0, 0.01));
}

void testSurroundGains() {
    float g[kMaxChannels];
    const auto power = [&] {
        double sum = 0.0;
        for (const float x : g) sum += static_cast<double>(x) * static_cast<double>(x);
        return sum;
    };
    for (const uint32_t channels : {6u, 8u}) {
        for (int a = -180; a <= 180; a += 5)
            for (const float focus : {0.0f, 0.4f, 1.0f}) {
                const double r = a / 57.29577951;
                surroundGains({static_cast<float>(std::sin(r)), 0.2f, static_cast<float>(std::cos(r))}, focus, channels, g);
                CHECK(closeTo(power(), 0.5, 0.001) && g[3] == 0.0f);
            }
        surroundGains({0.0f, 0.0f, 4.0f}, 1.0f, channels, g);
        CHECK(closeTo(g[2], 0.7071, 0.001) && g[0] < 0.001f && g[1] < 0.001f);
        surroundGains({0.5f, 0.0f, 0.8660254f}, 1.0f, channels, g); // 30 degrees to the right: the front right alone
        CHECK(closeTo(g[1], 0.7071, 0.001) && g[2] < 0.001f);
        surroundGains({}, 1.0f, channels, g); // at the listener: everywhere
        CHECK(g[0] > 0.0f && g[0] == g[1] && g[0] == g[2] && g[0] == g[4] && g[0] == g[5]);
    }
    surroundGains({-1.0f, 0.0f, 0.0f}, 1.0f, 8, g); // to the left is the left side speaker
    CHECK(closeTo(g[6], 0.7071, 0.001) && g[4] < 0.001f && g[0] < 0.001f);
    surroundGains({0.0f, 0.0f, -1.0f}, 1.0f, 6, g); // behind: both
    CHECK(closeTo(g[4], 0.5, 0.001) && closeTo(g[5], 0.5, 0.001));
}

void testSurround() {
    const uint32_t made = surroundsMade();
    {
        Place stereo;
        stereo.mixer.setEvents({placed("hum", kTone)});
        stereo.mixer.play("hum", {3.0f, 0.0f, 0.0f});
        stereo.run(0.1);
        CHECK(stereo.mixer.channels() == 2 && surroundsMade() == made);
        Place device(Speakers::Device); // without one it is stereo
        CHECK(device.mixer.channels() == 2);
    }
    for (const Speakers speakers : {Speakers::Surround51, Speakers::Surround71}) {
        Place p(speakers);
        const bool seven = speakers == Speakers::Surround71;
        CHECK(p.mixer.channels() == (seven ? 8u : 6u));
        EventDef dull = placed("dull", kHigh);
        dull.occlusionLowpass = 300.0f;
        dull.occlusionVolume = 1.0f;
        p.mixer.setEvents({placed("hum", kTone), event("flat", kTone), dull});
        Handle h = p.mixer.play("hum", {0.0f, 0.0f, 3.0f});
        std::vector<float> s = p.settled();
        CHECK(closeTo(s[2], 0.7071 * static_cast<double>(kLevel), 0.01) && s[0] < 0.01f && s[1] < 0.01f && s[3] == 0.0f && s[4] < 0.01f);
        p.mixer.setPosition(h, {0.0f, 0.0f, -3.0f});
        s = p.settled();
        CHECK(s[4] > 0.2f && closeTo(s[4], s[5], 0.01) && s[0] < 0.01f && s[2] < 0.01f && s[3] == 0.0f);
        p.mixer.stop(h);
        h = p.mixer.play("dull", {0.0f, 0.0f, 3.0f});
        CHECK(p.settled()[2] > 0.3f);
        p.mixer.setOcclusion(h, 1.0f); // the filter is before the speakers
        CHECK(p.settled()[2] < 0.05f);
        p.mixer.stop(h);
        p.run(0.1);
        p.mixer.play2D("flat"); // front left and right, as in stereo
        p.run(0.05);            // miniaudio plays a chunk again that a bus held when its last sound ended
        s = p.run(0.2);
        CHECK(closeTo(s[0], kLevel, 0.01) && closeTo(s[1], kLevel, 0.01) && s[2] == 0.0f && s[3] == 0.0f && s[4] == 0.0f && s[5] == 0.0f);
    }
}

void testSub() {
    for (const float sub : {0.0f, 1.0f}) {
        Place p(Speakers::Surround51);
        BusDef sfx;
        sfx.name = "sfx";
        sfx.sub = sub;
        p.mixer.setBuses({sfx});
        EventDef low = event("low", kLow), high = event("high", kHigh);
        low.loop = high.loop = true;
        low.bus = high.bus = "sfx";
        p.mixer.setEvents({low, high});
        const Handle h = p.mixer.play2D("low");
        std::vector<float> s = p.settled();
        CHECK(sub > 0.0f ? s[3] > 0.8f * kLevel && s[3] < 1.1f * kLevel : s[3] == 0.0f);
        CHECK(closeTo(s[0], kLevel, 0.01)); // the others keep their lows
        p.mixer.stop(h);
        p.mixer.play2D("high");
        CHECK(p.settled()[3] < 0.01f);
    }
    Place p(Speakers::Surround51); // and by a snapshot
    BusDef sfx;
    sfx.name = "sfx";
    p.mixer.setBuses({sfx});
    EventDef low = event("low", kLow);
    low.loop = true;
    p.mixer.setEvents({low});
    SnapshotDef deep;
    deep.name = "deep";
    deep.fade = 0.0f;
    deep.sets = {{"sfx", "sub", 1.0f}};
    p.mixer.setSnapshots({deep});
    p.mixer.play2D("low");
    CHECK(p.settled()[3] == 0.0f);
    p.mixer.setSnapshot("deep", true);
    CHECK(p.settled()[3] > 0.8f * kLevel);
}

void testChecks() {
    const std::string text = "@format audio-events 3\n\nmaterial wood volume 0.35 lowpass 1200\nmaterial wood\nmaterial glass volume 0.7\n\nevent flat\nclips a\nspatial false\nsize 2\nconeInner 90\nparameter p\ncurve p spread 0:0 1:360\n\n"
                             "event cone\nclips a\nconeInner 180\nconeOuter 90\nparameter p\ncurve p flat 0:0 1:1\ncurve p spread 0:0 1:90\n";
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(text, f, &messages) && messages.empty() && f.materials.size() == 3 && f.materials[0].volume == 0.35f && f.materials[0].lowpass == 1200.0f && f.materials[2].lowpass == 20000.0f);
    CheckOptions options;
    options.surfaces = {"wood", "stone", "stone", ""};
    const auto count = [&](Issue issue) {
        const std::vector<Problem> all = checkEvents(f, options);
        return std::count_if(all.begin(), all.end(), [&](const Problem& p) { return p.issue == issue; });
    };
    CHECK(count(Issue::MaterialTwice) == 1 && count(Issue::MaterialUnknown) == 1 && count(Issue::SpatialUnused) == 1 && count(Issue::ConeOrder) == 1 && count(Issue::UnknownTarget) == 0);
    f.materials.push_back({"default"});
    CHECK(count(Issue::MaterialUnknown) == 0);
    f.materials.clear(); // a project without materials isn't asked for them
    CHECK(count(Issue::MaterialUnknown) == 0);
    EventFile bad;
    messages.clear();
    CHECK(parseEvents("material\nmaterial a volume\nmaterial a loud 1\nmaterial a volume x\n", bad, &messages) && messages.size() == 4 && bad.materials.empty());
}

std::string renderSpatial(std::vector<Envelope>& out) {
    writeFormat2Clips();
    EventFile file;
    CHECK(parseEvents(readText(kSpatial + ".events"), file));
    resolveClips(file, format2Clip);
    const auto scene = [&](const char* name, uint32_t listeners, const std::function<void(Mixer&, Handle&, int)>& each) {
        Place p(Speakers::Stereo, listeners);
        p.mixer.setBuses(file.buses);
        p.mixer.setEvents(file.events);
        Handle h;
        out.push_back(renderScene(p.mixer, name, 100, [&](int i) { each(p.mixer, h, i); }));
    };
    scene("river_past", 1, [](Mixer& m, Handle& h, int i) {
        const Vec3 at{static_cast<float>(i - 50) * 0.4f, 0.0f, 1.0f};
        if (i == 0) h = m.play("river", at);
        m.setPosition(h, at);
    });
    scene("speaker_turns", 1, [](Mixer& m, Handle& h, int i) {
        if (i == 0) h = m.play("speaker", {3.0f, 0.0f, 3.0f});
        const float a = static_cast<float>(i) * 0.0628f;
        m.setDirection(h, {std::sin(a), 0.0f, std::cos(a)});
    });
    scene("rumble_near", 1, [](Mixer& m, Handle& h, int i) {
        const Vec3 at{static_cast<float>(100 - i) * 0.2f, 0.0f, 0.0f};
        if (i == 0) h = m.play("rumble", at);
        m.setPosition(h, at);
    });
    scene("swarm_opens", 1, [](Mixer& m, Handle& h, int i) {
        if (i == 0) h = m.play("swarm", {-4.0f, 0.0f, 0.0f});
        m.setParam(h, "open", static_cast<float>(i) * 0.01f);
    });
    const auto material = [&](const char* name) {
        for (const MaterialDef& d : file.materials)
            if (d.name == name) return Occlusion{1.0f, d.volume, d.lowpass};
        CHECK(!"no such material");
        return Occlusion{};
    };
    scene("walls", 1, [&](Mixer& m, Handle& h, int i) {
        if (i == 0) h = m.play("river", {8.0f, 0.0f, 3.0f});
        if (i == 20) m.setOcclusion(h, material("wood"));
        if (i == 50) m.setOcclusion(h, material("glass"));
        if (i == 75) m.setOcclusion(h, Occlusion{});
    });
    scene("two_ears", 2, [](Mixer& m, Handle& h, int i) {
        const ListenerDef two[] = {{{-6.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}}, {{6.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 1.0f, 0.0f}}};
        m.setListeners(two);
        const Vec3 at{static_cast<float>(i - 50) * 0.2f, 0.0f, 1.0f};
        if (i == 0) h = m.play("speaker", at);
        m.setPosition(h, at);
    });
    removeFormat2Clips();
    std::string text;
    for (const Envelope& e : out) text += writeEnvelope(e);
    return text;
}

void testSpatialGolden() {
    std::vector<Envelope> now;
    renderSpatial(now);
    CHECK(now.size() == 6);
    checkRecorded(kSpatial + ".golden", now);
}

} // namespace

int updateSpatialGolden() {
    std::vector<Envelope> now;
    const std::string text = "# The scenes of SpatialTests.cpp with spatial.events. mkaudio_tests --update-golden writes it\n" + renderSpatial(now);
    if (g_failed) return 1;
    std::ofstream(kSpatial + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kSpatial.c_str());
    return 0;
}

void spatialTests() {
    CHECK(writeWav(kTone, 0.5, 440.0) && writeWav(kHigh, 0.5, 4000.0) && writeWav(kLow, 0.5, 40.0));
    testSize();
    testCone();
    testWalls();
    testListeners();
    testSurroundGains();
    testSurround();
    testSub();
    testChecks();
    testSpatialGolden();
    for (const std::string& f : {kTone, kHigh, kLow}) std::remove(f.c_str());
}
