// Mixing: sends and returns, effects on buses and events, HDR, snapshots that set values, output presets, and changing all of it while it plays
#include "Format2Golden.h"
#include "TestKit.h"

#include "../src/Effects.h"
#include "../src/Tap.h"

#include <algorithm>
#include <atomic>
#include <fstream>

using namespace mkaudio;

namespace {

const std::string kTone = "mkaudio_x_tone.wav", kShort = "mkaudio_x_short.wav", kClick = "mkaudio_x_click.wav", kRecording = "mkaudio_x_ir.wav";
const std::string kMixing = std::string(MKAUDIO_TESTS_DIR) + "/golden/mixing";

// 32-bit float mono
void writeSamples(const std::string& path, const std::vector<float>& samples) {
    std::string out = "RIFF";
    const auto put = [&](uint32_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) out += static_cast<char>(v >> (8 * i) & 0xFF);
    };
    const auto size = static_cast<uint32_t>(samples.size() * 4);
    put(36 + size, 4);
    out += "WAVEfmt ";
    put(16, 4);
    put(3, 2);
    put(1, 2);
    put(48000, 4);
    put(48000 * 4, 4);
    put(4, 2);
    put(32, 2);
    out += "data";
    put(size, 4);
    out.append(reinterpret_cast<const char*>(samples.data()), size);
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(out.data(), static_cast<std::streamsize>(out.size()));
}

EffectDef effect(const char* id, EffectKind kind, std::initializer_list<std::pair<const char*, float>> values = {}) {
    EffectDef e = defaultEffect(kind);
    e.id = id;
    for (const auto& [name, value] : values) {
        bool found = false;
        const std::span<const EffectKey> keys = effectKeys(kind);
        for (size_t i = 0; i < keys.size(); ++i)
            if (std::strcmp(keys[i].name, name) == 0) {
                e.values[i] = value;
                found = true;
            }
        CHECK(found);
    }
    return e;
}
BusDef busDef(const char* name, const char* parent = "master") {
    BusDef b;
    b.name = name;
    b.parent = parent;
    return b;
}
size_t logged(const Quiet& q, const char* text) {
    return static_cast<size_t>(std::count_if(q.log.begin(), q.log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; }));
}
std::vector<float> renderBlocks(Mixer& mixer, size_t frames, uint32_t block) { // stereo
    std::vector<float> all(frames * 2);
    for (size_t f = 0; f < frames; f += block) {
        mixer.update(static_cast<double>(block) / 48000.0);
        const size_t n = std::min<size_t>(block, frames - f);
        CHECK(mixer.render(all.data() + f * 2, n) == n);
    }
    return all;
}
float apart(const std::vector<float>& a, const std::vector<float>& b, size_t from = 0) {
    float most = a.size() == b.size() ? 0.0f : 1e9f;
    for (size_t i = from; i < std::min(a.size(), b.size()); ++i) most = std::fmax(most, std::fabs(a[i] - b[i]));
    return most;
}

// ---------------------------------------------------------------- What is off costs nothing
void testOff() {
    const uint32_t taps = tapsMade(), chains = chainsBuilt();
    Quiet q;
    BusDef sfx = busDef("sfx"), master = busDef("master");
    sfx.eqLow = 3.0f;
    sfx.echoTime = 0.1f;
    sfx.compressor = sfx.reverb = true;
    master.limiter = true;
    q.mixer.setBuses({sfx, master});
    SnapshotDef s;
    s.name = "pause";
    s.buses = {{"sfx", 0.5f, 900.0f}};
    q.mixer.setSnapshots({s});
    EventDef e = event("tone", kTone), curved = event("curved", kTone);
    curved.params.emplace_back().name = "p";
    curved.curves.push_back({"p", "volume", {{0.0f, 1.0f}, {1.0f, 0.5f}}});
    q.mixer.setEvents({e, curved});
    q.mixer.play2D("tone");
    q.mixer.play2D("curved");
    q.mixer.setSnapshot("pause", true);
    CHECK(peakOf(renderLeft(q.mixer, 0.5), 0.0, 0.5) > 0.05f);
    q.mixer.setBuses({sfx, master});
    q.mixer.setEvents({e});
    renderLeft(q.mixer, 0.1);
    std::vector<HdrInfo> hdr;
    q.mixer.hdr(hdr);
    CHECK(tapsMade() == taps && chainsBuilt() == chains && hdr.empty() && q.log.empty());

    // The same samples to the bit with all of it in the file and turned off
    const auto play = [&](bool written) {
        Quiet m;
        BusDef low = sfx, top = master;
        EventDef one = curved, other = event("other", kShort);
        one.volumeRandom = other.pitchRandom = 0.2f;
        other.repeatMax = 0.05f;
        SnapshotDef pause = s;
        std::vector<SnapshotDef> snapshots{pause};
        if (written) {
            for (uint32_t kind = 0; kind < kEffectKinds; ++kind) {
                if (static_cast<EffectKind>(kind) == EffectKind::Convolution) continue; // it has no recording here
                EffectDef d = defaultEffect(static_cast<EffectKind>(kind));
                d.id = "x" + std::to_string(kind);
                d.on = false;
                (low.effects.size() < kMaxBusEffects ? low : top).effects.push_back(d);
            }
            one.loudness = 12.0f; // no bus has a window
            SnapshotDef high = s, night = s;
            high.name = "high";
            high.priority = 9;
            high.sets = {{"sfx", "x0.on", 1.0f}};
            night.name = "night";
            night.output = true;
            snapshots.push_back(high);
            snapshots.push_back(night);
        }
        m.mixer.setBuses({low, top});
        m.mixer.setSnapshots(snapshots);
        m.mixer.setEvents({one, other});
        m.mixer.play2D("curved");
        m.mixer.play2D("other");
        m.mixer.setSnapshot("pause", true);
        return renderLeft(m.mixer, 1.0);
    };
    const std::vector<float> plain = play(false);
    CHECK(peakOf(plain, 0.0, 0.5) > 0.05f && plain == play(true) && chainsBuilt() > chains);
}

// Mute and solo go by where the sound comes to: returns too
void testReturns() {
    const float full = 16000.0f / 32768.0f;
    EventDef dry = event("dry", kTone), wet = event("wet", kTone);
    dry.loop = wet.loop = true;
    dry.volume = 0.1f;
    dry.bus = "ui";
    wet.sends = {{"hall", 0.5f}, {"cave", 0.25f}};
    const auto play = [&](bool byBus) { // the sends are the event's, or its bus's
        Quiet q;
        BusDef sfx = busDef("sfx");
        EventDef e = wet;
        if (byBus) std::swap(sfx.sends, e.sends);
        q.mixer.setBuses({sfx, busDef("fx"), busDef("hall", "fx"), busDef("cave", "fx")});
        q.mixer.setEvents({dry, e});
        q.mixer.play2D("dry");
        q.mixer.play2D("wet");
        // As gains on the left: how loud all of it is (the copies are a frame apart at most)
        const auto level = [&](const Audition& a, double want) {
            q.mixer.setAudition(a);
            renderLeft(q.mixer, 0.2);
            const float now = peakOf(renderLeft(q.mixer, 0.1), 0.0, 0.1) / full;
            CHECK(closeTo(now, want, 0.01));
            if (!closeTo(now, want, 0.01)) std::printf("  %s: %g, not %g\n", byBus ? "bus" : "event", static_cast<double>(now), want);
        };
        level({}, 1.85);
        level({.muteBuses = {"hall"}}, 1.35);
        level({.muteBuses = {"fx"}}, 1.1); // above both
        level({.soloBuses = {"hall"}}, 0.5);
        level({.soloBuses = {"cave"}}, 0.25);
        level({.soloBuses = {"fx"}}, 0.75);
        level({.soloBuses = {"sfx"}}, 1.75); // a source with all of its sends
        level({.soloEvents = {"wet"}}, 1.75);
        level({.soloBuses = {"hall", "ui"}}, 0.6);
        level({.muteBuses = {"sfx"}, .soloBuses = {"hall"}}, 0.0);
        q.mixer.setAudition({.soloBuses = {"hall"}});
        q.mixer.setBuses({sfx, busDef("fx"), busDef("hall", "fx"), busDef("cave", "fx")}); // read again meanwhile
        level({.soloBuses = {"hall"}}, 0.5);
        level({}, 1.85);
        // A sound that ends under a solo leaves nothing to the next one in its place
        q.mixer.stopAll();
        renderLeft(q.mixer, 0.1);
        q.mixer.setAudition({.soloBuses = {"hall"}});
        const Handle h = q.mixer.play2D("wet");
        renderLeft(q.mixer, 0.2);
        q.mixer.stop(h);
        renderLeft(q.mixer, 0.2);
        q.mixer.setAudition({});
        renderLeft(q.mixer, 0.5);
        q.mixer.play2D("wet");
        level({}, 1.75);
    };
    play(false);
    play(true);

    // A single file is heard under any solo, also when its bus has sends
    Quiet q;
    q.mixer.setBuses({busDef("fx"), [] {
        BusDef ui = busDef("ui");
        ui.sends = {{"fx", 0.5f}};
        return ui;
    }()});
    q.mixer.setAudition({.soloEvents = {"other"}});
    for (int again = 0; again < 2; ++again) {
        q.mixer.playFile(kTone, 1.0f, 0.0, true);
        renderLeft(q.mixer, 0.2);
        CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.1), 0.0, 0.1) / full, 1.5, 0.01));
    }
}

// ---------------------------------------------------------------- Sends
void testSends() {
    for (const uint32_t block : {137u, 480u, 1024u}) {
        const auto play = [&](bool fromEvent, bool fromBus) {
            Quiet q;
            BusDef sfx = busDef("sfx");
            if (fromBus) sfx.sends = {{"hall", 1.0f}};
            q.mixer.setBuses({sfx, busDef("hall")});
            EventDef e = event("tone", kTone);
            if (fromEvent) e.sends = {{"hall", 1.0f}};
            q.mixer.setEvents({e});
            q.mixer.play2D("tone");
            return renderBlocks(q.mixer, 9600, block);
        };
        const std::vector<float> dry = play(false, false), fromSound = play(true, false), behindBus = play(false, true);
        std::vector<float> twice(dry.size()), late(dry.size());
        for (size_t i = 0; i < dry.size(); ++i) {
            twice[i] = dry[i] * 2.0f;
            late[i] = dry[i] + (i >= 2 ? dry[i - 2] : 0.0f); // one frame
        }
        CHECK(peakOf(dry, 0.0, 0.4) > 0.4f);
        CHECK(apart(fromSound, twice) <= 1.2e-7f && apart(behindBus, late) <= 1.2e-7f);
        if (apart(fromSound, twice) > 1.2e-7f || apart(behindBus, late) > 1.2e-7f)
            std::printf("  blocks of %u: %g, %g\n", block, static_cast<double>(apart(fromSound, twice)), static_cast<double>(apart(behindBus, late)));
    }
}

void testSendLoops() {
    Quiet q;
    EventDef e = event("tone", kTone);
    e.loop = true;
    e.bus = "a";
    q.mixer.setEvents({e});
    q.mixer.play2D("tone");
    BusDef a = busDef("a"), b = busDef("b"), c = busDef("c"), master = busDef("master");
    const auto sends = [&](const char* name) { return busInfo(q.mixer, name).sends.size(); };
    const auto fine = [&] { // it ends, and nothing grows
        const std::vector<float> s = renderLeft(q.mixer, 0.3);
        const float peak = peakOf(s, 0.0, 0.3);
        return peak > 0.1f && peak < 8.0f;
    };
    a.sends = {{"b", 0.5f}};
    b.sends = {{"a", 0.5f}};
    q.mixer.setBuses({a, b});
    CHECK(sends("a") == 1 && sends("b") == 0 && fine() && logged(q, "bus b: the send to a leads back to it") == 1);
    q.mixer.setBuses({a, b});
    CHECK(fine() && logged(q, "bus b: the send to a leads back to it") == 1); // said once
    b.sends = {{"c", 0.5f}};
    c.sends = {{"a", 0.5f}, {"master", 0.25f}};
    q.mixer.setBuses({a, b, c});
    CHECK(sends("a") == 1 && sends("b") == 1 && sends("c") == 1 && busInfo(q.mixer, "c").sends[0].bus == "master" && fine() && logged(q, "bus c: the send to a") == 1);
    b.sends.clear();
    b.parent = "a"; // a -> b -> a through the parent
    q.mixer.setBuses({a, b});
    CHECK(sends("a") == 0 && fine() && logged(q, "bus a: the send to b leads back to it") == 1);
    b.parent = "master"; // no loop any more
    q.mixer.setBuses({a, b});
    CHECK(sends("a") == 1 && fine());
    master.sends = {{"a", 1.0f}};
    a.sends = {{"a", 1.0f}, {"late", 0.5f}}; // to itself, and to one that isn't defined
    q.mixer.setBuses({a, master});
    CHECK(sends("master") == 0 && sends("a") == 1 && busInfo(q.mixer, "a").sends[0].bus == "late" && fine() && logged(q, "master can't send") == 1);
    // The amount alone changes without another tap
    const uint32_t taps = tapsMade();
    a.sends[1].amount = 0.75f;
    q.mixer.setBuses({a, master});
    CHECK(tapsMade() == taps && busInfo(q.mixer, "a").sends[0].amount == 0.75f && fine());
}

// One fader over two buses that aren't in each other
void testVca() {
    Quiet q;
    EventDef e = event("tone", kTone);
    e.loop = true;
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\nvca quiet 0.5\n\nmixbus sfx\nvca quiet\n\nmixbus ui\nvca quiet\nvolume 0.5\n", f, &messages) && messages.empty());
    CHECK(f.vcas.size() == 1 && f.buses.size() == 2 && f.buses[0].vcaVolume == 0.5f);
    CHECK(writeEvents(f).find("vca quiet 0.5\n") != std::string::npos && writeEvents(f).find("mixbus ui\nvolume 0.5\nvca quiet\n") != std::string::npos);
    q.mixer.setEvents({e});
    q.mixer.play2D("tone");
    const float full = peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2);
    q.mixer.setBuses(f.buses);
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full * 0.5f, 0.002));
    q.mixer.setVcaVolume("quiet", 0.5f); // the game's, on top
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full * 0.25f, 0.002));
    q.mixer.setBuses(f.buses); // read again: the game's stays
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full * 0.25f, 0.002));
    f.buses[0].vca.clear();
    q.mixer.setBuses(f.buses);
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full, 0.002));
}

void testSendCurve() {
    Quiet q;
    BusDef sfx = busDef("sfx");
    sfx.volume = 0.0f; // only the send is heard
    q.mixer.setBuses({sfx, busDef("ui.menu"), busDef("ui")});
    EventDef e = event("tone", kTone);
    e.loop = true;
    e.sends = {{"ui.menu", 0.5f}};
    ParamDef way;
    way.name = "far";
    way.max = 10.0f;
    e.params = {way};
    e.curves.push_back({"far", "send.ui.menu", {{0.0f, 1.0f}, {10.0f, 0.0f}}});
    EventDef cut = event("cut", kTone);
    cut.loop = true;
    cut.bus = "ui";
    cut.params = {way};
    cut.effects = {effect("dip", EffectKind::Eq, {{"eqMidHz", 440.0f}})};
    cut.curves.push_back({"far", "dip.eqMid", {{0.0f, 0.0f}, {10.0f, -24.0f}}});
    q.mixer.setEvents({e, cut});
    const float full = 16000.0f / 32768.0f;
    Handle h = q.mixer.play2D("tone", {{"far", 0.0f}});
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full * 0.5f, 0.002));
    q.mixer.setParam(h, "far", 5.0f);
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full * 0.25f, 0.002));
    q.mixer.setParam(h, "far", 10.0f);
    CHECK(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2) == 0.0f);
    q.mixer.stopAll();
    renderLeft(q.mixer, 0.1);
    h = q.mixer.play2D("cut", {{"far", 0.0f}});
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full, 0.002));
    q.mixer.setParam(h, "far", 10.0f);
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.4), 0.3, 0.4), full * std::pow(10.0f, -24.0f / 20.0f), 0.002));
}

// ---------------------------------------------------------------- Effects of an event
void testEventEffects() {
    // The distance comes after the effects: the same tone, only quieter
    const auto at = [](float distance, bool dirty) {
        Quiet q;
        EventDef e = event("tone", kTone);
        e.spatial = e.loop = true;
        if (dirty) e.effects = {effect("grit", EffectKind::Distortion, {{"drive", 30.0f}})};
        q.mixer.setListener({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
        q.mixer.setEvents({e});
        q.mixer.play("tone", {0.0f, 0.0f, distance});
        return renderLeft(q.mixer, 0.4);
    };
    const std::vector<float> dirty = at(2.0f, true), dirtyFar = at(20.0f, true), clean = at(2.0f, false), cleanFar = at(20.0f, false);
    const float down = peakOf(dirtyFar, 0.2, 0.4) / peakOf(dirty, 0.2, 0.4);
    CHECK(down > 0.2f && down < 0.9f && closeTo(down, peakOf(cleanFar, 0.2, 0.4) / peakOf(clean, 0.2, 0.4), 1e-3));
    float most = 0.0f, dirt = 0.0f;
    for (size_t i = 9600; i < dirty.size(); ++i) {
        most = std::fmax(most, std::fabs(dirty[i] * down - dirtyFar[i]));
        dirt = std::fmax(dirt, std::fabs(dirty[i] - clean[i]));
    }
    CHECK(most < 1e-4f && dirt > 0.1f);
}

EventDef ringing(const char* name, float volume, float feedback) {
    EventDef e = event(name, kShort);
    e.volume = volume;
    e.maxInstances = 64;
    e.effects = {effect("again", EffectKind::Echo, {{"time", 0.2f}, {"feedback", feedback}, {"mix", 1.0f}})};
    return e;
}

void testTails() {
    Quiet q;
    q.mixer.setEvents({ringing("ping", 1.0f, 0.3f), ringing("bell", 1.0f, 0.95f)});
    Recorder r{q.mixer, {}};
    const Handle h = q.mixer.play2D("ping");
    r.run(0.15); // the clip has 0.1 s
    CHECK(!q.mixer.playing(h) && r.last(0.03) < 0.01f);
    r.run(0.15);
    CHECK(r.last(0.1) > 0.3f); // it still rings
    r.run(3.0);
    CHECK(r.last(0.5) == 0.0f);
    // One that never gets quiet ends after 10 s
    q.mixer.play2D("bell");
    r.run(9.0);
    CHECK(r.last(0.4) > 0.02f);
    r.run(1.7);
    CHECK(r.last(0.4) == 0.0f);
    // stopAll means all
    q.mixer.play2D("bell");
    r.run(0.5);
    CHECK(r.last(0.3) > 0.1f);
    q.mixer.stopAll();
    r.run(0.1);
    CHECK(r.last(0.05) == 0.0f);

    // At most 32 of them, and the wires are used again
    const auto many = [](int n) {
        Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.maxVoices = 64;
        Mixer m;
        CHECK(m.init(desc));
        m.setEvents({ringing("ping", 0.01f, 0.3f)});
        for (int i = 0; i < n; ++i) m.play2D("ping");
        return renderLeft(m, 0.3);
    };
    const std::vector<float> one = many(1), forty = many(40);
    const float unit = peakOf(one, 0.21, 0.29);
    CHECK(unit > 0.002f && closeTo(peakOf(forty, 0.01, 0.09) / peakOf(one, 0.01, 0.09), 40.0, 0.1) && closeTo(peakOf(forty, 0.21, 0.29) / unit, 32.0, 0.1));
    Quiet again;
    again.mixer.setEvents({ringing("ping", 1.0f, 0.0f)});
    const uint32_t taps = tapsMade(), chains = chainsBuilt();
    for (int i = 0; i < 10; ++i) {
        again.mixer.play2D("ping");
        const std::vector<float> s = renderLeft(again.mixer, 1.0);
        CHECK(peakOf(s, 0.02, 0.09) > 0.4f && peakOf(s, 0.11, 0.19) < 0.01f && peakOf(s, 0.22, 0.29) > 0.3f && peakOf(s, 0.65, 1.0) < 1e-6f); // nothing old is in it
    }
    CHECK(tapsMade() == taps + 1 && chainsBuilt() == chains + 1);
}

// Definitions change under a playing sound
void testRedefine() {
    Quiet q;
    EventDef e = event("tone", kTone);
    e.loop = true;
    q.mixer.setEvents({e});
    const Handle h = q.mixer.play2D("tone");
    const float full = 16000.0f / 32768.0f;
    const auto level = [&] { return peakOf(renderLeft(q.mixer, 0.3), 0.2, 0.3); };
    CHECK(closeTo(level(), full, 0.002));
    e.sends = {{"hall", 1.0f}}; // a wire comes
    q.mixer.setEvents({e});
    CHECK(closeTo(level(), full * 2.0f, 0.004) && q.mixer.playing(h));
    e.sends[0].amount = 0.5f; // only a value
    const uint32_t taps = tapsMade();
    q.mixer.setEvents({e});
    CHECK(closeTo(level(), full * 1.5f, 0.004) && tapsMade() == taps);
    e.effects = {effect("dip", EffectKind::Eq, {{"eqMidHz", 440.0f}, {"eqMid", -12.0f}})};
    q.mixer.setEvents({e});
    CHECK(closeTo(level(), full * 1.5f * std::pow(10.0f, -12.0f / 20.0f), 0.004));
    e.sends.clear();
    e.effects.clear(); // and goes
    q.mixer.setEvents({e});
    CHECK(closeTo(level(), full, 0.002) && q.mixer.playing(h));
}

// ---------------------------------------------------------------- Effects of a bus
void testBusChain() {
    Quiet q;
    EventDef e = event("tone", kTone);
    e.loop = true;
    q.mixer.setEvents({e});
    q.mixer.play2D("tone");
    BusDef sfx = busDef("sfx");
    sfx.effects = {effect("dip", EffectKind::Eq, {{"eqMidHz", 440.0f}, {"eqMid", -12.0f}}), effect("loud", EffectKind::Limiter, {{"ceiling", -30.0f}})};
    sfx.effects[1].on = false;
    q.mixer.setBuses({sfx});
    const float full = 16000.0f / 32768.0f, dipped = full * std::pow(10.0f, -12.0f / 20.0f), limited = std::pow(10.0f, -30.0f / 20.0f);
    const auto level = [&] { return peakOf(renderLeft(q.mixer, 0.5), 0.4, 0.5); };
    CHECK(closeTo(level(), dipped, 0.002));
    BusInfo info = busInfo(q.mixer, "sfx");
    CHECK(info.effects.size() == 2 && info.effects[0].id == "dip" && info.effects[0].on && !info.effects[1].on && info.effects[1].kind == EffectKind::Limiter);
    // What the fader leaves goes in
    q.mixer.setBusVolume("sfx", 0.5f);
    q.mixer.setEffect("sfx", "loud", "on", 1.0f);
    CHECK(level() <= limited * 1.001f);
    info = busInfo(q.mixer, "sfx");
    CHECK(info.effects[1].on && info.effects[1].gain < 0.6f);
    q.mixer.setBusVolume("sfx", 1.0f);
    q.mixer.setEffect("sfx", "loud", "on", 0.0f);
    q.mixer.setEffect("sfx", "dip", "eqMid", -24.0f);
    CHECK(closeTo(level(), full * std::pow(10.0f, -24.0f / 20.0f), 0.002));
    q.mixer.setEffect("sfx", "dip", "wobble", 1.0f);
    q.mixer.setEffect("sfx", "dip", "wobble", 1.0f);
    q.mixer.setEffect("sfx", "dip", "eqMid", NAN);
    CHECK(logged(q, "there is no dip.wobble on bus sfx") == 1 && closeTo(level(), full * std::pow(10.0f, -24.0f / 20.0f), 0.002));
    const uint32_t chains = chainsBuilt();
    q.mixer.setBuses({sfx}); // the file's values again
    CHECK(closeTo(level(), dipped, 0.002) && chainsBuilt() == chains);
}

void testRecording() {
    std::vector<float> samples(1, 1.0f);
    writeSamples(kRecording, samples);
    writeSamples(kClick, {0.5f, 0.0f, 0.0f, 0.0f});
    Quiet q;
    BusDef sfx = busDef("sfx");
    EffectDef verb = effect("verb", EffectKind::Convolution, {{"wet", 1.0f}, {"dry", 0.0f}});
    verb.ir = {"ir", kRecording};
    sfx.effects = {verb};
    q.mixer.setBuses({sfx});
    EventDef wired = event("wired", kClick);
    wired.effects = {verb};
    wired.bus = "ui";
    q.mixer.setEvents({event("click", kClick), wired});
    const auto heardAt = [&](const char* name) {
        renderLeft(q.mixer, 0.3);
        q.mixer.play2D(name);
        const std::vector<float> s = renderLeft(q.mixer, 0.3);
        const auto top = std::max_element(s.begin(), s.end());
        CHECK(top != s.end() && closeTo(*top, 0.5, 1e-3));
        return static_cast<double>(top - s.begin());
    };
    CHECK(closeTo(heardAt("click"), 512.0, 4.0) && closeTo(heardAt("wired"), 512.0, 4.0));
    samples.assign(4801, 0.0f);
    samples.back() = 0.5f; // as loud as before: recordings are brought to one level
    writeSamples(kRecording, samples);
    CHECK(q.mixer.reloadClip(kRecording));
    CHECK(closeTo(heardAt("click"), 5312.0, 4.0) && closeTo(heardAt("wired"), 5312.0, 4.0));
    // One that isn't there: the sound goes on dry, said once
    verb.ir = {"gone", "mkaudio_x_gone.wav"};
    sfx.effects = {verb};
    q.mixer.setBuses({sfx});
    q.mixer.setBuses({sfx});
    CHECK(heardAt("click") < 5.0 && logged(q, "cannot read mkaudio_x_gone.wav for a convolution") == 1 && !busInfo(q.mixer, "sfx").effects[0].on);
    writeSamples("mkaudio_x_gone.wav", samples); // there it is
    CHECK(q.mixer.reloadClip("mkaudio_x_gone.wav") && closeTo(heardAt("click"), 5312.0, 4.0) && busInfo(q.mixer, "sfx").effects[0].on);
    std::remove("mkaudio_x_gone.wav");
}

// ---------------------------------------------------------------- HDR
SnapshotDef snapshot(const char* name, int priority, std::vector<SnapshotBus> buses, std::vector<SnapshotSet> sets = {}) {
    SnapshotDef s;
    s.name = name;
    s.fade = 0.0f;
    s.priority = priority;
    s.buses = std::move(buses);
    s.sets = std::move(sets);
    return s;
}

void testHdr() {
    Quiet q;
    BusDef field = busDef("field");
    field.hdrWindow = 30.0f;
    q.mixer.setBuses({field, busDef("near", "field")}); // the bus above counts too
    EventDef boom = event("boom", kTone), gun = event("gun", kTone), step = event("step", kTone);
    boom.loudness = 20.0f;
    step.loudness = -20.0f;
    boom.bus = gun.bus = "field";
    step.bus = "near";
    boom.loop = gun.loop = step.loop = true;
    q.mixer.setEvents({boom, gun, step});
    const auto voice = [&](const char* name) {
        std::vector<VoiceInfo> all;
        q.mixer.voices(all);
        for (const VoiceInfo& v : all)
            if (v.event == name) return v;
        return VoiceInfo{};
    };
    const auto top = [&] {
        std::vector<HdrInfo> all;
        q.mixer.hdr(all);
        CHECK(all.size() == 1 && all[0].bus == "field" && all[0].window == 30.0f);
        return all.empty() ? -1.0f : all[0].top;
    };
    const float full = 16000.0f / 32768.0f;
    q.mixer.play2D("step");
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.2), 0.1, 0.2), full * 0.1f, 0.002) && closeTo(voice("step").hdr, -20.0, 0.1) && top() == 0.0f);
    q.mixer.play2D("gun");
    renderLeft(q.mixer, 0.2);
    CHECK(voice("gun").hdr == 0.0f && !voice("step").virtualVoice);
    const Handle h = q.mixer.play2D("boom");
    q.mixer.update(1.0 / 60.0);
    CHECK(voice("boom").hdr == 0.0f && top() < 20.0f); // at full level from its first frame, while the top still rises
    renderLeft(q.mixer, 0.5);
    CHECK(closeTo(top(), 20.0, 0.1) && closeTo(voice("boom").hdr, 0.0, 0.1) && closeTo(voice("gun").hdr, -20.0, 0.5) && voice("step").virtualVoice);
    q.mixer.stop(h);
    renderLeft(q.mixer, 0.5); // hdrRelease
    CHECK(closeTo(top(), 20.0 * std::exp(-1.0), 0.7) && closeTo(voice("gun").hdr, -top(), 0.1));
    renderLeft(q.mixer, 6.0);
    CHECK(top() == 0.0f && voice("gun").hdr == 0.0f && !voice("step").virtualVoice);
    field.hdrWindow = 0.0f; // off: every sound at its own level
    q.mixer.setBuses({field});
    renderLeft(q.mixer, 0.1);
    std::vector<HdrInfo> none;
    q.mixer.hdr(none);
    CHECK(none.empty() && voice("step").hdr == 0.0f);

    // One that fades out lets the others come back
    {
        Quiet m;
        BusDef sfx = busDef("sfx");
        sfx.hdrWindow = 30.0f;
        sfx.hdrRelease = 0.0f;
        m.mixer.setBuses({sfx});
        EventDef blast = event("blast", kTone);
        blast.loop = true;
        blast.loudness = 20.0f;
        m.mixer.setEvents({blast});
        const Handle b = m.mixer.play2D("blast");
        renderLeft(m.mixer, 0.5);
        m.mixer.stop(b, 2.0f);
        renderLeft(m.mixer, 1.0); // half: 6 dB less
        std::vector<HdrInfo> all;
        m.mixer.hdr(all);
        CHECK(all.size() == 1 && closeTo(all[0].top, 14.0, 0.5));
        sfx.hdrWindow = 0.0f; // off and on again: from nothing
        m.mixer.setBuses({sfx});
        sfx.hdrWindow = 30.0f;
        m.mixer.setBuses({sfx});
        m.mixer.hdr(all);
        CHECK(all.size() == 1 && all[0].top == 0.0f);
    }

    // A window only a snapshot sets stays as it is when buses or snapshots are read again
    {
        Quiet m;
        const std::vector<BusDef> buses{busDef("sfx")};
        const std::vector<SnapshotDef> snapshots{snapshot("fight", 0, {}, {{"sfx", "hdrWindow", 30.0f}})};
        m.mixer.setBuses(buses);
        m.mixer.setSnapshots(snapshots);
        EventDef blast = event("blast", kTone);
        blast.loop = true;
        blast.loudness = 20.0f;
        m.mixer.setEvents({blast});
        m.mixer.setSnapshot("fight", true);
        m.mixer.play2D("blast");
        renderLeft(m.mixer, 1.0);
        std::vector<HdrInfo> all;
        const auto top = [&] {
            m.mixer.hdr(all);
            return all.size() == 1 ? static_cast<double>(all[0].top) : -1.0;
        };
        CHECK(closeTo(top(), 20.0, 0.1));
        m.mixer.setBuses(buses);
        CHECK(closeTo(top(), 20.0, 0.1));
        m.mixer.setSnapshots(snapshots);
        CHECK(closeTo(top(), 20.0, 0.1));
        m.mixer.setSnapshot("fight", false);
        renderLeft(m.mixer, 1.0);
        CHECK(top() == -1.0);
        m.mixer.setSnapshot("fight", true);
        m.mixer.update(0.0);
        CHECK(top() <= 0.0);
    }

    // A window alone changes no bit
    const auto play = [](float window) {
        Quiet m;
        BusDef sfx = busDef("sfx");
        sfx.hdrWindow = window;
        m.mixer.setBuses({sfx});
        EventDef a = event("a", kTone), b = event("b", kTone);
        a.spatial = true;
        a.volumeRandom = b.pitchRandom = 0.1f;
        a.volume = 0.7f;
        b.loop = true;
        m.mixer.setEvents({a, b});
        m.mixer.play("a", {3.0f, 0.0f, 9.0f});
        m.mixer.play2D("b");
        return renderLeft(m.mixer, 0.5);
    };
    CHECK(play(0.0f) == play(30.0f));
}

// ---------------------------------------------------------------- Snapshots
void testSnapshots() {
    Quiet q;
    const auto volume = [&] {
        q.mixer.update(1.0 / 60.0);
        return busInfo(q.mixer, "sfx").snapshot;
    };
    q.mixer.setSnapshots({snapshot("a", 0, {{"sfx", 0.5f}}), snapshot("b", 0, {{"sfx", 0.4f}}), snapshot("high", 5, {{"sfx", 0.8f}}), snapshot("other", 9, {{"ui", 0.1f}})});
    q.mixer.setSnapshot("a", true);
    q.mixer.setSnapshot("b", true);
    CHECK(closeTo(volume(), 0.2, 1e-6)); // equal ones multiply, as before
    q.mixer.setSnapshot("other", true); // another bus
    CHECK(closeTo(volume(), 0.2, 1e-6));
    q.mixer.setSnapshot("high", true);
    CHECK(closeTo(volume(), 0.8, 1e-6));
    q.mixer.setSnapshotIntensity("high", 0.5f); // half of it, and half of what it hides
    CHECK(closeTo(volume(), 0.9 * 0.75 * 0.7, 1e-6));
    q.mixer.setSnapshotIntensity("high", 0.0f);
    CHECK(closeTo(volume(), 0.2, 1e-6));
    std::vector<SnapshotInfo> infos;
    q.mixer.snapshots(infos);
    CHECK(infos.size() == 4 && infos[2].name == "high" && infos[2].on && infos[2].weight == 1.0f && infos[2].intensity == 0.0f && infos[2].priority == 5 && !infos[2].output);
    // The intensity goes by the fade too, and stays when the file is read again
    SnapshotDef slow = snapshot("high", 5, {{"sfx", 0.8f}});
    slow.fade = 1.0f;
    q.mixer.setSnapshots({slow});
    q.mixer.setSnapshotIntensity("high", 1.0f);
    for (int i = 0; i < 29; ++i) volume();
    CHECK(closeTo(volume(), 0.9, 0.002)); // half a second

    // What a higher one doesn't say anything about it leaves alone
    q.mixer.setSnapshots({snapshot("quiet", 0, {{"sfx", 0.25f, 2000.0f}}), snapshot("water", 10, {{"sfx", 1.0f, 800.0f}}), snapshot("loud", 20, {{"sfx", 0.5f}})});
    q.mixer.setSnapshot("quiet", true);
    q.mixer.setSnapshot("water", true);
    CHECK(closeTo(volume(), 0.25, 1e-6) && closeTo(busInfo(q.mixer, "sfx").lowpass, 800.0, 0.1));
    q.mixer.setSnapshot("water", false);
    q.mixer.setSnapshot("loud", true);
    CHECK(closeTo(volume(), 0.5, 1e-6) && closeTo(busInfo(q.mixer, "sfx").lowpass, 2000.0, 0.1));

    // Values: a sound's level through what they set
    Quiet v;
    EventDef e = event("tone", kTone);
    e.loop = true;
    v.mixer.setEvents({e});
    v.mixer.play2D("tone");
    BusDef sfx = busDef("sfx");
    sfx.effects = {effect("dip", EffectKind::Eq, {{"eqMidHz", 440.0f}}), effect("low", EffectKind::Limiter, {{"ceiling", -40.0f}})};
    sfx.effects[1].on = false;
    sfx.sends = {{"hall.big", 0.0f}};
    sfx.eqMidHz = 440.0f;
    v.mixer.setBuses({sfx});
    v.mixer.setSnapshots({snapshot("late", 3, {}, {{"sfx", "dip.eqMid", -12.0f}}), snapshot("dip", 1, {}, {{"sfx", "dip.eqMid", -24.0f}}), snapshot("send", 0, {}, {{"sfx", "send.hall.big", 1.0f}}),
                          snapshot("on", 0, {}, {{"sfx", "low.on", 1.0f}}), snapshot("old", 0, {}, {{"sfx", "eqMid", -12.0f}}), snapshot("odd", 0, {}, {{"sfx", "gone.x", 1.0f}, {"gone", "eqLow", 1.0f}})});
    const float full = 16000.0f / 32768.0f;
    const auto level = [&] { return peakOf(renderLeft(v.mixer, 0.5), 0.4, 0.5); };
    const auto db = [&](float dB) { return static_cast<double>(full) * std::pow(10.0, static_cast<double>(dB) / 20.0); };
    CHECK(closeTo(level(), full, 0.002));
    v.mixer.setSnapshot("odd", true); // sets nothing
    v.mixer.setSnapshot("dip", true);
    CHECK(closeTo(level(), db(-24.0f), 0.002));
    v.mixer.setSnapshotIntensity("dip", 0.5f);
    CHECK(closeTo(level(), db(-12.0f), 0.002));
    v.mixer.setSnapshotIntensity("dip", 1.0f);
    v.mixer.setSnapshot("late", true); // a higher priority has the last word
    CHECK(closeTo(level(), db(-12.0f), 0.002));
    v.mixer.setEffect("sfx", "dip", "eqMid", 6.0f); // under them
    CHECK(closeTo(level(), db(-12.0f), 0.002));
    v.mixer.setSnapshot("late", false);
    v.mixer.setSnapshot("dip", false);
    CHECK(closeTo(level(), db(6.0f), 0.005));
    v.mixer.setEffect("sfx", "dip", "eqMid", 0.0f);
    v.mixer.setSnapshot("send", true);
    CHECK(closeTo(level(), full * 2.0f, 0.005) && busInfo(v.mixer, "sfx").sends[0].amount == 1.0f);
    v.mixer.setSnapshot("send", false);
    v.mixer.setSnapshot("old", true); // a number of the bus itself
    CHECK(closeTo(level(), db(-12.0f), 0.002) && busInfo(v.mixer, "sfx").sends[0].amount == 0.0f);
    v.mixer.setSnapshot("old", false);
    v.mixer.setSnapshot("on", true);
    CHECK(closeTo(level(), 0.01, 0.001) && busInfo(v.mixer, "sfx").effects[1].on);
    v.mixer.setBuses({sfx}); // it still is after the file was read again
    CHECK(closeTo(level(), 0.01, 0.001));
    v.mixer.setSnapshots({}); // gone from the file: what they set goes back
    CHECK(closeTo(level(), full, 0.002) && !busInfo(v.mixer, "sfx").effects[1].on);
}

// Half way between 0.05 and 0.2 s is 0.1 s: such keys go in even ratios
void testLogKeys() {
    Quiet q;
    writeSamples(kClick, {0.5f, 0.0f, 0.0f, 0.0f});
    BusDef sfx = busDef("sfx");
    sfx.echoTime = 0.05f;
    sfx.echoFeedback = 0.0f;
    sfx.echoMix = 1.0f;
    q.mixer.setBuses({sfx});
    q.mixer.setSnapshots({snapshot("cave", 0, {}, {{"sfx", "echoTime", 0.2f}})});
    q.mixer.setSnapshot("cave", true);
    q.mixer.setSnapshotIntensity("cave", 0.5f);
    q.mixer.setEvents({event("click", kClick)});
    renderLeft(q.mixer, 0.1);
    q.mixer.play2D("click");
    const std::vector<float> s = renderLeft(q.mixer, 0.3);
    const auto top = std::max_element(s.begin() + 480, s.end());
    CHECK(*top > 0.2f && closeTo(static_cast<double>(top - s.begin()), 4800.0, 6.0));
}

void testOutput() {
    Quiet q;
    const auto on = [&](const char* name) {
        std::vector<SnapshotInfo> all;
        q.mixer.snapshots(all);
        return std::any_of(all.begin(), all.end(), [&](const SnapshotInfo& s) { return s.name == name && s.on && s.weight > 0.0f; });
    };
    const auto volume = [&] {
        q.mixer.update(1.0 / 60.0);
        return busInfo(q.mixer, "master").snapshot;
    };
    SnapshotDef night = snapshot("night", 0, {{"master", 0.5f}}, {{"master", "ceiling", -20.0f}}), tv = snapshot("tv", 0, {{"master", 0.25f}});
    night.output = tv.output = true;
    const SnapshotDef pause = snapshot("pause", 100, {{"master", 0.5f}}, {{"master", "ceiling", -3.0f}});
    // The engine chooses before anything is read, and again and again
    q.mixer.setOutput("night");
    q.mixer.setOutput("night");
    CHECK(q.log.empty() && q.mixer.output() == "night" && volume() == 1.0f);
    q.mixer.setSnapshots({pause});
    q.mixer.setSnapshots({pause});
    CHECK(logged(q, "there is no output preset night") == 1 && q.mixer.output() == "night" && volume() == 1.0f);
    q.mixer.setSnapshots({night, tv, pause}); // there it is
    CHECK(volume() == 0.5f && on("night") && !on("tv"));
    q.mixer.setSnapshot("pause", true); // no priority covers it
    CHECK(volume() == 0.25f);
    q.mixer.setSnapshot("pause", false);
    q.mixer.setSnapshot("night", false);
    q.mixer.setSnapshot("tv", true);
    CHECK(volume() == 0.5f && on("night") && !on("tv") && logged(q, "only setOutput turns it on") == 2);
    q.mixer.setBuses({busDef("sfx")});
    q.mixer.setEvents({event("tone", kTone)});
    q.mixer.setSnapshots({night, tv, pause});
    CHECK(volume() == 0.5f && q.mixer.output() == "night");
    const size_t lines = q.log.size();
    q.mixer.setOutput("night");
    CHECK(q.log.size() == lines && volume() == 0.5f);
    q.mixer.setOutput("tv"); // one at a time
    CHECK(volume() == 0.25f && on("tv") && !on("night"));
    q.mixer.setOutput("radio");
    q.mixer.setOutput("radio");
    CHECK(volume() == 1.0f && logged(q, "there is no output preset radio") == 1);
    q.mixer.setOutput("pause"); // a snapshot, but not for this
    CHECK(volume() == 1.0f && logged(q, "there is no output preset pause") == 1);
    q.mixer.setOutput("");
    CHECK(volume() == 1.0f && q.mixer.output().empty());

    // What it sets comes last, whatever the priority of the others: the limiter's ceiling is heard
    BusDef master = busDef("master");
    master.limiter = true;
    q.mixer.setBuses({master});
    night.buses.clear();
    SnapshotDef loud = pause;
    loud.buses.clear();
    q.mixer.setSnapshots({night, loud});
    q.mixer.setSnapshot("pause", true);
    q.mixer.setOutput("night");
    EventDef e = event("tone", kTone);
    e.loop = true;
    q.mixer.setEvents({e});
    q.mixer.play2D("tone");
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.5), 0.4, 0.5), 0.1, 0.002));
    q.mixer.setSnapshot("pause", false);
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.5), 0.4, 0.5), 0.1, 0.002));
}

// ---------------------------------------------------------------- Test 12: everything changes while another thread mixes
void testSwaps() {
    constexpr int kSwaps = 1000;
    writeSamples(kRecording, std::vector<float>(3000, 0.1f));
    Desc desc;
    desc.noDevice = true;
    desc.seed = 5;
    desc.maxVoices = 24;
    Mixer mixer;
    CHECK(mixer.init(desc));
    std::atomic<bool> stop{false}, broken{false};
    std::atomic<uint64_t> mixed{0};
    std::thread audio([&] {
        const uint64_t sizes[] = {480, 137, 1024, 33, 441, 800};
        std::vector<float> out(1024 * 2);
        for (uint32_t i = 0; !stop.load(); ++i) {
            const uint64_t got = mixer.render(out.data(), sizes[i % 6]);
            for (uint64_t s = 0; s < got * 2; ++s)
                if (!std::isfinite(out[s]) || std::fabs(out[s]) > 100.0f) broken = true;
            mixed += got;
            if (i % 5 == 0) std::this_thread::yield();
        }
    });
    uint32_t random = 9;
    const auto below = [&](uint32_t n) {
        random = random * 1664525u + 1013904223u;
        return (random >> 16) % n;
    };
    const char* const names[] = {"sfx", "hall", "a", "b"};
    const auto some = [&](uint32_t most) {
        std::vector<EffectDef> effects;
        const uint32_t n = below(most + 1);
        for (uint32_t i = 0; i < n; ++i) {
            effects.push_back(defaultEffect(static_cast<EffectKind>(below(kEffectKinds))));
            EffectDef& e = effects.back();
            e.id = "e" + std::to_string(i);
            e.on = below(4) != 0;
            if (e.kind == EffectKind::Convolution) e.ir = {"ir", kRecording};
            if (e.kind == EffectKind::Compressor && below(2)) e.sidechain = "hall";
        }
        return effects;
    };
    const auto sends = [&] {
        std::vector<SendDef> out;
        for (uint32_t i = below(3); i > 0; --i) out.push_back({names[below(4)], 0.3f});
        return out;
    };
    std::vector<Handle> handles;
    for (int i = 0; i < kSwaps; ++i) {
        if (below(2)) {
            std::vector<BusDef> buses;
            for (const char* name : names) {
                buses.push_back(busDef(name, below(3) ? "master" : names[below(4)]));
                buses.back().effects = some(3);
                buses.back().sends = sends();
                buses.back().hdrWindow = below(3) ? 0.0f : 30.0f;
            }
            mixer.setBuses(buses);
        } else {
            std::vector<EventDef> events;
            for (const char* name : {"one", "two", "three"}) {
                EventDef e = event(name, below(2) ? kTone : kShort);
                e.loop = below(2) != 0;
                e.bus = names[below(4)];
                e.effects = some(2);
                e.sends = sends();
                e.volume = 0.2f;
                events.push_back(std::move(e));
            }
            mixer.setEvents(std::move(events));
        }
        if (i % 50 == 0) mixer.setSnapshots({snapshot("s", 1, {{"sfx", 0.5f}}, {{"sfx", "e0.on", 1.0f}, {"a", "send.b", 1.0f}, {"b", "eqLow", 6.0f}})});
        mixer.setSnapshot("s", below(2) != 0);
        if (i % 97 == 0) CHECK(mixer.reloadClip(kRecording));
        for (uint32_t k = below(4); k > 0; --k) handles.push_back(mixer.play2D(k == 1 ? "one" : k == 2 ? "two" : "three"));
        while (handles.size() > 12) {
            mixer.stop(handles.front(), below(2) ? 0.02f : 0.0f);
            handles.erase(handles.begin());
        }
        if (below(100) == 0) mixer.stopAll();
        mixer.update(1.0 / 60.0);
        const uint64_t until = mixed + below(1600);
        while (mixed < until) std::this_thread::yield();
    }
    CHECK(!broken && mixed > 100000);
    mixer.stopAll();
    stop = true;
    audio.join();
    renderLeft(mixer, 0.2);
    // Nothing is left behind: without effects and sends it is silent
    mixer.setBuses({});
    mixer.setEvents({});
    CHECK(peakOf(renderLeft(mixer, 0.5), 0.3, 0.5) < 1e-6f);
}

// What 32 sounds with an effect of their own take, for the report
void testCost() {
    const auto cost = [](bool effects) {
        Quiet q;
        std::vector<EventDef> events;
        for (int i = 0; i < 32; ++i) {
            EventDef e = event(("e" + std::to_string(i)).c_str(), kTone);
            e.loop = true;
            e.volume = 0.05f;
            if (effects) e.effects = {effect("grit", EffectKind::Distortion), effect("again", EffectKind::Echo)};
            events.push_back(std::move(e));
        }
        q.mixer.setEvents(events);
        for (const EventDef& e : events) q.mixer.play2D(e.name);
        renderLeft(q.mixer, 0.2);
        const auto begin = std::chrono::steady_clock::now();
        renderLeft(q.mixer, 5.0);
        CHECK(q.mixer.stats().realVoices == 32);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count() / 500.0;
    };
    const double without = cost(false), with = cost(true);
    std::printf("32 sounds: %.3f ms for 10 ms of sound, with distortion and echo each %.3f\n", without, with);
}

// ---------------------------------------------------------------- Golden
// One scene of a mixer: what renderEnvelope doesn't do (several sounds, snapshots, an output preset)
template <class Each>
Envelope scene(const EventFile& file, const char* name, int updates, Each&& each) { // each(mixer, update) runs before every update of 480 frames
    Quiet q;
    q.mixer.setBuses(file.buses);
    q.mixer.setSnapshots(file.snapshots);
    q.mixer.setEvents(file.events);
    Envelope out = renderScene(q.mixer, name, updates, [&](int i) { each(q.mixer, i); });
    CHECK(q.log.empty());
    return out;
}

std::string renderMixing(std::vector<Envelope>& out) {
    const std::string text = readText(kMixing + ".events");
    writeFormat2Clips();
    std::string written = renderFormat2(text, &out);
    EventFile file;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(text, file, &messages) && messages.empty() && writeEvents(file).size() > 0);
    resolveClips(file, format2Clip);
    std::vector<Envelope> scenes;
    scenes.push_back(scene(file, "scene_hdr", 180, [](Mixer& m, int i) {
        if (i == 0) m.play2D("gun");
        if (i == 30) m.play2D("boom");
    }));
    scenes.push_back(scene(file, "scene_snapshots", 160, [](Mixer& m, int i) {
        if (i == 0) m.play2D("drone");
        if (i == 30) m.setSnapshot("quiet", true);
        if (i == 60) m.setSnapshot("underwater", true);
        if (i == 90) m.setSnapshotIntensity("underwater", 0.5f);
        if (i == 120) m.setSnapshot("underwater", false);
        if (i == 140) m.setSnapshot("quiet", false);
    }));
    scenes.push_back(scene(file, "scene_output", 90, [](Mixer& m, int i) {
        if (i == 0) m.play2D("drone");
        if (i == 30) m.setOutput("late");
        if (i == 60) m.setOutput("");
    }));
    for (Envelope& e : scenes) {
        written += writeEnvelope(e);
        out.push_back(std::move(e));
    }
    removeFormat2Clips();
    return written;
}

void testMixingGolden() {
    std::vector<Envelope> now;
    renderMixing(now);
    CHECK(now.size() == 22); // 19 events and 3 scenes
    checkRecorded(kMixing + ".golden", now);
}

} // namespace

int updateMixingGolden() {
    std::vector<Envelope> now;
    const std::string text = "# The sound of mixing.events, and of three scenes (MixingTests.cpp). mkaudio_tests --update-golden writes it\n" + renderMixing(now);
    if (g_failed) return 1;
    std::ofstream(kMixing + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kMixing.c_str());
    return 0;
}

void mixingTests() {
    CHECK(writeWav(kTone, 0.5, 440.0) && writeWav(kShort, 0.1, 440.0));
    testSwaps();
    testOff();
    testReturns();
    testSends();
    testSendLoops();
    testVca();
    testSendCurve();
    testEventEffects();
    testTails();
    testRedefine();
    testBusChain();
    testRecording();
    testHdr();
    testSnapshots();
    testLogKeys();
    testOutput();
    testCost();
    testMixingGolden();
    for (const std::string& file : {kTone, kShort, kClick, kRecording}) std::remove(file.c_str());
}
