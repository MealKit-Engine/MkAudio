// Music with sections, without any sound (src/MusicGraph.h)
#include "../src/MusicGraph.h"
#include "TestKit.h"

#include "mkaudio/Events.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

constexpr double kRate = 48000.0;

MusicDef song(std::vector<SectionDef> sections, std::vector<JumpDef> jumps = {}) {
    MusicDef d;
    d.name = "song";
    d.bpm = 120.0f; // a beat is 24000 frames, a bar 96000
    d.sections = std::move(sections);
    d.jumps = std::move(jumps);
    return d;
}
JumpDef jump(const char* from, const char* to, const char* at = "end") {
    JumpDef j;
    j.from = from;
    j.to = to;
    j.at = at;
    return j;
}
float nothing(const std::string&) { return 0.0f; }

void testTempo() {
    MusicDef d = song({});
    d.bpm = 97.0f;
    const TempoMap even(d, kRate);
    int64_t at = -1;
    for (int k = 0; k < 10000; ++k) {
        at = even.line(at + 1, false);
        CHECK(at == std::llround(k * (60.0 / 97.0 * kRate))); // rounded once each: it doesn't drift
        const TempoMap::Place p = even.place(at);
        CHECK(p.bar == static_cast<uint32_t>(k / 4) && p.beat == static_cast<double>(k % 4));
    }

    d = song({});
    d.offset = 0.5f;
    d.tempos = {{5.0f, 60.0f, 3}, {4.0f, 99.0f, 0}, {11.0f, 120.0f, 0}}; // the second one goes back, and doesn't count
    const TempoMap map(d, kRate);
    CHECK(map.parts.size() == 3 && map.parts[1].at == 240000 && map.parts[1].beats == 3 && map.parts[2].beats == 3);
    // 4.5 s are nine beats: two bars, and one that isn't full
    CHECK(map.place(239999).bar == 2 && map.place(240000).bar == 3 && map.place(240000).beat == 0.0 && map.place(240000).bpm == 60.0f);
    CHECK(map.line(216001, true) == 240000 && map.line(0, true) == 24000 && map.line(24001, true) == 120000 && map.line(240001, true) == 384000);
    CHECK(map.place(384000).bar == 4 && map.place(528000).bar == 5 && map.line(500000, true) == 528000);
    CHECK(map.frame(2, 0.0) == 216000 && map.frame(3, 2.0) == 336000 && map.frame(3, 3.0) == 336000 && map.frame(5, 0.0) == 528000);
    CHECK(map.place(100).bar == 0 && map.place(100).beat == 0.0); // before the first beat
}

void testProgram() {
    MusicDef d = song({{"b", 4.0f, 0.0f}, {"a", 0.0f, 0.0f}, {"c", 8.0f, 10.0f}}, {jump("a", "a"), jump("b", "nowhere")});
    MusicProgram p = compileMusic(d, kRate, 576000, true);
    CHECK(p.sections.size() == 3 && p.sections[0].name == "a" && p.sections[0].to == 192000 && p.sections[1].to == 384000 && p.sections[2].to == 480000);
    CHECK(p.sections[0].way.kind == MusicWay::Kind::Loop && p.sections[0].way.land == 0); // the stream does it
    CHECK(p.sections[1].way.kind == MusicWay::Kind::Flow && p.sections[1].jumps.empty());
    CHECK(p.sections[2].way.kind == MusicWay::Kind::Loop && p.sections[2].way.section == 0 && p.sections[2].way.land == 0); // the loop of the track
    int64_t from = 0, to = 0;
    CHECK(p.region(0, from, to) && from == 0 && to == 192000 && p.region(1, from, to) && from == 0 && to == 480000);
    uint32_t section = 0;
    int64_t pos = 200000;
    CHECK(p.follow(section, pos) && section == 0 && pos == 8000);
    CHECK(compileMusic(d, kRate, 576000, false).sections[2].way.kind == MusicWay::Kind::Stop);

    d.jumps[0].conditions = {{"threat", Compare::Less, "1"}};
    CHECK(compileMusic(d, kRate, 576000, true).sections[0].way.kind == MusicWay::Kind::Flow);
    d.jumps = {jump("a", "a")};
    d.jumps[0].fill = {"roll", 2.0f};
    CHECK(compileMusic(d, kRate, 576000, true).sections[0].way.kind == MusicWay::Kind::Jump);
    d.sections[0].from = 5.0f; // b
    d.sections[1].to = 4.0f;   // a: there is a gap now
    p = compileMusic(d, kRate, 576000, true);
    CHECK(p.sections[0].to == 192000);
    d.jumps.clear();
    CHECK(compileMusic(d, kRate, 576000, true).sections[0].way.kind == MusicWay::Kind::Jump);

    MusicDef plain = song({});
    plain.tempos = {{2.0f, 60.0f, 0}};
    plain.loopStart = 1.0f;
    plain.loopEnd = 3.0f;
    p = compileMusic(plain, kRate, 480000, true);
    CHECK(p.sections.size() == 1 && p.region(0, from, to) && from == 48000 && to == 144000 && !needsGraph(song({})) && needsGraph(plain));
}

void testPoints() {
    MusicDef d = song({{"a", 0.0f, 8.0f}, {"b", 8.0f, 0.0f}}, {jump("a", "b", "bar"), jump("*", "b", "drop"), jump("a", "a", "beat"), jump("*", "a")});
    d.markers = {{"drop", 1.0f}};
    const MusicProgram p = compileMusic(d, kRate, 768000, true);
    MusicPoint at = nextPoint(p, d, 0, 0);
    CHECK(at.at == 24000 && at.lines == std::vector<uint32_t>({2})); // the earliest
    at = nextPoint(p, d, 0, 24000);
    CHECK(at.at == 48000 && at.lines == std::vector<uint32_t>({1, 2})); // in the order of the file
    at = nextPoint(p, d, 0, 90000);
    CHECK(at.at == 96000 && at.lines == std::vector<uint32_t>({0, 2}));
    at = nextPoint(p, d, 0, 383999);
    CHECK(at.at == 384000 && at.lines == std::vector<uint32_t>({0, 2, 3}));
    at = nextPoint(p, d, 1, 400000); // the marker is behind it
    CHECK(at.at == 768000 && at.lines == std::vector<uint32_t>({3}));

    // Conditions
    ParamDef threat;
    threat.name = "threat";
    threat.states = {{"calm", 0.0f}, {"boss", 1.0f}};
    d.params = {threat};
    float now = 1.0f;
    const MusicValue value = [&](const std::string& name) { return name == "threat" ? now : 0.0f; };
    const auto fits = [&](Compare op, const char* wanted) {
        JumpDef j;
        j.conditions = {{"threat", op, wanted}};
        return holds(d, j, value);
    };
    CHECK(fits(Compare::Equal, "boss") && fits(Compare::NotEqual, "calm") && !fits(Compare::Equal, "calm") && !fits(Compare::Equal, "gone") && !fits(Compare::NotEqual, "gone"));
    CHECK(fits(Compare::GreaterEqual, "1") && !fits(Compare::Greater, "1") && fits(Compare::LessEqual, "1") && !fits(Compare::Less, "1") && fits(Compare::Less, "1.5"));
    JumpDef both;
    both.conditions = {{"threat", Compare::Equal, "boss"}, {"other", Compare::Greater, "0"}};
    CHECK(!holds(d, both, value) && holds(d, JumpDef{}, value));

    d.jumps = {jump("a", "b", "bar"), jump("a", "a")};
    d.jumps[0].conditions = {{"threat", Compare::Equal, "boss"}};
    const MusicProgram two = compileMusic(d, kRate, 768000, true);
    MusicNext next = predict(two, d, 0, 10, value);
    CHECK(next.at == 96000 && next.section == 1);
    now = 0.0f;
    next = predict(two, d, 0, 10, value);
    CHECK(next.at == 384000 && next.section == 0);
    d.jumps = {jump("a", "stop")};
    CHECK(predict(compileMusic(d, kRate, 768000, true), d, 0, 10, nothing).section == kNoSection);
}

// What brings the others to a section doesn't start it anew all the time
void testSelfJumps() {
    MusicDef d = song({{"a", 0.0f, 8.0f}, {"boss", 8.0f, 0.0f}},
                      {jump("*", "boss", "bar"), jump("*", "boss", "immediate"), jump("*", "boss"), jump("boss", "boss", "immediate"), jump("boss", "boss", "beat"), jump("*", "stop", "immediate")});
    const MusicProgram p = compileMusic(d, kRate, 768000, true);
    CHECK(p.sections[0].jumps == std::vector<uint32_t>({0, 1, 2, 5}));
    CHECK(p.sections[1].jumps == std::vector<uint32_t>({2, 4, 5})); // at its end, and what names it at a beat
    CHECK(p.sections[1].way.kind == MusicWay::Kind::Loop && p.sections[1].way.land == 384000);
}

void testLanding() {
    const MusicDef d = song({{"a", 0.0f, 8.0f}, {"b", 8.0f, 12.0f}, {"c", 12.0f, 16.0f}});
    const MusicProgram p = compileMusic(d, kRate, 768000, true);
    CHECK(p.keep(0, 96000 + 24000, 1) == 384000 + 96000 + 24000);        // bar 1, beat 1
    CHECK(p.keep(0, 3 * 96000 + 12000, 1) == 384000 + 96000 + 12000);    // two bars in b: bar 3 is its second one again
    CHECK(p.keep(0, 384000, 1) == 384000 && p.keep(1, 384000 + 96000, 0) == 96000);

    MusicDef waltz = song({{"a", 0.0f, 8.0f}, {"b", 8.0f, 14.0f}});
    waltz.tempos = {{8.0f, 120.0f, 3}};
    CHECK(compileMusic(waltz, kRate, 672000, true).keep(0, 3 * 24000, 1) == 384000 + 2 * 24000); // there is no fourth beat: the last one

    // The same place of another song, at its own tempo
    MusicDef slow = song({});
    slow.bpm = 60.0f;
    const MusicProgram other = compileMusic(slow, kRate, 960000, true);
    const TempoMap::Place place = p.tempo.place(96000 + 36000); // bar 1, beat 1.5
    CHECK(other.same(place) == 192000 + 72000);
    slow.loopStart = 4.0f;
    slow.loopEnd = 12.0f; // bars 1 and 2
    const MusicProgram looped = compileMusic(slow, kRate, 960000, true);
    CHECK(looped.same(p.tempo.place(4 * 96000)) == 2 * 192000 && looped.same(p.tempo.place(3 * 96000)) == 192000);
}

void testTable() {
    std::vector<MusicDef> music(4);
    music[0].name = "boss";
    music[1].name = "boss.phase2";
    music[2].name = "calm";
    MusicDef& to = music[3];
    to.name = "end";
    const auto row = [&](const char* from) {
        EnterDef e;
        e.from = from;
        to.enters.push_back(e);
    };
    CHECK(!enterFor(music, to, "boss", ""));
    for (const char* from : {"*", "boss", "boss.phase2", "boss.phase2.loop", "boss.intro", "none", "boss"}) row(from);
    const auto which = [&](const char* track, const char* section) {
        const EnterDef* e = enterFor(music, to, track, section);
        return e ? static_cast<int>(e - to.enters.data()) : -1;
    };
    CHECK(which("calm", "") == 0 && which("boss", "") == 1 && which("boss", "phase2") == 1 && which("boss.phase2", "") == 2); // it is the track of that name
    CHECK(which("boss.phase2", "loop") == 3 && which("boss", "intro") == 4 && which("boss", "x") == 1 && which("", "") == 5);
    to.enters.resize(1);
    CHECK(which("", "") == -1);
    CHECK(enterSource(music, "boss.phase2.loop") == std::make_pair(std::string("boss.phase2"), std::string("loop")));
    CHECK(enterSource(music, "gone.x") == std::make_pair(std::string("gone.x"), std::string()));
}

void testPicks() {
    MusicDef d;
    d.stems = {{"base", ""}};
    for (const char* name : {"a", "b", "c", "d"}) {
        StemDef s;
        s.name = name;
        s.in = "g";
        d.stemItems.push_back(s);
    }
    d.groups.resize(1);
    StemGroupDef& g = d.groups[0];
    g.name = "g";
    const auto run = [&](uint64_t seed, int times) {
        PickMemory memory;
        Random rng(seed);
        std::vector<uint32_t> out;
        for (int i = 0; i < times; ++i) out.push_back(pickStems(d, memory, rng, i == 0));
        return out;
    };
    const auto bits = [](uint32_t mask) {
        int n = 0;
        for (; mask; mask &= mask - 1) ++n;
        return n;
    };
    std::vector<uint32_t> picks = run(3, 200);
    CHECK(picks == run(3, 200) && picks != run(4, 200));
    for (size_t i = 0; i < picks.size(); ++i) CHECK((picks[i] & 1u) && bits(picks[i]) == 2 && (i == 0 || picks[i] != picks[i - 1])); // avoid 1
    CHECK(std::set<uint32_t>(picks.begin(), picks.end()).size() == 4);
    g.count = 3;
    for (const uint32_t p : run(3, 50)) CHECK(bits(p) == 4);
    g.count = 9; // more than there are
    for (const uint32_t p : run(3, 5)) CHECK(p == 31u);

    g.count = 1;
    g.order = Container::Sequence;
    CHECK(run(3, 5) == std::vector<uint32_t>({3, 5, 9, 17, 3}));
    g.order = Container::Shuffle;
    picks = run(3, 40);
    for (size_t i = 0; i < picks.size(); i += 4) CHECK((picks[i] | picks[i + 1] | picks[i + 2] | picks[i + 3]) == 31u);
    for (size_t i = 1; i < picks.size(); ++i) CHECK(picks[i] != picks[i - 1]);
    g.everyPlay = true;
    picks = run(3, 20);
    CHECK(std::set<uint32_t>(picks.begin(), picks.end()).size() == 1);

    g.everyPlay = false;
    g.order = Container::Random;
    d.stemItems[0].weight = d.stemItems[1].weight = 0.0f;
    for (const uint32_t p : run(3, 50)) CHECK(p == 9u || p == 17u);
    for (StemDef& s : d.stemItems) s.chance = 0.0f;
    for (const uint32_t p : run(3, 10)) CHECK(p == 1u);

    // Groups in groups, and in a circle
    for (StemDef& s : d.stemItems) s.weight = s.chance = 1.0f;
    d.stemItems[2].in = d.stemItems[3].in = "inner";
    StemGroupDef inner;
    inner.name = "inner";
    inner.in = "g";
    inner.order = Container::Sequence;
    d.groups.push_back(inner);
    picks = run(3, 100);
    CHECK(std::set<uint32_t>(picks.begin(), picks.end()) == std::set<uint32_t>({3, 5, 9, 17}));
    d.groups[0].in = "inner";
    CHECK(run(3, 3).size() == 3); // it comes to an end
}

void testLists() {
    MusicDef d;
    d.tracks = {"a", "b", "c"};
    const auto run = [&](int times) {
        ListOrder order;
        Random rng(7);
        std::vector<uint32_t> out;
        uint32_t track = 0;
        while (static_cast<int>(out.size()) < times && nextOfList(d, order, rng, track)) out.push_back(track);
        return out;
    };
    CHECK(run(5) == std::vector<uint32_t>({0, 1, 2, 0, 1}));
    d.repeats = 2;
    CHECK(run(50).size() == 6);
    for (const Container order : {Container::Random, Container::Shuffle}) {
        d.order = order;
        d.repeats = 0;
        const std::vector<uint32_t> many = run(300);
        CHECK(many.size() == 300);
        for (size_t i = 1; i < many.size(); ++i) CHECK(many[i] != many[i - 1]);
        if (order == Container::Shuffle)
            for (size_t i = 0; i < many.size(); i += 3) CHECK(std::set<uint32_t>(many.begin() + static_cast<std::ptrdiff_t>(i), many.begin() + static_cast<std::ptrdiff_t>(i + 3)).size() == 3);
        d.repeats = 2;
        CHECK(run(50).size() == 6);
    }
    d.tracks = {"a"};
    d.repeats = 0;
    CHECK(run(3) == std::vector<uint32_t>({0, 0, 0}));
    d.tracks.clear();
    CHECK(run(3).empty());
}

} // namespace

void musicGraphTests() {
    testTempo();
    testProgram();
    testPoints();
    testSelfJumps();
    testLanding();
    testTable();
    testPicks();
    testLists();
}
