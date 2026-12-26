// Recorded sessions (mkaudio/Session.h)
#include "../src/OutputRing.h"
#include "TestKit.h"

#include "mkaudio/Session.h"

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace mkaudio;

namespace {

struct Game { // a mixer in which things happen
    Quiet q;
    double time = 100.0; // of the recorder: it needn't start at 0
    Handle moving;
    uint32_t round = 0;

    Game() {
        CHECK(writeWav("session.wav", 0.4, 300.0));
        EventDef near1 = event("near", "session.wav"), loop = event("loop", "session.wav"), one = event("one", "session.wav");
        near1.spatial = loop.spatial = true;
        loop.loop = true;
        one.maxInstances = 1;
        q.mixer.setEvents({near1, loop, one});
        q.mixer.setListener({}, {0.0f, 0.0f, 1.0f});
        moving = q.mixer.play("loop", {3.0f, 0.0f, 0.0f});
    }
    void frame(std::vector<float>* sound = nullptr) {
        ++round;
        q.mixer.setPosition(moving, {3.0f + 0.01f * static_cast<float>(round), 1.0f, -2.0f});
        q.mixer.setGlobalParam("speed", static_cast<float>(round) * 0.25f);
        if (round % 5 == 0) q.mixer.play("near", {1.0f, 0.0f, 0.0f});
        if (round % 20 == 0) q.mixer.play2D("one");
        if (round % 20 == 3) q.mixer.play2D("one"); // dropped
        q.mixer.update(1.0 / 60.0);
        time += 1.0 / 60.0;
        std::vector<float> out(800 * q.mixer.channels());
        q.mixer.render(out.data(), 800);
        if (sound) sound->insert(sound->end(), out.begin(), out.end());
    }
    void quiet() { // nothing new starts
        q.mixer.update(1.0 / 60.0);
        time += 1.0 / 60.0;
        std::vector<float> out(800 * q.mixer.channels());
        q.mixer.render(out.data(), 800);
    }
};

struct Seen {
    double time = 0.0;
    std::vector<VoiceInfo> voices;
    std::vector<BusInfo> buses;
    Stats stats;
    float speed = 0.0f;
};

bool same(const SessionFrame& f, const Seen& s) {
    if (!closeTo(f.time, s.time, 2e-6) || f.voices.size() != s.voices.size() || f.buses.size() != s.buses.size()) return false;
    for (const VoiceInfo& want : s.voices) {
        const auto got = std::find_if(f.voices.begin(), f.voices.end(), [&](const VoiceInfo& v) { return v.handle.index == want.handle.index && v.handle.generation == want.handle.generation; });
        if (got == f.voices.end() || got->event != want.event || got->virtualVoice != want.virtualVoice || got->loop != want.loop || !closeTo(got->audibility, want.audibility, 1e-4) ||
            !closeTo(got->distance, want.distance, 0.006) || !closeTo(got->age, want.age, 0.011) || !closeTo(got->position.x, want.position.x, 0.006) || !closeTo(got->position.z, want.position.z, 0.006))
            return false;
    }
    for (const BusInfo& want : s.buses) {
        const auto got = std::find_if(f.buses.begin(), f.buses.end(), [&](const BusInfo& b) { return b.name == want.name; });
        if (got == f.buses.end() || !closeTo(got->volume, want.volume, 1e-4) || !closeTo(got->peak, want.peak, 1e-4)) return false;
    }
    const auto speed = std::find_if(f.params.begin(), f.params.end(), [](const auto& p) { return p.first == "speed"; });
    return f.stats.realVoices == s.stats.realVoices && f.stats.playsThisFrame == s.stats.playsThisFrame && speed != f.params.end() && speed->second == s.speed;
}

void testSameAgain() {
    Game g;
    SessionRecorder rec;
    SessionLimits limits;
    limits.framesPerSecond = 60.0f;
    rec.start(limits);
    std::vector<Seen> seen;
    for (int i = 0; i < 60 * 5; ++i) {
        g.frame();
        rec.add(g.q.mixer, g.time);
        Seen s;
        s.time = g.time;
        g.q.mixer.voices(s.voices);
        g.q.mixer.buses(s.buses);
        s.stats = g.q.mixer.stats();
        s.speed = static_cast<float>(g.round) * 0.25f;
        seen.push_back(std::move(s));
    }
    const uint64_t dropped = g.q.mixer.culls().back().number;
    rec.stop();
    CHECK(!rec.on() && rec.seconds() > 4.9 && rec.dropped() == 0);
    const std::string file = rec.save();
    rec.add(g.q.mixer, g.time + 1.0); // stopped
    CHECK(rec.save() == file && rec.bytes() <= file.size());

    SessionReader reader;
    std::string error;
    CHECK(reader.open(file, error) && error.empty());
    CHECK(closeTo(reader.from(), seen.front().time, 1e-5) && closeTo(reader.to(), seen.back().time, 1e-5) && reader.lost() == 0.0 && reader.soundRate() == 0);
    int wrong = 0;
    SessionFrame f;
    for (const Seen& s : seen) wrong += !reader.read(s.time, f) || !same(f, s);
    CHECK(wrong == 0);
    uint32_t place = 7;
    for (int i = 0; i < 100; ++i) { // in any order, and between two frames
        place = (place * 1103515245u + 12345u) & 0x7FFFFFFFu;
        const Seen& s = seen[place % seen.size()];
        wrong += !reader.read(s.time + 0.004, f) || !same(f, s);
    }
    CHECK(wrong == 0);
    CHECK(!reader.read(reader.from() - 0.1, f) && !reader.read(reader.to() + 10.0, f) && f.voices.empty());
    CHECK(dropped > 0 && reader.drops().size() == dropped);
    for (const SessionDrop& d : reader.drops()) CHECK(d.event == "one" && d.reason.starts_with("max instances") && d.time >= reader.from() && d.time <= reader.to());
}

void testPieces() {
    Game g;
    SessionRecorder rec;
    rec.start();
    std::string pieces;
    uint64_t want = 0;
    for (int i = 0; i < 60 * 4; ++i) {
        g.frame();
        rec.add(g.q.mixer, g.time);
        uint64_t first = 0, next = 0;
        const std::string piece = rec.chunks(want, 1, first, next);
        CHECK(first == want && (piece.empty() ? next == first : next == first + 1));
        pieces += piece;
        want = next;
    }
    CHECK(want == 3); // the fourth second isn't over
    rec.stop();
    uint64_t first = 0, next = 0;
    pieces += rec.chunks(want, 1u << 20, first, next);
    CHECK(first == 3 && next == 4 && rec.head() + pieces == rec.save());
    CHECK(rec.chunks(9, 1, first, next).empty() && first == next && next == 4);
    CHECK(rec.chunks(0, 1u << 20, first, next) == pieces && first == 0 && next == 4);

    // A second is missing in between: what is there can be read
    std::string holed = rec.head() + rec.chunks(0, 1, first, next);
    uint64_t last = 0;
    holed += rec.chunks(3, 1, last, next);
    SessionReader reader;
    std::string error;
    SessionFrame f;
    CHECK(reader.open(holed, error) && reader.read(reader.to(), f) && !f.voices.empty() && reader.to() - reader.from() > 3.5);

    rec.start(); // from nothing
    CHECK(rec.on() && rec.bytes() == 0 && rec.seconds() == 0.0 && rec.chunks(0, 1, first, next).empty() && first == next);
}

void testLimits() {
    Game g;
    SessionRecorder rec;
    SessionLimits limits;
    limits.maxBytes = 30000;
    rec.start(limits);
    for (int i = 0; i < 60 * 40; ++i) {
        g.frame();
        rec.add(g.q.mixer, g.time);
    }
    rec.stop();
    CHECK(rec.bytes() <= limits.maxBytes && rec.dropped() > 0 && rec.seconds() > 1.0);
    SessionReader reader;
    std::string error;
    CHECK(reader.open(rec.save(), error) && closeTo(reader.lost(), static_cast<double>(rec.dropped()), 0.1 * static_cast<double>(rec.dropped())));
    uint64_t first = 0, next = 0;
    CHECK(!rec.chunks(0, 1, first, next).empty() && first == rec.dropped());

    limits = {};
    limits.maxSeconds = 3.0f;
    rec.start(limits);
    for (int i = 0; i < 60 * 8; ++i) {
        g.frame();
        rec.add(g.q.mixer, g.time);
    }
    CHECK(rec.seconds() < 4.1 && rec.seconds() > 1.9 && rec.dropped() >= 4);
}

void testReopened() { // Mixer::init again in the middle: another output device
    auto g = std::make_unique<Game>();
    SessionRecorder rec;
    rec.start();
    double time = 0.0;
    for (int part = 0; part < 2; ++part) {
        for (int i = 0; i < 90; ++i) {
            g->frame();
            rec.add(g->q.mixer, time += 1.0 / 60.0);
        }
        g = std::make_unique<Game>();
    }
    rec.stop();
    SessionReader reader;
    std::string error;
    CHECK(reader.open(rec.save(), error) && reader.to() - reader.from() > 2.9);
    CHECK(std::any_of(reader.drops().begin(), reader.drops().end(), [](const SessionDrop& d) { return d.time > 1.6; }));
}

void testBroken() {
    Game g;
    SessionRecorder rec;
    SessionLimits limits;
    limits.framesPerSecond = 10.0f;
    limits.audio = true;
    rec.start(limits);
    for (int i = 0; i < 80; ++i) {
        g.frame();
        rec.add(g.q.mixer, g.time);
    }
    rec.stop();
    const std::string file = rec.save();
    SessionReader reader;
    std::string error;
    CHECK(reader.open(file, error));
    // Cut off: refused, but for a cut between two seconds, which is a shorter recording
    uint64_t first = 0, next = 0;
    std::vector<size_t> whole;
    for (size_t size = rec.head().size(); size < file.size(); size += rec.chunks(next, 1, first, next).size()) whole.push_back(size);
    for (size_t size = 0; size < file.size(); ++size) {
        error.clear();
        const bool between = size != whole.front() && std::find(whole.begin(), whole.end(), size) != whole.end();
        const bool opened = reader.open(file.substr(0, size), error);
        if (opened != between || opened != error.empty()) CHECK(!"a file that is cut off is refused");
    }
    uint32_t place = 3; // any byte wrong: no crash, whatever comes out
    SessionFrame f;
    for (int i = 0; i < 3000; ++i) {
        place = (place * 1103515245u + 12345u) & 0x7FFFFFFFu;
        std::string bad = file;
        bad[place % bad.size()] = static_cast<char>(place >> 16);
        if (reader.open(std::move(bad), error)) (void)reader.read(reader.from() + 0.5, f);
    }

    // A newer file with a field and a table this version doesn't know
    std::string newer = file;
    const auto rename = [&](const std::string& from, const std::string& to) {
        const size_t at = newer.find(from);
        CHECK(at != std::string::npos && from.size() == to.size());
        if (at != std::string::npos) newer.replace(at, from.size(), to);
    };
    rename("distanceCm", "distancEcm");
    rename("params", "paraMs");
    SessionFrame before, after;
    CHECK(reader.open(file, error) && reader.read(reader.to(), before) && reader.open(newer, error) && reader.read(reader.to(), after));
    CHECK(!before.voices.empty() && after.voices.size() == before.voices.size() && after.voices[0].event == before.voices[0].event && after.voices[0].audibility == before.voices[0].audibility);
    CHECK(before.voices[0].distance > 0.0f && after.voices[0].distance == 0.0f && !before.params.empty() && after.params.empty());
}

void testSound() {
    std::vector<float> with, without;
    Game a, b;
    SessionRecorder rec;
    SessionLimits limits;
    limits.audio = true;
    rec.start(limits);
    for (int i = 0; i < 180; ++i) {
        a.frame(&with);
        rec.add(a.q.mixer, a.time);
        b.frame(&without);
    }
    rec.stop();
    CHECK(with == without); // listening changes nothing
    SessionReader reader;
    std::string error;
    CHECK(reader.open(rec.save(), error) && reader.soundRate() == kSessionSoundRate && closeTo(reader.soundFrom(), reader.from(), 0.1));
    const std::vector<float>& s = reader.sound();
    CHECK(closeTo(static_cast<double>(s.size()) / kSessionSoundRate, 3.0, 0.15));
    float heard = 0.0f, mixed = 0.0f; // mono
    for (const float x : s) heard = std::fmax(heard, std::fabs(x));
    for (size_t i = 0; i + 1 < with.size(); i += 2) mixed = std::fmax(mixed, std::fabs(0.5f * (with[i] + with[i + 1])));
    mixed = std::fmin(mixed, 1.0f); // a recording holds no more
    CHECK(mixed > 0.01f && heard > 0.6f * mixed && heard < 1.3f * mixed);
}

void testOldSound() { // what was heard before a recording, or while nobody asked, isn't in it
    OutputRing ring;
    std::vector<float> out;
    const std::vector<float> ones(2 * 1000, 1.0f), twos(2 * 1000, 2.0f);
    ring.write(ones.data(), 1000, 2);
    ring.read(out);
    CHECK(out.empty()); // it was off
    ring.write(ones.data(), 1000, 2);
    ring.read(out);
    CHECK(out.size() == 1000 && out[0] == 1.0f);
    for (int i = 0; i < 200; ++i) ring.write(ones.data(), 1000, 2); // more than it holds
    ring.read(out);
    CHECK(out.empty());
    ring.write(twos.data(), 1000, 2);
    ring.read(out);
    CHECK(out.size() == 1000 && out[0] == 2.0f && out[999] == 2.0f);

    for (const double between : {0.5, 5.0}) { // seconds that nobody records
        Game g;
        SessionRecorder rec;
        SessionLimits limits;
        limits.audio = true;
        rec.start(limits);
        for (int i = 0; i < 30; ++i) {
            g.frame();
            rec.add(g.q.mixer, g.time);
        }
        rec.stop();
        for (int i = 0; i < static_cast<int>(between * 60.0); ++i) g.frame();
        g.q.mixer.stopAll();
        for (int i = 0; i < 30; ++i) g.quiet(); // its echo is gone
        rec.start(limits);
        for (int i = 0; i < 120; ++i) {
            g.quiet();
            rec.add(g.q.mixer, g.time);
        }
        rec.stop();
        SessionReader reader;
        std::string error;
        CHECK(reader.open(rec.save(), error) && reader.soundRate() == kSessionSoundRate);
        const auto loud = [](float x) { return std::fabs(x) > 0.01f; };
        CHECK(std::none_of(reader.sound().begin(), reader.sound().end(), loud));
    }

    // A stall of the game in the middle: what comes after it is at its place
    for (const int stall : {90, 300}) {
        Game g;
        SessionRecorder rec;
        SessionLimits limits;
        limits.audio = true;
        rec.start(limits);
        for (int i = 0; i < 90; ++i) {
            g.frame();
            rec.add(g.q.mixer, g.time);
        }
        for (int i = 0; i < stall; ++i) g.frame();
        rec.add(g.q.mixer, g.time);
        const double again = g.time;
        g.q.mixer.stopAll();
        for (int i = 0; i < 120; ++i) {
            g.quiet();
            rec.add(g.q.mixer, g.time);
        }
        rec.stop();
        SessionReader reader;
        std::string error;
        CHECK(reader.open(rec.save(), error));
        const std::vector<float>& s = reader.sound();
        CHECK(closeTo(reader.soundFrom() + static_cast<double>(s.size()) / kSessionSoundRate, reader.to(), 0.2));
        const auto loudest = [&](double from, double to) {
            float most = 0.0f;
            for (size_t i = 0; i < s.size(); ++i)
                if (const double at = reader.soundFrom() + static_cast<double>(i) / kSessionSoundRate; at >= from && at < to) most = std::fmax(most, std::fabs(s[i]));
            return most;
        };
        CHECK(loudest(again + 0.5, reader.to()) < 0.01f); // what the stall held isn't in the time after it
        if (stall == 90) CHECK(loudest(again - 0.5, again) > 0.02f); // but before it
    }
}

} // namespace

// Called by main() of MixerTests.cpp
void sessionTests() {
    testSameAgain();
    testPieces();
    testLimits();
    testReopened();
    testBroken();
    testSound();
    testOldSound();
}
