// Listeners (Mixer::listen): what comes, in which frame and order, and what a listener may do
#include "Format2Golden.h"
#include "../src/Notices.h"
#include "TestKit.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kSong = "mkaudio_n_song.wav", kSecond = "mkaudio_n_second.wav", kQuarter = "mkaudio_n_quarter.wav", kTick = "mkaudio_n_tick.wav";
const std::string kCallbacks = std::string(MKAUDIO_TESTS_DIR) + "/golden/callbacks";

struct Heard { // everything a mixer tells
    std::vector<Notice> all;
    explicit Heard(Mixer& mixer, uint32_t kinds = ~0u, const char* name = "") {
        CHECK(mixer.listen(kinds, name, [this](const Notice& n) { all.push_back(n); }) != 0);
    }
    Heard(const Heard&) = delete;
    Heard& operator=(const Heard&) = delete;
    std::vector<Notice> of(NoticeKind kind) const {
        std::vector<Notice> out;
        for (const Notice& n : all)
            if (n.kind == kind) out.push_back(n);
        return out;
    }
    size_t count(NoticeKind kind) const { return of(kind).size(); }
    // Of this sound: its only end. Dropped and counted as an error if there isn't exactly one
    bool ended(Handle h, EndReason why) const {
        size_t ends = 0;
        bool right = false;
        for (const Notice& n : all) {
            if (n.kind != NoticeKind::Ended || n.handle.index != h.index || n.handle.generation != h.generation) continue;
            ++ends;
            right = n.reason == why;
        }
        return ends == 1 && right;
    }
};

// Updates and mixes in blocks until this many frames went by
void run(Mixer& mixer, uint64_t frames, uint64_t block = 480) {
    std::vector<float> out(static_cast<size_t>(block) * 2);
    for (uint64_t at = 0; at < frames; at += block) {
        const uint64_t n = std::min(block, frames - at);
        mixer.update(static_cast<double>(n) / 48000.0);
        CHECK(mixer.render(out.data(), n) == n);
    }
}

// The markers told, against the frames they belong to
void markersAre(const Heard& heard, const std::vector<std::pair<std::string, uint64_t>>& want, int line, double tolerance = 2.0) {
    const std::vector<Notice> got = heard.of(NoticeKind::Marker);
    bool same = got.size() == want.size();
    for (size_t i = 0; same && i < got.size(); ++i)
        same = got[i].marker == want[i].first && closeTo(static_cast<double>(got[i].frame), static_cast<double>(want[i].second), tolerance);
    CHECK(same);
    if (same) return;
    std::printf("  line %d:", line);
    for (const Notice& n : got) std::printf(" %s %llu", n.marker.c_str(), static_cast<unsigned long long>(n.frame));
    std::printf("\n");
}

MusicDef song(const char* name) {
    MusicDef m;
    m.name = name;
    m.stems = {{name, kSong}};
    m.bpm = 120.0f;
    m.offset = 0.0f;
    m.loop = true;
    return m;
}

constexpr uint64_t kAhead = 2400; // music begins this much after playMusic

void testBeats() {
    for (const uint32_t perBar : {4u, 3u}) {
        std::vector<std::vector<Notice>> runs;
        for (const uint64_t block : {uint64_t{64}, uint64_t{480}, uint64_t{5000}}) {
            Quiet q;
            MusicDef m = song("song");
            m.offset = 0.1f;
            m.beatsPerBar = perBar;
            m.markers = {{"late", 1.5f}, {"early", 0.25f}, {"never", 9.0f}};
            q.mixer.setMusic({m});
            Heard heard(q.mixer);
            q.mixer.playMusic("song");
            run(q.mixer, 250000, block);
            std::erase_if(heard.all, [](const Notice& n) { return n.frame >= 230000; }); // the blocks end at different frames
            runs.push_back(heard.all);
            for (const Notice& n : heard.all) CHECK(n.name == "song" && n.late >= 0.0 && n.late <= static_cast<double>(block) / 48000.0 + 1e-9);

            const std::vector<Notice> beats = heard.of(NoticeKind::MusicBeat);
            CHECK(beats.size() == 10); // 7200 + n * 24000
            for (size_t i = 0; i < beats.size(); ++i)
                CHECK(beats[i].frame == kAhead + 4800 + i * 24000 && beats[i].bar == i / perBar && beats[i].beat == i % perBar);
            const std::vector<Notice> bars = heard.of(NoticeKind::MusicBar);
            CHECK(bars.size() == (10 + perBar - 1) / perBar);
            for (size_t i = 0; i < bars.size(); ++i) CHECK(bars[i].frame == kAhead + 4800 + i * perBar * 24000 && bars[i].bar == i);
            for (size_t i = 0; i < heard.all.size(); ++i)
                if (heard.all[i].kind == NoticeKind::MusicBar) CHECK(i + 1 < heard.all.size() && heard.all[i + 1].kind == NoticeKind::MusicBeat && heard.all[i + 1].frame == heard.all[i].frame);

            // The song is 2 s long: each marker once a round
            std::vector<uint64_t> early, late;
            for (const Notice& n : heard.of(NoticeKind::MusicMarker)) (n.marker == "early" ? early : late).push_back(n.frame);
            CHECK(early == std::vector<uint64_t>({14400, 110400, 206400}) && late == std::vector<uint64_t>({74400, 170400}));
            CHECK(!heard.all.empty() && heard.all[0].kind == NoticeKind::MusicStarted && heard.all[0].frame == kAhead && heard.count(NoticeKind::MusicStarted) == 1);
        }
        const auto same = [](const Notice& a, const Notice& b) {
            return a.kind == b.kind && a.name == b.name && a.marker == b.marker && a.frame == b.frame && a.bar == b.bar && a.beat == b.beat;
        };
        for (const auto& r : runs) CHECK(std::equal(r.begin(), r.end(), runs[0].begin(), runs[0].end(), same));
    }
}

void testMusicChanges() {
    Quiet q;
    MusicDef a = song("a"), b = song("b"), once = song("once");
    a.crossfade = b.crossfade = 0.5f;
    once.loop = false;
    q.mixer.setMusic({a, b, once});
    Heard heard(q.mixer, noticeBit(NoticeKind::MusicEnded) | noticeBit(NoticeKind::MusicStarted) | noticeBit(NoticeKind::MusicBar));
    q.mixer.playMusic("a");
    run(q.mixer, 48000);
    q.mixer.playMusic("b", Quantize::Bar);
    run(q.mixer, 96000);
    const uint64_t bar = kAhead + 96000;
    std::vector<Notice> at;
    for (const Notice& n : heard.all)
        if (n.frame == bar) at.push_back(n);
    CHECK(at.size() == 3);
    if (at.size() == 3) {
        CHECK(at[0].kind == NoticeKind::MusicEnded && at[0].name == "a" && at[0].reason == EndReason::Stopped);
        CHECK(at[1].kind == NoticeKind::MusicStarted && at[1].name == "b");
        CHECK(at[2].kind == NoticeKind::MusicBar && at[2].name == "b" && at[2].bar == 0);
    }
    // No bar of the one that fades out, and stopMusic tells its end when the fade begins
    heard.all.clear();
    q.mixer.stopMusic(1.0f);
    run(q.mixer, 96000);
    CHECK(heard.count(NoticeKind::MusicEnded) == 1 && heard.of(NoticeKind::MusicEnded)[0].frame == 144000 + kAhead);
    CHECK(heard.count(NoticeKind::MusicBar) == 0);
    // One that plays through
    heard.all.clear();
    q.mixer.playMusic("once");
    run(q.mixer, 120000);
    const std::vector<Notice> ends = heard.of(NoticeKind::MusicEnded);
    CHECK(ends.size() == 1 && ends[0].reason == EndReason::Finished && ends[0].frame == 240000 + kAhead + 96000);
    CHECK(heard.count(NoticeKind::MusicBar) == 1); // its second would be the end
    // For a reload it is still the same track
    q.mixer.stopMusic(0.0f);
    run(q.mixer, 9600);
    q.mixer.playMusic("a");
    run(q.mixer, 48000);
    heard.all.clear();
    CHECK(q.mixer.reloadClip(kSong));
    run(q.mixer, 96000);
    CHECK(heard.count(NoticeKind::MusicEnded) == 0 && heard.count(NoticeKind::MusicStarted) == 0 && heard.count(NoticeKind::MusicBar) == 1);
}

void testStall() {
    Quiet q;
    q.mixer.setMusic({song("song")});
    EventDef loop = event("loop", kQuarter);
    loop.loop = true;
    loop.markers = {{"m", 0.1f}};
    q.mixer.setEvents({loop});
    Heard heard(q.mixer);
    q.mixer.playMusic("song");
    q.mixer.play2D("loop");
    run(q.mixer, 9600);
    heard.all.clear();
    std::vector<float> out(48000 * 2);
    for (int i = 0; i < 60; ++i) q.mixer.render(out.data(), 48000);
    q.mixer.update(0.1);
    const std::vector<Notice> beats = heard.of(NoticeKind::MusicBeat);
    CHECK(beats.size() == 32 && beats[0].beat == (beats[31].beat + 1) % 4);
    CHECK(!beats.empty() && beats.back().late <= 0.5);
    CHECK(heard.count(NoticeKind::Marker) == 1);
    CHECK(q.log.size() == 2);
}

void testMarkers() {
    EventDef e = event("e", kSecond);
    e.markers = {{"b", 0.3f}, {"a", 0.1f}, {"zero", 0.0f}, {"never", 1.0f}, {"below", -1.0f}};
    for (const uint64_t block : {uint64_t{64}, uint64_t{480}, uint64_t{5000}}) {
        Quiet q;
        q.mixer.setEvents({e});
        Heard heard(q.mixer);
        const Handle h = q.mixer.play2D("e");
        run(q.mixer, 60000, block);
        markersAre(heard, {{"zero", 0}, {"a", 4800}, {"b", 14400}}, __LINE__);
        CHECK(heard.ended(h, EndReason::Finished) && heard.count(NoticeKind::Started) == 1);
        CHECK(!heard.all.empty() && heard.all.front().kind == NoticeKind::Started && heard.all.back().kind == NoticeKind::Ended);
        for (const Notice& n : heard.all) CHECK(n.name == "e" && n.handle.index == h.index && n.handle.generation == h.generation);
    }
    { // They belong to the audio
        Quiet q;
        EventDef slow = e;
        slow.pitch = 0.5f;
        q.mixer.setEvents({slow});
        Heard heard(q.mixer);
        q.mixer.play2D("e");
        run(q.mixer, 48000);
        markersAre(heard, {{"zero", 0}, {"a", 9600}, {"b", 28800}}, __LINE__);
    }
    { // Loops. The first update of one moves it on by its own time, 480 frames
        Quiet q;
        EventDef loop = event("loop", kQuarter);
        loop.loop = true;
        loop.markers = {{"m", 0.1f}, {"zero", 0.0f}};
        q.mixer.setEvents({loop});
        Heard heard(q.mixer);
        q.mixer.play2D("loop");
        run(q.mixer, 36000);
        markersAre(heard, {{"zero", 0}, {"m", 4320}, {"zero", 11520}, {"m", 16320}, {"zero", 23520}, {"m", 28320}, {"zero", 35520}}, __LINE__);
    }
    { // Virtual: too far away
        Quiet q;
        EventDef loop = event("loop", kQuarter);
        loop.loop = loop.spatial = true;
        loop.maxDistance = 10.0f;
        loop.markers = {{"m", 0.1f}};
        q.mixer.setEvents({loop});
        Heard heard(q.mixer);
        q.mixer.play("loop", {1000.0f, 0.0f, 0.0f});
        run(q.mixer, 30000);
        CHECK(q.mixer.stats().virtualVoices == 1);
        markersAre(heard, {{"m", 4320}, {"m", 16320}, {"m", 28320}}, __LINE__);
    }
    { // A timeline: length 0.5 s from 0.1 s on again and again
        EventFile file;
        CHECK(parseEvents("event t\nloop true\nspatial false\nlength 0.5\nloopStart 0.1\ntrack t\nclip a x\na.in t\nmarker intro 0.05\nmarker hit 0.3\n", file));
        resolveClips(file, [](const std::string&) { return kSecond; });
        for (const uint64_t block : {uint64_t{64}, uint64_t{480}, uint64_t{5000}}) {
            Quiet q;
            q.mixer.setEvents(file.events);
            Heard heard(q.mixer);
            q.mixer.play2D("t");
            run(q.mixer, 60000, block);
            markersAre(heard, {{"intro", 2400}, {"hit", 14400}, {"hit", 33600}, {"hit", 52800}}, __LINE__);
        }
    }
    { // seek: past one, onto one, and back
        Quiet q;
        q.mixer.setEvents({e});
        Heard heard(q.mixer);
        const Handle h = q.mixer.play2D("e");
        run(q.mixer, 2400);
        q.mixer.seek(h, 0.2);
        run(q.mixer, 2400);
        q.mixer.seek(h, 0.3);
        run(q.mixer, 2400);
        q.mixer.seek(h, 0.05);
        run(q.mixer, 4800);
        markersAre(heard, {{"zero", 0}, {"b", 4800}, {"a", 9600}}, __LINE__);
    }
    { // pause
        Quiet q;
        q.mixer.setEvents({e});
        Heard heard(q.mixer);
        const Handle h = q.mixer.play2D("e");
        run(q.mixer, 2400);
        q.mixer.pause(h, true);
        run(q.mixer, 9600);
        q.mixer.pause(h, false);
        run(q.mixer, 14400);
        markersAre(heard, {{"zero", 0}, {"a", 14400}, {"b", 24000}}, __LINE__);
    }
    { // New definitions meanwhile, and one who listens late
        Quiet q;
        q.mixer.setEvents({e});
        q.mixer.play2D("e");
        run(q.mixer, 2400);
        Heard heard(q.mixer);
        run(q.mixer, 1200);
        for (int i = 0; i < 10; ++i) {
            q.mixer.setEvents({e});
            run(q.mixer, 480);
        }
        run(q.mixer, 9600);
        markersAre(heard, {{"a", 4800}, {"b", 14400}}, __LINE__, 480.0); // by the place the sound is read at, which is up to a chunk ahead
        CHECK(heard.count(NoticeKind::Started) == 0);
    }
}

void testEnds() {
    Quiet q;
    const EventDef plain = event("plain", kSecond), tick = event("tick", kTick);
    EventDef one = event("one", kSecond), none = event("none", kSecond), cool = event("cool", kTick), late = event("late", kSecond), gone = event("gone", kSecond);
    one.maxInstances = none.maxInstances = late.maxInstances = 1;
    one.steal = late.steal = Steal::Oldest;
    none.steal = Steal::None;
    cool.cooldown = 1.0f;
    late.delay = 0.1f;
    q.mixer.setEvents({plain, tick, one, none, cool, late, gone});
    Heard heard(q.mixer);

    const Handle finished = q.mixer.play2D("tick"), stopped = q.mixer.play2D("plain"), faded = q.mixer.play2D("plain");
    const Handle stolen = q.mixer.play2D("one"), first = q.mixer.play2D("none"), cooled = q.mixer.play2D("cool");
    run(q.mixer, 4800);
    CHECK(heard.ended(finished, EndReason::Finished));
    q.mixer.stop(stopped);
    q.mixer.stop(faded, 0.1f);
    const Handle thief = q.mixer.play2D("one"), refused = q.mixer.play2D("none"), again = q.mixer.play2D("cool");
    run(q.mixer, 2400);
    CHECK(heard.ended(stopped, EndReason::Stopped) && heard.ended(stolen, EndReason::Cut) && heard.ended(refused, EndReason::Dropped));
    CHECK(heard.ended(cooled, EndReason::Finished) && heard.ended(again, EndReason::Dropped));
    CHECK(!heard.ended(faded, EndReason::Stopped)); // it is still heard
    run(q.mixer, 4800);
    CHECK(heard.ended(faded, EndReason::Stopped));
    const Handle vanished = q.mixer.play2D("gone");
    run(q.mixer, 480);
    q.mixer.setEvents({plain, tick, one, none, cool, late});
    run(q.mixer, 480);
    CHECK(heard.ended(vanished, EndReason::Stopped) && !heard.ended(thief, EndReason::Stopped));
    q.mixer.stopAll();
    run(q.mixer, 480);
    CHECK(heard.ended(thief, EndReason::Stopped) && heard.ended(first, EndReason::Stopped));
    CHECK(heard.count(NoticeKind::Started) == 8 && heard.count(NoticeKind::Ended) == 10); // all but the two that were dropped

    // A delay
    heard.all.clear();
    const Handle waits = q.mixer.play2D("late"); // at frame 13440
    run(q.mixer, 9600);
    CHECK(heard.count(NoticeKind::Started) == 1 && closeTo(static_cast<double>(heard.all[0].frame), 13440.0 + 4800.0, 2.0));
    q.mixer.stop(waits);
    run(q.mixer, 480);
    heard.all.clear();
    const Handle early = q.mixer.play2D("late");
    run(q.mixer, 960);
    q.mixer.stop(early);
    run(q.mixer, 480);
    CHECK(heard.ended(early, EndReason::Stopped) && heard.count(NoticeKind::Started) == 0);
    heard.all.clear();
    const Handle pushed = q.mixer.play2D("late");
    run(q.mixer, 960);
    q.mixer.play2D("late");
    run(q.mixer, 960);
    CHECK(heard.ended(pushed, EndReason::Dropped) && heard.count(NoticeKind::Started) == 0);
    q.mixer.stopAll();

    // Of one sound: goes by itself
    int ends = 0;
    const Handle h = q.mixer.play2D("tick");
    CHECK(q.mixer.listen(h, noticeBit(NoticeKind::Ended), [&](const Notice& n) { ends += n.handle.index == h.index && n.handle.generation == h.generation; }) != 0);
    q.mixer.play2D("tick");
    run(q.mixer, 4800);
    CHECK(ends == 1);
    CHECK(q.mixer.listen(h, ~0u, [](const Notice&) {}) == 0 && q.mixer.listen(0, "", [](const Notice&) {}) == 0 && q.mixer.listen(~0u, "", {}) == 0);
    heard.all.clear();
    q.mixer.playFile(kTick);
    run(q.mixer, 4800);
    CHECK(heard.count(NoticeKind::Started) == 1 && heard.count(NoticeKind::Ended) == 1 && heard.all[0].name.empty());
}

void testInside() { // what a listener may do
    const EventDef tick = event("tick", kTick), plain = event("plain", kSecond);
    {
        Quiet q;
        q.mixer.setEvents({tick});
        int inside = 0, most = 0, plays = 0;
        q.mixer.listen(noticeBit(NoticeKind::Ended), "tick", [&](const Notice&) {
            most = std::max(most, ++inside);
            q.mixer.setEvents({tick});
            q.mixer.play2D("tick");
            q.mixer.update(0.01); // does nothing
            ++plays;
            --inside;
        });
        q.mixer.play2D("tick");
        run(q.mixer, 48000);
        CHECK(most == 1 && plays > 10 && plays < 100 && q.log.size() == 1);
    }
    {
        Quiet q;
        q.mixer.setEvents({tick, plain});
        int self = 0, other = 0, added = 0;
        uint32_t own = 0, second = 0;
        own = q.mixer.listen(noticeBit(NoticeKind::Started), "", [&](const Notice&) {
            ++self;
            q.mixer.unlisten(own);
            q.mixer.unlisten(second);
            q.mixer.listen(~0u, "", [&](const Notice&) { ++added; });
        });
        second = q.mixer.listen(~0u, "", [&](const Notice&) { ++other; });
        q.mixer.play2D("plain");
        q.mixer.play2D("plain");
        run(q.mixer, 480);
        CHECK(self == 1 && other == 0 && added == 0); // the new one hears what comes from now on
        q.mixer.play2D("plain");
        run(q.mixer, 480);
        CHECK(self == 1 && other == 0 && added == 1);
    }
    {
        Quiet q;
        q.mixer.setEvents({plain});
        int calls = 0;
        q.mixer.listen(~0u, "", [&](const Notice&) {
            ++calls;
            q.mixer.shutdown();
        });
        const Handle old = q.mixer.play2D("plain");
        q.mixer.play2D("plain");
        q.mixer.update(0.01);
        CHECK(calls == 1 && !q.mixer.ready());
        Desc desc;
        desc.noDevice = true;
        CHECK(q.mixer.init(desc));
        q.mixer.setEvents({plain});
        const Handle next = q.mixer.play2D("plain");
        run(q.mixer, 480);
        CHECK(calls == 1); // it is gone
        CHECK(old.index != next.index || old.generation != next.generation); // no old handle means a new sound
    }
    { // What a listener holds goes at once, and may take others with it
        Quiet q;
        q.mixer.setEvents({plain});
        struct Holds {
            Mixer& mixer;
            uint32_t id = 0;
            ~Holds() { mixer.unlisten(id); }
        };
        auto holds = std::make_shared<Holds>(Holds{q.mixer});
        const std::weak_ptr<Holds> there = holds;
        holds->id = q.mixer.listen(~0u, "", [](const Notice&) {});
        q.mixer.listen(~0u, "", [holds](const Notice&) {});
        holds.reset();
        CHECK(!there.expired());
        q.mixer.play2D("plain");
        run(q.mixer, 480);
        q.mixer.unlistenAll();
        CHECK(there.expired());
        const uint64_t queued = noticesQueued();
        run(q.mixer, 480);
        CHECK(noticesQueued() == queued);
    }
}

void testNobodyListens() {
    MusicDef m = song("song");
    m.markers = {{"m", 0.5f}};
    EventDef loop = event("loop", kQuarter), tick = event("tick", kTick);
    loop.loop = true;
    loop.volumeRandom = 0.3f;
    loop.markers = tick.markers = {{"m", 0.01f}};
    tick.repeatMax = 0.1f;
    const auto play = [&](bool listens) {
        Quiet q;
        q.mixer.setMusic({m});
        q.mixer.setEvents({loop, tick});
        size_t heard = 0;
        if (listens) q.mixer.listen(~0u, "", [&](const Notice&) { ++heard; });
        q.mixer.play2D("loop");
        q.mixer.play2D("tick");
        std::vector<float> left = renderLeft(q.mixer, 1.0);
        CHECK((heard > 0) == listens);
        return left;
    };
    const uint64_t queued = noticesQueued();
    const std::vector<float> plain = play(false);
    CHECK(noticesQueued() == queued && peakOf(plain, 0.0, 1.0) > 0.1f);
    CHECK(play(true) == plain && noticesQueued() > queued);
}

Envelope renderCallbacks() {
    writeFormat2Clips();
    EventFile file;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(readText(kCallbacks + ".events"), file, &messages) && messages.empty());
    resolveClips(file, format2Clip);
    Envelope out;
    {
        Quiet q;
        q.mixer.setEvents(file.events);
        std::vector<uint64_t> hits;
        q.mixer.listen(noticeBit(NoticeKind::Marker), "march", [&](const Notice& n) {
            if (n.marker != "hit") return;
            hits.push_back(n.frame);
            q.mixer.play2D("click");
        });
        out = renderScene(q.mixer, "scene_callbacks", 200, [&](int i) {
            if (i == 0) q.mixer.play2D("march");
        });
        CHECK(hits == std::vector<uint64_t>({14400, 33600, 52800, 72000, 91200}) && q.log.empty());
    }
    removeFormat2Clips();
    return out;
}

} // namespace

int updateNoticeGolden() {
    const std::string text = "# The scene of callbacks.events (NoticeTests.cpp). mkaudio_tests --update-golden writes it\n" + writeEnvelope(renderCallbacks());
    if (g_failed) return 1;
    std::ofstream(kCallbacks + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kCallbacks.c_str());
    return 0;
}

void noticeTests() {
    CHECK(writeWav(kSong, 2.0, 220.0) && writeWav(kSecond, 1.0, 440.0) && writeWav(kQuarter, 0.25, 440.0) && writeWav(kTick, 0.02, 880.0));
    testBeats();
    testMusicChanges();
    testStall();
    testMarkers();
    testEnds();
    testInside();
    testNobodyListens();
    checkRecorded(kCallbacks + ".golden", {renderCallbacks()});
    for (const std::string& file : {kSong, kSecond, kQuarter, kTick}) std::remove(file.c_str());
}
