// Music with sections, jumps, transitions, groups of stems and playlists, as it sounds (MixerMusic.cpp, MixerSections.cpp).
// The files have a constant level for each part, so the level that is heard tells what plays, to the frame
#include "Format2Golden.h"
#include "TestKit.h"

#include "../src/Vorbis.h"
#include "mkaudio/Check.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using namespace mkaudio;

namespace {

constexpr uint64_t kAhead = 2400;  // frames playMusic starts after its call
constexpr uint64_t kBar = 19200;   // 600 beats a minute, 4 in a bar
constexpr uint64_t kBeat = 4800;
// Miniaudio's resampler holds a frame back wherever it is: in both buses (music and master), so all of it is heard that much later, and in events and tracks
// without sections, which are one more behind. Sections go without it
constexpr uint64_t kDelay = 2, kPlain = 1;
const std::string kSong = "mkaudio_m_song.wav", kOther = "mkaudio_m_other.wav", kStemA = "mkaudio_m_a.wav", kStemB = "mkaudio_m_b.wav", kStemC = "mkaudio_m_c.wav",
                  kFill = "mkaudio_m_fill.wav";
const std::string kGoldenMusic = std::string(MKAUDIO_TESTS_DIR) + "/golden/music";

bool writeLevels(const std::string& path, const std::vector<std::pair<float, uint64_t>>& parts) { // level, frames
    Rendered r;
    r.channels = 1;
    for (const auto& [level, frames] : parts) r.samples.insert(r.samples.end(), static_cast<size_t>(frames), level);
    std::ofstream out(path, std::ios::binary);
    out << writeWav(r);
    return out.good();
}

struct Player { // a mixer that decodes its music whole, and all it played (left channel)
    std::vector<std::string> log;
    Mixer mixer;
    std::vector<float> left;
    uint64_t block = 480;
    explicit Player(uint64_t seed = 5) {
        Desc desc;
        desc.noDevice = desc.decodeMusic = true;
        desc.seed = seed;
        desc.log = [this](LogLevel, const std::string& text) { log.push_back(text); };
        CHECK(mixer.init(desc));
    }
    void run(uint64_t frames) {
        std::vector<float> out(static_cast<size_t>(block) * 2);
        for (uint64_t at = 0; at < frames; at += block) {
            const uint64_t n = std::min(block, frames - at);
            mixer.update(static_cast<double>(n) / 48000.0);
            CHECK(mixer.render(out.data(), n) == n);
            for (uint64_t i = 0; i < n; ++i) left.push_back(out[static_cast<size_t>(i) * 2]);
        }
    }
    float at(uint64_t frame) const { return frame + kDelay < left.size() ? left[static_cast<size_t>(frame + kDelay)] : -1.0f; } // that was due then
    bool is(uint64_t from, uint64_t to, float level) const { // all of [from, to)
        if (to <= left.size()) to = std::min(to, left.size() - kDelay); // the rest is still on its way
        for (uint64_t i = from; i < to; ++i)
            if (std::fabs(at(i) - level) > 0.001f) {
                std::printf("  frame %llu is %g, not %g\n", static_cast<unsigned long long>(i), static_cast<double>(at(i)), static_cast<double>(level));
                return false;
            }
        return true;
    }
};

struct Told {
    std::vector<Notice> all;
    explicit Told(Mixer& mixer, uint32_t kinds) {
        CHECK(mixer.listen(kinds, "", [this](const Notice& n) { all.push_back(n); }) != 0);
    }
    Told(const Told&) = delete;
    Told& operator=(const Told&) = delete;
    std::string text() const { // "a@2400 ..."
        std::string out;
        for (const Notice& n : all) {
            const char* kind = n.kind == NoticeKind::MusicStarted ? "+" : n.kind == NoticeKind::MusicEnded ? (n.reason == EndReason::Finished ? "=" : "-") : n.kind == NoticeKind::MusicBar ? "|" : "";
            out += (out.empty() ? "" : " ") + std::string(kind) + (n.kind == NoticeKind::MusicSection || n.kind == NoticeKind::MusicMarker ? n.marker : n.kind == NoticeKind::MusicBar ? std::to_string(n.bar) : n.name) +
                   '@' + std::to_string(n.frame);
        }
        return out;
    }
};

// intro, a, b, c: a bar each, at 0.1, 0.2, 0.3 and 0.4
MusicDef song(std::vector<JumpDef> jumps = {}) {
    MusicDef d;
    d.name = "song";
    d.stems = {{"song", kSong}};
    d.bpm = 600.0f;
    d.crossfade = 0.0f;
    d.sections = {{"intro", 0.0f, 0.0f}, {"a", 0.4f, 0.0f}, {"b", 0.8f, 0.0f}, {"c", 1.2f, 0.0f}};
    d.jumps = std::move(jumps);
    for (JumpDef& j : d.jumps) j.fade = 0.0f;
    return d;
}
JumpDef jump(const char* from, const char* to, const char* at = "end") {
    JumpDef j;
    j.from = from;
    j.to = to;
    j.at = at;
    return j;
}
ParamDef threat() {
    ParamDef p;
    p.name = "threat";
    p.states = {{"calm", 0.0f}, {"boss", 1.0f}};
    return p;
}

void testJumps() {
    for (const uint64_t block : {uint64_t{480}, uint64_t{5000}}) { // to the frame, whatever the updates are
        Player p;
        p.block = block;
        MusicDef d = song({jump("a", "a"), jump("b", "a")});
        d.jumps[0].from = "intro";
        d.jumps[0].to = "b"; // intro, b, a, b by time, a ...
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(5 * kBar);
        CHECK(p.is(0, kAhead, 0.0f) && p.is(kAhead, kAhead + kBar, 0.1f) && p.is(kAhead + kBar, kAhead + 2 * kBar, 0.3f));
        CHECK(p.is(kAhead + 2 * kBar, kAhead + 3 * kBar, 0.2f) && p.is(kAhead + 3 * kBar, kAhead + 4 * kBar, 0.3f) && p.is(kAhead + 4 * kBar, 5 * kBar, 0.2f));
    }
    { // A loop by the stream, and the way out of it at the same frame
        Player p;
        MusicDef d = song({jump("a", "c"), jump("a", "a")});
        d.params = {threat()};
        d.jumps[0].conditions = {{"threat", Compare::Equal, "boss"}};
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(kAhead + 40 * kBar);
        p.mixer.setGlobalParam("threat", "boss");
        p.run(2 * kBar);
        CHECK(p.is(kAhead + kBar, kAhead + 41 * kBar, 0.2f) && p.is(kAhead + 41 * kBar, kAhead + 42 * kBar, 0.4f));
        CHECK(p.mixer.music().section == "intro" && p.mixer.music().bar == 42); // after c the loop of the track: back to 0. Bars go on counting
    }
    // A condition counts 0.2 s before the point
    for (const bool early : {true, false}) {
        Player p;
        MusicDef d = song({jump("intro", "c")});
        d.params = {threat()};
        d.jumps[0].conditions = {{"threat", Compare::Greater, "0.5"}};
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(kAhead + kBar - (early ? 3 * kBeat : kBeat));
        p.mixer.setGlobalParam("threat", 1.0f);
        p.run(2 * kBar);
        CHECK(p.is(kAhead + kBar, kAhead + kBar + 9000, early ? 0.4f : 0.2f));
    }
    { // A marker, a jump at once, and the end by a stop
        Player p;
        MusicDef d = song({jump("intro", "b", "early"), jump("b", "c", "immediate"), jump("c", "stop")});
        d.markers = {{"early", 0.25f}};
        d.params = {threat()};
        d.jumps[1].conditions = {{"threat", Compare::Equal, "1"}};
        p.mixer.setMusic({d});
        Told told(p.mixer, noticeBit(NoticeKind::MusicSection) | noticeBit(NoticeKind::MusicStarted) | noticeBit(NoticeKind::MusicEnded));
        p.mixer.playMusic("song");
        p.run(kAhead + 12000 + 4800);
        p.mixer.setGlobalParam("threat", 1.0f);
        const uint64_t now = p.left.size() + kAhead;
        p.run(2 * kBar);
        CHECK(p.is(kAhead, kAhead + 12000, 0.1f) && p.is(kAhead + 12000, now, 0.3f) && p.is(now, now + kBar, 0.4f) && p.is(now + kBar, now + kBar + 2000, 0.0f));
        CHECK(told.text() == "+song@2400 intro@2400 b@14400 c@" + std::to_string(now) + " =song@" + std::to_string(now + kBar));
        CHECK(p.mixer.music().track.empty());
        p.mixer.playMusic("song"); // it is over, so this isn't a track that plays already
        p.run(kAhead + 100);
        CHECK(p.mixer.music().track == "song" && p.mixer.music().section == "intro");
    }
    { // keep, and a fade
        Player p;
        MusicDef d = song();
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(kAhead + kBeat);
        CHECK(!p.mixer.musicGoTo("nowhere") && p.mixer.musicGoTo("b", Quantize::Beat, true));
        p.run(kBar);
        const uint64_t at = kAhead + 2 * kBeat; // the next beat after the lookahead
        CHECK(p.is(at - 1000, at, 0.1f) && p.is(at + 300, at + 2 * kBeat, 0.3f) && p.is(at + 2 * kBeat, at + 2 * kBeat + 1000, 0.4f)); // it landed on beat 2 of b
        CHECK(p.mixer.music().bar == 1);
    }
}

void testFlow() {
    // Sections that follow each other sound like the same file without any
    std::vector<float> sounds[2];
    for (const bool sections : {false, true}) {
        Player p;
        MusicDef d = song();
        d.loopStart = 0.4f;
        if (!sections) d.sections.clear();
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(10 * kBar);
        sounds[sections ? 1 : 0] = p.left;
    }
    sounds[0].erase(sounds[0].begin(), sounds[0].begin() + kPlain);
    sounds[1].resize(sounds[0].size());
    CHECK(sounds[0] == sounds[1]);
    { // "Use sections" on a track that loops
        Player p;
        MusicDef d = song();
        d.sections = {{"intro", 0.0f, 0.4f}, {"main", 0.4f, 0.0f}};
        d.jumps = {jump("main", "main")};
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(10 * kBar);
        p.left.resize(sounds[0].size());
        CHECK(p.left == sounds[0]);
    }
}

void testFills() {
    EventDef roll = event("roll", kFill); // 0.05 for two beats
    for (const bool there : {true, false}) {
        Player p;
        if (there) p.mixer.setEvents({roll});
        MusicDef d = song({jump("intro", "c")});
        d.jumps[0].fill = {"roll", 2.0f};
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(kAhead + 3 * kBar);
        const uint64_t out = kAhead + kBar, in = out + 2 * kBeat;
        CHECK(p.is(out - 100, out, 0.1f) && p.is(out + kPlain, in, there ? 0.05f : 0.0f) && p.is(in + kPlain, in + kBar, 0.4f));
        CHECK(culls(p.mixer, "roll", "missing fill") == (there ? 0u : 1u));
    }
    { // Loaded again while the fill plays: it still goes where it was about to
        Player p;
        p.mixer.setEvents({roll});
        MusicDef d = song({jump("intro", "c")});
        d.jumps[0].fill = {"roll", 2.0f};
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        const uint64_t out = kAhead + kBar, in = out + 2 * kBeat;
        p.run(out + 960);
        d.bus = "ui"; // all files are opened again
        p.mixer.setMusic({d});
        p.run(kBar + 2 * kBeat - 1920); // c still plays
        CHECK(p.is(out + 960, in, 0.05f) && p.is(in + kPlain, in + kBar - 1000, 0.4f) && p.mixer.music().section == "c");
    }
    { // Another word before the jump takes it back, and its fill
        Player p;
        p.mixer.setEvents({roll});
        MusicDef d = song({jump("intro", "c")});
        d.jumps[0].fill = {"roll", 2.0f};
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(kAhead + kBar - 7200); // it is decided
        p.mixer.stopMusic(0.0f);
        const uint64_t at = p.left.size() + kAhead;
        p.run(2 * kBar);
        CHECK(p.is(at - 100, at, 0.1f) && p.is(at, at + kBar, 0.0f));
    }
}

void testTransitions() {
    MusicDef from = song(), to;
    to.name = "other"; // 0.5 then 0.6, two bars each at half the tempo
    to.stems = {{"other", kOther}};
    to.bpm = 300.0f;
    to.crossfade = 0.0f;
    to.transition = Quantize::Bar;
    EnterDef row;
    row.from = "song.a";
    row.at = "beat";
    row.land = LandKind::Same;
    to.enters = {row};
    row.from = "*";
    row.at = "end";
    row.land = LandKind::Marker;
    row.landName = "late";
    to.enters.push_back(row);
    to.markers = {{"late", 0.9f}};
    const auto play = [&](uint64_t before, const Quantize* at) {
        Player p;
        p.mixer.setMusic({from, to});
        p.mixer.playMusic("song");
        p.run(kAhead + before);
        if (at) p.mixer.playMusic("other", *at);
        else p.mixer.playMusic("other");
        p.run(3 * kBar);
        p.left.erase(p.left.begin(), p.left.begin() + kDelay);
        return p.left;
    };
    const auto change = [](const std::vector<float>& s) { // the first frame of the other one
        return static_cast<uint64_t>(std::find_if(s.begin(), s.end(), [](float v) { return v > 0.45f; }) - s.begin());
    };
    // From a: at the next beat, and at the same bar and beat. Bar 1 of a slower song is at twice the time: 0.5 plays up to bar 1
    std::vector<float> s = play(kBar + 100, nullptr);
    uint64_t at = change(s);
    CHECK(at == kAhead + kBar + kBeat + kPlain && closeTo(s[static_cast<size_t>(at)], 0.6, 0.001)); // bar 1, beat 1
    const Quantize bar = Quantize::Bar; // it takes the place of the point only
    s = play(kBar + 100, &bar);
    at = change(s);
    CHECK(at == kAhead + 2 * kBar + kPlain && closeTo(s[static_cast<size_t>(at)], 0.5, 0.001)); // bar 2 is past the end of it: around, to bar 0
    // From another section: at its end, on the marker
    s = play(100, nullptr);
    at = change(s);
    CHECK(at == kAhead + kBar + kPlain && closeTo(s[static_cast<size_t>(at)], 0.6, 0.001));

    { // Plain tracks have a table, too
        Player p;
        from.sections.clear();
        to.enters = {row};
        to.enters[0].from = "song";
        to.enters[0].at = "beat";
        p.mixer.setMusic({from, to});
        p.mixer.playMusic("song");
        p.run(kAhead + 100);
        p.mixer.playMusic("other");
        p.run(kBar);
        CHECK(change(p.left) == kAhead + kBeat + kDelay + kPlain && closeTo(p.at(kAhead + kBeat + kPlain), 0.6, 0.001));
    }
}

MusicDef stemSong() {
    MusicDef d;
    d.name = "stems";
    d.bpm = 600.0f;
    d.crossfade = 0.0f;
    d.stemFade = 0.0f;
    for (const auto& [name, file] : {std::pair{"a", kStemA}, std::pair{"b", kStemB}, std::pair{"c", kStemC}}) { // 0.1, 0.2 and 0.4, two bars
        StemDef s;
        s.name = name;
        s.clip = {name, file};
        d.stemItems.push_back(s);
    }
    return d;
}

void testStems() {
    { // A curve, by number and state
        Player p;
        MusicDef d = stemSong();
        d.params = {threat()};
        CurveDef c;
        c.from = "threat";
        c.target = "c.volume";
        c.points = {{0.0f, 0.0f}, {1.0f, 1.0f}};
        d.curves = {c};
        d.stemItems[0].volume = 2.0f;
        p.mixer.setMusic({d});
        p.mixer.playMusic("stems");
        p.run(4800);
        CHECK(closeTo(p.left.back(), 0.4, 0.001));
        p.mixer.setGlobalParam("threat", 0.5f);
        p.run(4800);
        CHECK(closeTo(p.left.back(), 0.6, 0.001));
        p.mixer.setGlobalParam("threat", "boss");
        p.run(4800);
        CHECK(closeTo(p.left.back(), 0.8, 0.001));
        p.mixer.setGlobalParam("threat", "nobody"); // told once, and the good one stays
        p.run(4800);
        CHECK(closeTo(p.left.back(), 0.8, 0.001) && p.log.size() == 1);
    }
    // One of three in each round, to the frame
    const auto rounds = [](uint64_t seed) {
        Player p(seed);
        MusicDef d = stemSong();
        d.sections = {{"all", 0.0f, 0.4f}};
        d.jumps = {jump("all", "all")};
        d.groups.resize(1);
        d.groups[0].name = "g";
        for (StemDef& s : d.stemItems) s.in = "g";
        p.mixer.setMusic({d});
        p.mixer.playMusic("stems");
        p.run(kAhead + 20 * kBar);
        std::vector<float> levels;
        for (uint64_t i = 0; i < 20; ++i) {
            const uint64_t begin = kAhead + i * kBar;
            levels.push_back(p.at(begin + kBeat));
            CHECK(p.is(begin + (i ? 500 : 0), begin + kBar, levels.back()));
            if (i) CHECK(levels[i] != levels[i - 1]);
        }
        return levels;
    };
    CHECK(rounds(5) == rounds(5) && rounds(5) != rounds(6));
    // What music picks doesn't change what events pick
    std::string picks[2];
    for (const bool music : {false, true}) {
        Player p;
        EventDef e = event("e", kStemA);
        e.clips = {{"a", kStemA}, {"b", kStemB}, {"c", kStemC}};
        p.mixer.setEvents({e});
        MusicDef d = stemSong();
        d.groups.resize(1);
        d.groups[0].name = "g";
        for (StemDef& s : d.stemItems) s.in = "g";
        p.mixer.setMusic({d});
        if (music) p.mixer.playMusic("stems");
        for (int i = 0; i < 30; ++i) {
            const Handle h = p.mixer.play2D("e");
            p.run(480);
            picks[music ? 1 : 0] += static_cast<char>('0' + p.mixer.playhead(h).clip);
        }
    }
    CHECK(picks[0] == picks[1]);
}

void testPlaylists() {
    MusicDef one = song(), two, list;
    one.name = "one";
    one.sections.clear();
    one.loop = true; // that doesn't count here
    two = stemSong();
    two.name = "two";
    two.stemItems.resize(1); // 0.1, two bars
    list.name = "list";
    list.tracks = {"one", "gone", "two"};
    list.repeats = 1;
    const uint32_t kinds = noticeBit(NoticeKind::MusicStarted) | noticeBit(NoticeKind::MusicEnded);
    for (const float gap : {0.0f, 0.1f}) {
        Player p;
        list.gap = gap;
        p.mixer.setMusic({one, two, list});
        Told told(p.mixer, kinds);
        p.mixer.playMusic("list");
        p.run(kAhead + 100);
        CHECK(p.mixer.music().track == "one" && p.mixer.music().playlist == "list");
        p.mixer.playMusic("list"); // it plays already
        p.run(7 * kBar);
        const uint64_t begin = kAhead + 4 * kBar, next = begin + (gap > 0.0f ? 4800 : 0), end = next + 2 * kBar;
        CHECK(p.is(begin - 100, begin, 0.4f) && p.is(begin, next, 0.0f) && p.is(next, end, 0.1f) && p.is(end, end + 2000, 0.0f));
        const auto at = [](uint64_t frame) { return "@" + std::to_string(frame); };
        const std::string over = gap > 0.0f ? "=one" + at(begin) + " +two" + at(next) : "=one" + at(begin) + " +two" + at(begin);
        CHECK(told.text() == "+list@2400 +one@2400 " + over + " =two" + at(end) + " =list" + at(end));
        CHECK(culls(p.mixer, "gone", "missing music") == 1 && p.mixer.music().track.empty() && p.mixer.music().playlist.empty());
    }
    for (const int way : {0, 1, 2}) { // In the gap nothing plays that has to be waited for
        Player p;
        list.gap = 2.0f;
        MusicDef other = song();
        other.name = "other";
        other.stems = {{"other", kOther}};
        other.sections.clear();
        p.mixer.setMusic({one, two, list, other});
        p.mixer.playMusic("list");
        p.run(kAhead + 4 * kBar + 4800);
        CHECK(p.mixer.music().playlist == "list" && p.left.back() == 0.0f);
        const uint64_t at = p.left.size() + kAhead;
        if (way == 0) p.mixer.playMusic("other");
        else if (way == 1) p.mixer.musicNext();
        else p.mixer.playMusic("other", Quantize::Bar);
        p.run(kAhead + 4800);
        CHECK(p.is(at - 100, at, 0.0f) && p.is(at + kPlain, at + 4800, way == 1 ? 0.1f : 0.5f));
        CHECK(p.mixer.music().track == (way == 1 ? "two" : "other") && p.mixer.music().playlist == (way == 1 ? "list" : ""));
    }
    { // On to the next one, and out of the list
        Player p;
        list.gap = 0.0f;
        list.repeats = 0;
        p.mixer.setMusic({one, two, list});
        Told told(p.mixer, kinds);
        p.mixer.musicNext(); // nothing plays
        p.mixer.playMusic("list");
        p.run(kAhead + 100);
        p.mixer.musicNext();
        p.run(kBar);
        CHECK(p.mixer.music().track == "two");
        p.mixer.playMusic("one", Quantize::Beat);
        p.run(6 * kBar);
        CHECK(p.mixer.music().track == "one" && p.mixer.music().playlist.empty()); // and it loops again
        CHECK(told.text() == "+list@2400 +one@2400 -one@21600 +two@21600 -two@26400 -list@26400 +one@26400");
        p.mixer.playMusic("list");
        p.run(kBar);
        p.mixer.stopMusic(0.0f);
        p.run(kBar);
        CHECK(told.all.back().name == "list" && told.all.back().kind == NoticeKind::MusicEnded && told.all.back().reason == EndReason::Stopped);
    }
}

void testDucking() {
    EventDef hit = event("hit", kFill); // 0.05 for two beats
    for (const float duck : {1.0f, 0.5f}) {
        Player p;
        p.mixer.setEvents({hit});
        MusicDef d = song();
        d.sections.clear();
        d.stingerDuck = duck;
        d.stingerAttack = d.stingerRelease = 0.05f;
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        p.run(kAhead + 100);
        CHECK(p.mixer.stinger("hit", Quantize::Beat).valid());
        p.run(kBar);
        const uint64_t at = kAhead + kBeat;
        CHECK(p.is(at - 480, at, 0.1f));
        CHECK(p.is(at + 3400, at + 2 * kBeat - 480, duck == 1.0f ? 0.15f : 0.1f)); // the sound on top of the music
        CHECK(p.is(at + 2 * kBeat + 4000, at + 2 * kBeat + 4500, 0.1f));
    }
}

// miniaudio has one fade for a sound: a stop while it still comes in doesn't make it jump to its full volume
void testStopInFade() {
    for (const bool sections : {false, true}) {
        MusicDef d = song();
        d.stems = {{"a", kStemA}};
        d.sections.clear();
        if (sections) d.sections = {{"all", 0.0f, 0.0f}};
        d.crossfade = 0.8f; // 38400 frames
        {
            Player p;
            p.mixer.setMusic({d});
            p.mixer.playMusic("song");
            p.run(kAhead + 9600);
            const float now = p.left.back();
            CHECK(closeTo(now, 0.025, 0.001));
            const size_t from = p.left.size();
            p.mixer.stopMusic(0.1f);
            p.run(kBar);
            float most = 0.0f;
            for (size_t i = from; i < p.left.size(); ++i) most = std::max(most, p.left[i]);
            CHECK(most < now + 0.001f && p.is(from + kAhead + 4800, from + kBar, 0.0f));
        }
        { // One that stops later comes in first
            Player p;
            d.crossfade = 0.2f; // 9600
            MusicDef other = song();
            other.name = "other";
            other.stems = {{"other", kOther}};
            other.sections.clear();
            other.crossfade = 0.1f;
            p.mixer.setMusic({d, other});
            p.mixer.playMusic("song");
            p.run(kAhead + 1920);
            p.mixer.playMusic("other", Quantize::Bar); // in 17280 frames
            p.run(kBar + 9600);
            CHECK(closeTo(p.at(kAhead + 4800), 0.05, 0.001) && closeTo(p.at(kAhead + kBar - 10), 0.1, 0.001));
            CHECK(closeTo(p.at(kAhead + kBar + 2400), 0.05 + 0.25, 0.002) && closeTo(p.at(kAhead + kBar + 6000), 0.5, 0.001));
        }
    }
}

// A plain track whose stemParam is declared, by the name of a state
void testStemStates() {
    Player p;
    MusicDef d = song();
    d.sections.clear();
    d.stems = {{"a", kStemA}, {"b", kStemB}};
    d.stemParam = "threat";
    d.stemFade = 0.0f;
    d.params = {threat()};
    p.mixer.setMusic({d});
    p.mixer.playMusic("song");
    p.run(kAhead + 4800);
    CHECK(closeTo(p.left.back(), 0.1, 0.001));
    p.mixer.setGlobalParam("threat", "boss");
    p.run(4800);
    CHECK(closeTo(p.left.back(), 0.3, 0.001));
}

// tone.ogg: a second of 440 Hz
void testOgg() {
    const std::string tone = std::string(MKAUDIO_TESTS_DIR) + "/tone.ogg";
    { // It knows its length, and a jump lands where decoding from the start comes to
        ma_decoding_backend_vtable* backends[] = {&g_vorbisDecoder};
        ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, 48000);
        config.ppCustomBackendVTables = backends;
        config.customBackendCount = 1;
        ma_decoder decoder;
        CHECK(ma_decoder_init_vfs(nullptr, tone.c_str(), &config, &decoder) == MA_SUCCESS); // as the mixer opens files: by a path alone miniaudio takes its own decoder
        CHECK(decoder.pBackendVTable == &g_vorbisDecoder);
        ma_uint64 length = 0, got = 0;
        CHECK(ma_decoder_get_length_in_pcm_frames(&decoder, &length) == MA_SUCCESS && length == 48000);
        std::vector<float> all(50000), part(500);
        CHECK(ma_decoder_read_pcm_frames(&decoder, all.data(), all.size(), &got) == MA_SUCCESS && got == length);
        for (const ma_uint64 at : {ma_uint64{30000}, ma_uint64{0}, ma_uint64{1}, ma_uint64{12345}, ma_uint64{47800}}) {
            CHECK(ma_decoder_seek_to_pcm_frame(&decoder, at) == MA_SUCCESS);
            ma_decoder_read_pcm_frames(&decoder, part.data(), part.size(), &got);
            CHECK(got == std::min<ma_uint64>(part.size(), length - at));
            float off = 0.0f;
            for (size_t i = 0; i < got; ++i) off = std::max(off, std::fabs(part[i] - all[static_cast<size_t>(at) + i]));
            CHECK(off < 1e-4f);
        }
        ma_decoder_uninit(&decoder);
        const std::string wav = kStemA; // others are left to miniaudio
        CHECK(ma_decoder_init_file(wav.c_str(), &config, &decoder) == MA_SUCCESS && decoder.pBackendVTable != &g_vorbisDecoder);
        ma_decoder_uninit(&decoder);
    }
    for (const bool packed : {false, true}) {
        const auto start = [&](Mixer& mixer) {
            Desc desc;
            desc.noDevice = true;
            if (packed)
                desc.readFile = [](const std::string& path, std::vector<uint8_t>& out) {
                    std::ifstream in(path, std::ios::binary);
                    out.assign(std::istreambuf_iterator<char>(in), {});
                    return !out.empty();
                };
            CHECK(mixer.init(desc));
        };
        MusicDef d;
        d.name = "song";
        d.stems = {{"tone", tone}};
        d.crossfade = 0.0f;
        d.loop = false;
        { // A plain track ends
            Mixer mixer;
            start(mixer);
            mixer.setMusic({d});
            mixer.playMusic("song");
            renderLeft(mixer, 0.5, [](int) {}, std::chrono::milliseconds(3));
            CHECK(closeTo(mixer.music().length, 1.0, 0.001) && mixer.music().track == "song");
            renderLeft(mixer, 0.7, [](int) {}, std::chrono::milliseconds(3));
            CHECK(mixer.music().track.empty());
        }
        d.sections = {{"a", 0.0f, 0.4f}, {"b", 0.4f, 0.0f}};
        d.jumps = {jump("a", "a")};
        std::vector<std::string> names;
        const std::vector<float> s = steady(0.06, [&](std::chrono::milliseconds wait) { // sections by the file's length: a goes round, and on into b by the game
            Mixer mixer;
            start(mixer);
            mixer.setMusic({d});
            mixer.playMusic("song");
            names.clear();
            std::vector<float> left = renderLeft(mixer, 1.0, [&](int i) {
                if (i == 30 || i == 50) names.push_back(mixer.music().section);
                if (i == 40) CHECK(mixer.musicGoTo("b", Quantize::Immediate));
            }, wait);
            CHECK(closeTo(mixer.music().length, 1.0, 0.001));
            return left;
        });
        CHECK(names == std::vector<std::string>({"a", "b"}) && peakOf(s, 0.1, 1.0) > 0.05f);
        CHECK(closeTo(hzOf(s, 0.1, 0.4), 440.0, 5.0) && closeTo(hzOf(s, 0.8, 1.0), 440.0, 5.0));
    }
}

void testChanges() {
    { // playMusic takes back a jump that is decided
        Player p;
        MusicDef other = song();
        other.name = "other";
        other.stems = {{"other", kOther}};
        other.sections.clear();
        p.mixer.setMusic({song({jump("intro", "c")}), other});
        p.mixer.playMusic("song");
        p.run(kAhead + kBar - 7200);
        const uint64_t at = p.left.size() + kAhead;
        p.mixer.playMusic("other", Quantize::Immediate);
        p.run(kBar);
        CHECK(p.is(at - 100, at, 0.1f) && p.is(at + kPlain, at + 9600, 0.5f));
    }
    { // A long time between two updates: the jump comes late, and lands where it would be by then
        Player p;
        p.mixer.setMusic({song({jump("intro", "b"), jump("c", "c")})});
        p.mixer.playMusic("song");
        p.run(kAhead + 100);
        p.block = 48000;
        p.run(48000); // over the end of the intro and all of b
        p.block = 480;
        p.run(kBar);
        CHECK(p.log.size() == 1 && p.mixer.music().section == "c" && closeTo(p.left.back(), 0.4, 0.001));
        const MusicInfo info = p.mixer.music();
        CHECK(info.nextSection == "c" && info.nextIn > 0.0 && info.nextIn <= 0.4);
    }
    { // The file is loaded again while it plays
        Player p;
        MusicDef d = song({jump("a", "a")});
        p.mixer.setMusic({d});
        p.mixer.playMusic("song");
        Told told(p.mixer, noticeBit(NoticeKind::MusicStarted) | noticeBit(NoticeKind::MusicEnded));
        p.run(kAhead + 2 * kBar + 100);
        d.volume = 0.5f;
        p.mixer.setMusic({d}); // the same sections: nothing is opened again
        p.run(4800);
        CHECK(p.mixer.music().section == "a" && closeTo(p.left.back(), 0.1, 0.001));
        d.sections.erase(d.sections.begin() + 1); // a is gone, its place belongs to the intro now
        d.jumps.clear();
        p.mixer.setMusic({d});
        p.run(4800);
        CHECK(p.mixer.music().section == "intro" && closeTo(p.left.back(), 0.1, 0.001));
        d.sections.clear();
        p.mixer.setMusic({d});
        p.run(4800);
        CHECK(p.mixer.music().track == "song" && p.mixer.music().section.empty() && closeTo(p.left.back(), 0.1, 0.001));
        CHECK(told.all.size() == 1); // for the listeners it is one track
        p.mixer.setMusic({});
        p.run(9600);
        CHECK(p.mixer.music().track.empty() && p.left.back() == 0.0f);
    }
    { // Calls at any time
        Mixer mixer;
        CHECK(!mixer.musicGoTo("a"));
        mixer.musicNext();
        Player p;
        CHECK(!p.mixer.musicGoTo("a"));
        p.mixer.setMusic({song()});
        p.mixer.playMusic("song");
        CHECK(p.mixer.musicGoTo("b")); // before it has begun: it begins there
        p.run(kAhead + 1000);
        CHECK(closeTo(p.left.back(), 0.3, 0.001) && p.mixer.music().section == "b");
    }
}

void testFinished() { // a plain track that doesn't loop
    Player p;
    MusicDef d = song();
    d.sections.clear();
    d.loop = false;
    p.mixer.setMusic({d});
    int ends = 0;
    p.mixer.listen(noticeBit(NoticeKind::MusicEnded), "", [&](const Notice& n) {
        CHECK(n.reason == EndReason::Finished && n.frame == kAhead + 4 * kBar);
        if (++ends == 1) p.mixer.playMusic("song"); // once more
    });
    p.mixer.playMusic("song");
    p.run(kAhead + 4 * kBar + 480);
    CHECK(ends == 1);
    p.run(kBar);
    CHECK(p.mixer.music().track == "song" && p.is(kAhead + 4 * kBar + 480 + kAhead, 5 * kBar, 0.1f));

    Player q; // nobody listens, and another one doesn't wait for a beat of the dead one
    MusicDef slow = d;
    slow.bpm = 6.0f;
    slow.name = "slow";
    q.mixer.setMusic({d, slow});
    q.mixer.playMusic("slow");
    q.run(kAhead + 4 * kBar + 960);
    CHECK(q.mixer.music().track.empty());
    q.mixer.playMusic("song");
    q.run(kAhead + 500);
    CHECK(q.mixer.music().track == "song" && closeTo(q.left.back(), 0.1, 0.001));
}

void testOrder() { // what comes at one frame
    Player p;
    MusicDef other = song();
    other.name = "other";
    p.mixer.setMusic({song(), other});
    Told told(p.mixer, noticeBit(NoticeKind::MusicSection) | noticeBit(NoticeKind::MusicStarted) | noticeBit(NoticeKind::MusicEnded) | noticeBit(NoticeKind::MusicBar));
    p.mixer.playMusic("song");
    p.run(kAhead + 100);
    p.mixer.playMusic("other");
    p.run(kBar + 100);
    CHECK(told.text() == "+song@2400 intro@2400 |0@2400 -song@21600 +other@21600 intro@21600 |0@21600");
}

// ---------------------------------------------------------------- tests/golden/music.events
std::vector<Envelope> renderGolden() {
    EventFile file;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(readText(kGoldenMusic + ".events"), file, &messages) && messages.empty());
    CHECK(eventsFormatOf(file) == 3);
    const std::string written = writeEvents(file);
    EventFile again;
    CHECK(parseEvents(written, again, &messages) && messages.empty() && writeEvents(again) == written);
    writeFormat2Clips();
    resolveClips(file, format2Clip);
    for (const Problem& p : checkEvents(file)) CHECK(!p.error);
    std::vector<Envelope> out(2);
    std::string error;
    CHECK(renderMusicEnvelope(file, "battle", readText(kGoldenMusic + ".script"), out[0], error));
    CHECK(renderMusicEnvelope(file, "night", "", out[1], error)); // a playlist
    CHECK(!renderMusicEnvelope(file, "nobody", "", out.emplace_back(), error) && !renderMusicEnvelope(file, "battle", "1 jump x\n", out.back(), error));
    out.pop_back();
    removeFormat2Clips();
    return out;
}

} // namespace

int updateMusicGolden() {
    std::string text = "# The tracks of music.events (MusicTests.cpp). mkaudio_tests --update-golden writes it\n";
    for (const Envelope& e : renderGolden()) text += writeEnvelope(e);
    if (g_failed) return 1;
    std::ofstream(kGoldenMusic + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kGoldenMusic.c_str());
    return 0;
}

void musicTests() {
    CHECK(writeLevels(kSong, {{0.1f, kBar}, {0.2f, kBar}, {0.3f, kBar}, {0.4f, kBar}}) && writeLevels(kOther, {{0.5f, 2 * kBar}, {0.6f, 2 * kBar}}));
    CHECK(writeLevels(kStemA, {{0.1f, 2 * kBar}}) && writeLevels(kStemB, {{0.2f, 2 * kBar}}) && writeLevels(kStemC, {{0.4f, 2 * kBar}}));
    CHECK(writeLevels(kFill, {{0.05f, 2 * kBeat}}));
    testJumps();
    testFlow();
    testFills();
    testTransitions();
    testStems();
    testPlaylists();
    testDucking();
    testStopInFade();
    testStemStates();
    testOgg();
    testChanges();
    testFinished();
    testOrder();
    checkRecorded(kGoldenMusic + ".golden", renderGolden());
    for (const std::string& file : {kSong, kOther, kStemA, kStemB, kStemC, kFill}) std::remove(file.c_str());
}
