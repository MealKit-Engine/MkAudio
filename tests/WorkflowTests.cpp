// What the tool needs while someone works on sounds: loop regions, mute and solo, the spectrum, clips that change on the disk, what a WAV says about
// itself, and files that belong together
#include "Format2Golden.h"

#include "mkaudio/Check.h"
#include "mkaudio/Clips.h"

#include <algorithm>
#include <fstream>

using namespace mkaudio;

namespace {

constexpr float kScale = 1.0f / 131072.0f; // of the clips whose samples hold their own number, exact in a float
const std::string kFlow = std::string(MKAUDIO_TESTS_DIR) + "/golden/workflow";

std::string clipFile(const std::string& name) { return "mkaudio_w_" + name + ".wav"; }

void put32(std::string& out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out += static_cast<char>(v >> (8 * i) & 0xFF);
}
std::string chunk(const char* id, const std::string& data) {
    std::string out = id;
    put32(out, static_cast<uint32_t>(data.size()));
    out += data;
    if (data.size() & 1) out += '\0';
    return out;
}
// 32-bit float mono. more: chunks after the samples
std::string wavBytes(const std::vector<float>& samples, uint32_t rate = 48000, const std::string& more = {}) {
    std::string format, data(samples.size() * 4, '\0');
    put32(format, 3u | 1u << 16);
    put32(format, rate);
    put32(format, rate * 4);
    put32(format, 4u | 32u << 16);
    if (!samples.empty()) std::memcpy(data.data(), samples.data(), data.size());
    return chunk("RIFF", "WAVE" + chunk("fmt ", format) + chunk("data", data) + more);
}
void writeBytes(const std::string& path, const std::string& bytes) {
    std::ofstream(path, std::ios::binary | std::ios::trunc).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
// Sample i holds (first + i + 1) * kScale: what is heard says where it is from
std::string counting(size_t frames, size_t first = 0) {
    std::vector<float> s(frames);
    for (size_t i = 0; i < frames; ++i) s[i] = static_cast<float>(first + i + 1) * kScale;
    return wavBytes(s);
}
std::string flat(size_t frames, float level) { return wavBytes(std::vector<float>(frames, level)); }

EventFile eventFile(const std::string& text) {
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\n" + text, f, &messages) && messages.empty());
    for (const ParseMessage& m : messages) std::printf("  line %u: %s\n", m.line, m.text.c_str());
    resolveClips(f, clipFile);
    return f;
}

std::vector<float> render(Mixer& m, size_t frames, size_t block = 480) {
    std::vector<float> left, out(block * 2);
    while (left.size() < frames) {
        m.update(static_cast<double>(block) / 48000.0);
        const uint64_t got = m.render(out.data(), block);
        for (uint64_t f = 0; f < got; ++f) left.push_back(out[f * 2]);
    }
    return left;
}
long numberOf(float sample) { return std::lround(sample / kScale) - 1; } // -1: silence

// Frame `n` after the start of a loop that begins at `from` and goes round between two frames of the file
long turned(size_t n, size_t from, size_t loopFrom, size_t loopTo) {
    const size_t at = from + n;
    return static_cast<long>(at < loopTo ? at : loopFrom + (at - loopFrom) % (loopTo - loopFrom));
}

// miniaudio reads up to this many frames of a clip ahead of what is heard. A sound that opens its clip again goes on that much later in the file,
// unless it has a timeline
constexpr size_t kAhead = 512;

constexpr size_t kFrom = 480, kLoopFrom = 1200, kLoopTo = 2880;
const char* const kRegion = "x.from 0.01\nx.loop true\nx.loopFrom 0.025\nx.loopTo 0.06\n";

// Every sample is there once, however the mixing is cut into blocks
void testLoopRegion() {
    for (const char* timeline : {"clip x count\n", "track a\nclip x count\nx.in a\n"}) {
        for (const size_t block : {size_t{137}, size_t{480}, size_t{1024}}) {
            Quiet q;
            q.mixer.setEvents(eventFile("event e\nspatial false\n" + std::string(timeline) + kRegion).events);
            q.mixer.play2D("e");
            const std::vector<float> s = render(q.mixer, 24000, block);
            size_t late = 0;
            while (late < s.size() && s[late] == 0.0f) ++late;
            CHECK(late < 8);
            size_t wrong = 0;
            for (size_t i = late; i < s.size(); ++i) wrong += numberOf(s[i]) != turned(i - late, kFrom, kLoopFrom, kLoopTo);
            CHECK(wrong == 0);
        }
    }
    // Unset points are the ends of what plays
    for (const auto& [lines, loopFrom, loopTo] : {std::tuple{"x.from 0.01\nx.loopTo 0.06\n", kFrom, kLoopTo}, std::tuple{"x.to 0.09\nx.loopFrom 0.025\n", kLoopFrom, size_t{4320}}}) {
        Quiet q;
        q.mixer.setEvents(eventFile("event e\nspatial false\nclip x count\nx.loop true\n" + std::string(lines)).events);
        q.mixer.play2D("e");
        const std::vector<float> s = render(q.mixer, 9600);
        const long top = static_cast<long>(loopTo) - 1;
        size_t seams = 0;
        for (size_t i = 1; i < s.size(); ++i) seams += numberOf(s[i - 1]) == top && numberOf(s[i]) == static_cast<long>(loopFrom);
        CHECK(seams >= 1 && *std::max_element(s.begin(), s.end()) == static_cast<float>(top + 1) * kScale);
    }
}

// Points that can't be used, or that a stream has: all of it loops
void testNoRegion() {
    const auto top = [](const std::string& lines, bool stream) {
        return [=](std::chrono::milliseconds wait) {
            Quiet q;
            std::vector<EventDef> defs = eventFile("event e\nspatial false\nclip x count\nx.loop true\n" + lines).events;
            defs[0].stream = stream;
            q.mixer.setEvents(defs);
            q.mixer.play2D("e");
            return renderLeft(q.mixer, 0.4, [](int) {}, wait);
        };
    };
    for (const char* lines : {"x.loopFrom 0.05\nx.loopTo 0.0506\n", "x.loopFrom 0.05\nx.loopTo 0.04\n", "x.loopTo 9\n", "x.from 0.02\nx.loopFrom 0.01\nx.loopTo 0.05\n"}) {
        const std::vector<float> s = top(lines, false)({});
        CHECK(numberOf(*std::max_element(s.begin(), s.end())) == 4799 && s.back() != 0.0f);
    }
    const std::vector<float> s = top(kRegion, true)(std::chrono::milliseconds(12));
    CHECK(numberOf(*std::max_element(s.begin(), s.end())) == 4799);
}

// The loop goes on where it would be: after it was virtual, after a seek past its end, and when its points are moved
void testRegionPlace() {
    for (const char* timeline : {"clip x count\n", "track a\nclip x count\nx.in a\n"}) {
        const std::string text = "event e\nspatial false\n" + std::string(timeline);
        Desc desc;
        desc.noDevice = true;
        desc.seed = 3;
        desc.maxVoices = 1;
        Mixer m;
        CHECK(m.init(desc));
        m.setEvents(eventFile(text + kRegion + "\nevent big\nspatial false\npriority 200\nloop true\nclips flat\n").events);
        const Handle h = m.play2D("e");
        std::vector<float> s = render(m, 4800);
        const Handle big = m.play2D("big");
        render(m, 9600);
        CHECK(m.stats().virtualVoices == 1);
        m.stop(big);
        s = render(m, 4800);
        const bool clock = std::string(timeline).find("track") == 0;
        size_t early = 0; // a seek comes after what was read already
        const auto near = [&](size_t i, size_t played, size_t from, size_t loopFrom, size_t loopTo) { // also across the seam
            const long is = numberOf(s[i]);
            for (size_t at = played - 8 - early; at <= played + (clock ? 0 : 2 * kAhead); ++at) // virtual, and other points: opened twice
                if (is == turned(at, from, loopFrom, loopTo)) return true;
            std::printf("  frame %zu: %ld, not %ld\n", i, is, turned(played, from, loopFrom, loopTo));
            return false;
        };
        CHECK(near(100, 14400 + 100, kFrom, kLoopFrom, kLoopTo) && near(4000, 14400 + 4000, kFrom, kLoopFrom, kLoopTo));
        m.seek(h, 0.2);
        s = render(m, 4800);
        early = clock ? 0 : kAhead;
        const size_t to = clock ? 9600 % 4320 : 9600; // a timeline ends with its clip and comes round there
        CHECK(near(100, to + 100, kFrom, kLoopFrom, kLoopTo) && near(4000, to + 4000, kFrom, kLoopFrom, kLoopTo));
        // Other points while it plays, after many rounds: from where it is
        render(m, 48000);
        const size_t at = to + 4800 + 48000;
        const long before = turned(at, kFrom, kLoopFrom, kLoopTo);
        m.setEvents(eventFile(text + "x.from 0.01\nx.loop true\nx.loopFrom 0.025\nx.loopTo 0.08\n").events);
        s = render(m, 4800);
        const auto from = static_cast<size_t>(before) - kFrom;
        CHECK(near(100, from + 100, kFrom, kLoopFrom, 3840) && near(4000, from + 4000, kFrom, kLoopFrom, 3840));
    }
}

// A round of the timeline that ends when a loop's file length does: only a loop that begins at its start joins the next round, another one is cut and fades
void testRegionCut() {
    for (const bool region : {false, true}) {
        Quiet q;
        q.mixer.setEvents(eventFile("event e\nspatial false\nloop true\nlength 0.12\ntrack a\nclip x flat\nx.in a\nx.loop true\nx.loopTo 0.06\n" + std::string(region ? "x.loopFrom 0.025\n" : "")).events);
        q.mixer.play2D("e");
        const std::vector<float> s = render(q.mixer, 9600);
        const float low = *std::min_element(s.begin() + 4800, s.begin() + 6720);
        CHECK(region ? low < 0.05f : low == 0.5f);
    }
}

void testRegionChecks() {
    EventFile f = eventFile("event good\nclip x count\nx.from 0.01\nx.to 0.09\nx.loop true\nx.loopFrom 0.02\nx.loopTo 0.09\n\n"
                            "event byEvent\nloop true\nclip x count\nx.loopFrom 0.02\n\n"
                            "event bad\ncontainer layer\nclip turned count\nturned.loop true\nturned.loopFrom 0.05\nturned.loopTo 0.04\nclip far count\nfar.loop true\nfar.loopTo 9\n"
                            "clip early count\nearly.from 0.02\nearly.loop true\nearly.loopFrom 0.01\nclip cut count\ncut.to 0.05\ncut.loop true\ncut.loopTo 0.06\n\n"
                            "event idle\nclip x count\nx.loopFrom 0.02\nclip s count\ns.part start\ns.loop true\ns.loopTo 0.05\n\n"
                            "event streamed\nstream true\nclip x count\nx.loop true\nx.loopFrom 0.02\n");
    f.events[0].hasColor = f.events[1].hasColor = true;
    f.events[0].color = 0xFFFFFF;
    f.events[1].color = 0x1000000;
    const std::vector<Problem> problems = checkEvents(f);
    const auto count = [&](Issue issue, bool error, const char* event) {
        return std::count_if(problems.begin(), problems.end(), [&](const Problem& p) { return p.issue == issue && p.error == error && p.name == event; });
    };
    CHECK(count(Issue::ClipLoopRegion, true, "bad") == 4 && count(Issue::ClipLoopIgnored, false, "idle") == 2 && count(Issue::ClipLoopIgnored, false, "streamed") == 1);
    CHECK(count(Issue::BadColor, false, "byEvent") == 1 && problems.size() == 8);
    if (problems.size() != 8)
        for (const Problem& p : problems) std::printf("  %s: %s %s\n", p.name.c_str(), issueText(p.issue), p.detail.c_str());
}

// ---------------------------------------------------------------- Mute and solo
const char* const kBuses = "mixbus guns\nparent sfx\n\nmixbus music\nduckBy guns\nduckVolume 0.5\nduckAttack 0\nduckRelease 0\n\n";

void testAudition() {
    const EventFile f = eventFile(std::string(kBuses) + "event step\nspatial false\nloop true\nvolume 0.2\nclips flat\n\nevent shot\nspatial false\nloop true\nvolume 0.4\nbus guns\nclips flat\n\n"
                                                        "event count\nspatial false\nclip x count\nx.loop true\nx.volume 0.5\nx.loopTo 0.06\n");
    Quiet q;
    q.mixer.setBuses(f.buses);
    q.mixer.setEvents(f.events);
    q.mixer.play2D("step"); // 0.1
    q.mixer.play2D("shot"); // 0.2
    const auto level = [&](const Audition& a) {
        q.mixer.setAudition(a);
        return static_cast<double>(render(q.mixer, 9600).back());
    };
    CHECK(closeTo(level({}), 0.3, 1e-4));
    CHECK(closeTo(level({.soloBuses = {"guns"}}), 0.2, 1e-4)); // not its parent's own sounds, and the parent stays open
    CHECK(closeTo(level({.soloBuses = {"sfx"}}), 0.3, 1e-4));
    CHECK(closeTo(level({.soloEvents = {"step"}}), 0.1, 1e-4));
    CHECK(closeTo(level({.soloEvents = {"step"}, .soloBuses = {"guns"}}), 0.3, 1e-4));
    CHECK(closeTo(level({.muteEvents = {"step"}}), 0.2, 1e-4));
    CHECK(level({.muteBuses = {"sfx"}, .soloBuses = {"guns"}}) == 0.0 && level({.muteEvents = {"shot"}, .soloEvents = {"shot"}}) == 0.0); // mute wins
    CHECK(level({.soloEvents = {"nobody"}}) == 0.0);
    q.mixer.playFile(clipFile("flat"), 0.5f, 0.0, true); // to hear that one file
    CHECK(closeTo(level({.soloEvents = {"nobody"}}), 0.25, 1e-4));
    q.mixer.stopAll();
    // Silent from its first sample
    q.mixer.setAudition({.muteEvents = {"step"}});
    render(q.mixer, 4800);
    q.mixer.play2D("step");
    CHECK(peakOf(render(q.mixer, 4800), 0.0, 1.0) == 0.0f);
    q.mixer.stopAll();
    // It comes back where it would be, and isn't cut or dropped meanwhile
    q.mixer.setAudition({});
    render(q.mixer, 9600);
    const Handle h = q.mixer.play2D("count");
    render(q.mixer, 4800);
    q.mixer.setAudition({.muteEvents = {"count"}});
    CHECK(render(q.mixer, 9600).back() == 0.0f && q.mixer.playing(h) && q.mixer.stats().realVoices == 1);
    q.mixer.setAudition({});
    const std::vector<float> s = render(q.mixer, 9600);
    CHECK(std::labs(numberOf(s[9000] * 2.0f) - turned(4800 + 9600 + 9000, 0, 0, kLoopTo)) <= 3);
}

// A mixer that starts again starts clean
void testAuditionEnds() {
    const EventFile f = eventFile("event e\nspatial false\nloop true\nclips flat\n");
    Quiet q;
    q.mixer.setAudition({.muteEvents = {"e"}, .soloBuses = {"music"}});
    Desc desc;
    desc.noDevice = true;
    CHECK(q.mixer.init(desc));
    q.mixer.setEvents(f.events);
    q.mixer.play2D("e");
    CHECK(render(q.mixer, 4800).back() == 0.5f);
}

void testAuditionElsewhere() { // music, voice chat, ducking
    const EventFile f = eventFile(std::string(kBuses) + "event shot\nspatial false\nloop true\nvolume 0.4\nbus guns\nclips flat\n\nmusic song\nstems flat\ncrossfade 0\n");
    for (const bool muted : {false, true}) {
        const std::vector<float> s = steady(0.2, [&](std::chrono::milliseconds wait) {
            Quiet q;
            q.mixer.setBuses(f.buses);
            q.mixer.setEvents(f.events);
            q.mixer.setMusic(f.music);
            if (muted) q.mixer.setAudition({.muteEvents = {"shot"}});
            q.mixer.playMusic("song");
            q.mixer.play2D("shot");
            return renderLeft(q.mixer, 0.5, [](int) {}, wait);
        });
        CHECK(closeTo(s.back(), muted ? 0.5 : 0.25 + 0.2, 1e-3)); // a silenced sound ducks nobody
    }
    Quiet q;
    q.mixer.setBuses(f.buses);
    q.mixer.setMusic(f.music);
    q.mixer.setAudition({.muteBuses = {"music"}});
    q.mixer.playMusic("song");
    CHECK(peakOf(renderLeft(q.mixer, 0.5, [](int) {}, std::chrono::milliseconds(3)), 0.0, 1.0) == 0.0f && q.mixer.music().track == "song");
    q.mixer.stopMusic(0.0f);
    render(q.mixer, 9600);
    q.mixer.setAudition({});
    const uint32_t chat = q.mixer.openStream("voice", 48000);
    const std::vector<float> talk(24000, 0.25f);
    q.mixer.pushStream(chat, talk.data(), 24000);
    CHECK(render(q.mixer, 4800).back() != 0.0f);
    q.mixer.setAudition({.muteBuses = {"voice"}});
    CHECK(render(q.mixer, 9600).back() == 0.0f);
    q.mixer.setAudition({});
    CHECK(render(q.mixer, 4800).back() != 0.0f);
}

std::vector<float> scene(const std::function<void(Mixer&)>& with) {
    const EventFile f = eventFile(std::string(kBuses) + "event step\nspatial false\nvolumeRandom 0.3\npitchRandom 0.2\nrepeatMax 0.1\nvolume 0.7\nclips tone\n\n"
                                                        "event count\nspatial false\nbus guns\nclip x tone\nx.loop true\nx.volume 0.3\nx.loopFrom 0.02\nx.loopTo 0.3\n");
    Quiet q;
    q.mixer.setBuses(f.buses);
    q.mixer.setEvents(f.events);
    with(q.mixer);
    q.mixer.play2D("step");
    q.mixer.play2D("count");
    return render(q.mixer, 48000);
}

void testOffIsTheSame() {
    const std::vector<float> plain = scene([](Mixer&) {});
    CHECK(peakOf(plain, 0.0, 1.0) > 0.1f);
    CHECK(plain == scene([](Mixer& m) { m.setAudition({}); }));
    CHECK(plain == scene([](Mixer& m) {
              m.setAudition({.muteEvents = {"step"}});
              m.setAudition({});
          }));
    CHECK(plain == scene([](Mixer& m) { m.setSpectrum("sfx"); }));
    CHECK(plain == scene([](Mixer& m) {
              m.setSpectrum("master");
              m.setSpectrum({});
          }));
}

// ---------------------------------------------------------------- Spectrum
void testSpectrum() {
    std::vector<float> sine(48000);
    for (size_t i = 0; i < sine.size(); ++i) sine[i] = static_cast<float>(std::sin(static_cast<double>(i) * 1000.0 * 6.283185307179586 / 48000.0) * 0.5);
    writeBytes(clipFile("sine"), wavBytes(sine));
    Quiet q;
    q.mixer.setEvents(eventFile("event e\nspatial false\nloop true\nclips sine\n").events);
    std::vector<float> db;
    CHECK(!q.mixer.spectrum(30, db));
    q.mixer.setSpectrum("nobody");
    CHECK(!q.mixer.spectrum(30, db));
    q.mixer.setSpectrum("sfx");
    q.mixer.play2D("e");
    render(q.mixer, 1024);
    CHECK(!q.mixer.spectrum(30, db) && db.empty()); // not enough yet
    render(q.mixer, 9600);
    for (const uint32_t bands : {1u, 10u, 30u, 60u, 200u, 1000u}) {
        CHECK(q.mixer.spectrum(bands, db) && db.size() == bands);
        const auto at = [&](double hz) { return static_cast<double>(db[static_cast<size_t>(std::log(hz / 20.0) / std::log(1000.0) * bands)]); };
        CHECK(closeTo(at(1000.0), -6.0, 1.5) && std::labs(static_cast<long>(std::max_element(db.begin(), db.end()) - db.begin()) - static_cast<long>(std::log(50.0) / std::log(1000.0) * bands)) <= (bands > 100 ? 2 : 0));
        if (bands >= 10) CHECK(at(250.0) < -50.0 && at(4000.0) < -50.0);
        CHECK(std::all_of(db.begin(), db.end(), [](float v) { return v >= -120.0f && v < 1.0f; }));
    }
    CHECK(!q.mixer.spectrum(0, db));
    q.mixer.setSpectrum("ui"); // the other bus: nothing of the last one
    CHECK(!q.mixer.spectrum(30, db));
    render(q.mixer, 9600);
    CHECK(q.mixer.spectrum(30, db) && *std::max_element(db.begin(), db.end()) == -120.0f);
    q.mixer.setSpectrum({});
    CHECK(!q.mixer.spectrum(30, db));
    q.mixer.setSpectrum("master");
    render(q.mixer, 9600);
    CHECK(q.mixer.spectrum(30, db) && *std::max_element(db.begin(), db.end()) > -8.0f);
    q.mixer.shutdown();
    CHECK(!q.mixer.spectrum(30, db));
    std::remove(clipFile("sine").c_str());
}

// ---------------------------------------------------------------- A clip that changed on the disk
constexpr size_t kLong = 48000, kNew = 60000; // frames of the clip, and what its new samples begin to count at

void testReload() {
    const std::string file = clipFile("change");
    const std::vector<std::string> kinds = {"clips change\nloop true\n", "clips change\n", "clip x change\nx.loop true\nx.loopFrom 0.1\nx.loopTo 0.8\n", "clip x change\n",
                                            "loop true\ntrack a\nclip x change\nx.in a\n", "track a\nclip x change\nx.in a\nclip y flat\ny.in a\ny.at 0.9\n"};
    for (const std::string& kind : kinds) {
        writeBytes(file, counting(kLong));
        Quiet q;
        q.mixer.setEvents(eventFile("event e\nspatial false\n" + kind).events);
        const Handle h = q.mixer.play2D("e");
        std::vector<float> s = render(q.mixer, 9600);
        const uint64_t bytes = q.mixer.stats().clipBytes;
        const auto near = [&](size_t i, long number) {
            const long is = numberOf(s[i]) - number; // a plain loop begins an update late in its file, as it always did
            if (is >= -8 && is <= (kind.find("track") != std::string::npos ? 0 : static_cast<long>(480 + kAhead))) return true;
            std::printf("  %s  frame %zu: %ld, not %ld\n", kind.c_str(), i, numberOf(s[i]), number);
            return false;
        };
        CHECK(near(9000, 9000));
        // Not a sound, or not all of it yet: the old one goes on
        const std::string whole = counting(kLong, kNew);
        for (const std::string& bad : {std::string(), std::string("not a sound"), whole.substr(0, 44), whole.substr(0, whole.size() / 2), whole.substr(0, whole.size() - 400)}) {
            writeBytes(file, bad);
            CHECK(!q.mixer.reloadClip(file));
        }
        std::remove(file.c_str());
        CHECK(!q.mixer.reloadClip(file) && !q.mixer.reloadClip({}) && !q.mixer.reloadClip("nobody.wav"));
        s = render(q.mixer, 4800);
        CHECK(near(100, 9700) && near(4700, 14300));
        writeBytes(file, whole);
        CHECK(q.mixer.reloadClip(file));
        writeBytes(file, "gone again"); // what it read is what plays
        s = render(q.mixer, 4800);
        CHECK(near(100, static_cast<long>(kNew) + 14500) && near(4700, static_cast<long>(kNew) + 19100) && q.mixer.playing(h) && q.mixer.stats().clipBytes == bytes);
        // A shorter one: a loop goes round, another ends
        writeBytes(file, counting(4800, kNew));
        CHECK(q.mixer.reloadClip(file));
        s = render(q.mixer, 9600);
        const bool loops = kind.find("loop true") != std::string::npos, later = kind.find("clip y") != std::string::npos;
        CHECK((peakOf(s, 0.01, 1.0) > 0.0f) == loops && q.mixer.playing(h) == (loops || later) && q.mixer.stats().clipBytes < bytes);
        q.mixer.play2D("e");
        render(q.mixer, 9600);
    }
    std::remove(file.c_str());
}

void testReloadElsewhere() {
    const std::string file = clipFile("change");
    { // one that was broken from the start, one that nobody plays, and one a test sound plays
        writeBytes(file, "nothing");
        Quiet q;
        q.mixer.setEvents(eventFile("event e\nspatial false\nclips change\n").events);
        writeBytes(file, counting(kLong));
        CHECK(q.mixer.reloadClip(file) && q.mixer.stats().clipBytes == 0);
        q.mixer.play2D("e");
        CHECK(numberOf(render(q.mixer, 9600)[9000]) > 8900 && q.mixer.stats().clipBytes == kLong * 4);
        q.mixer.stopAll();
        const Handle h = q.mixer.playFile(file);
        render(q.mixer, 4800);
        CHECK(q.mixer.playing(h) && q.mixer.reloadClip(file) && !q.mixer.playing(h));
        CHECK(q.mixer.reloadClip(clipFile("flat")));
    }
    { // paused, and in its delay
        writeBytes(file, counting(kLong));
        Quiet q;
        q.mixer.setEvents(eventFile("event e\nspatial false\nclips change\n\nevent late\nspatial false\ndelay 0.1\nclips change\n").events);
        const Handle h = q.mixer.play2D("e");
        render(q.mixer, 9600);
        q.mixer.pause(h, true);
        render(q.mixer, 4800);
        writeBytes(file, counting(kLong, kNew));
        CHECK(q.mixer.reloadClip(file) && q.mixer.playing(h) && render(q.mixer, 4800).back() == 0.0f);
        q.mixer.pause(h, false);
        CHECK(std::labs(numberOf(render(q.mixer, 4800)[1000]) - static_cast<long>(kNew + 9600 + 1000)) <= static_cast<long>(kAhead));
        q.mixer.stopAll();
        render(q.mixer, 4800);
        q.mixer.play2D("late");
        render(q.mixer, 2400);
        CHECK(q.mixer.reloadClip(file));
        const std::vector<float> s = render(q.mixer, 4800);
        CHECK(s[2300] == 0.0f && std::labs(numberOf(s[3400]) - static_cast<long>(kNew + 1000)) <= 8);
    }
    // Streams and music go on at their place too, music without a gap
    for (const bool music : {false, true}) {
        const auto play = [&](std::chrono::milliseconds wait) {
            writeBytes(file, counting(kLong));
            Quiet q;
            const EventFile f = eventFile("event e\nspatial false\nloop true\nstream true\nclips change\n\nmusic m\nstems change\ncrossfade 0\n");
            q.mixer.setEvents(f.events);
            q.mixer.setMusic(f.music);
            if (music) q.mixer.playMusic("m");
            else q.mixer.play2D("e");
            std::vector<float> all = renderLeft(q.mixer, 0.3, [](int) {}, wait);
            writeBytes(file, counting(kLong, kNew));
            CHECK(q.mixer.reloadClip(file));
            const std::vector<float> rest = renderLeft(q.mixer, 0.3, [](int) {}, wait);
            all.insert(all.end(), rest.begin(), rest.end());
            return all;
        };
        const std::vector<float> s = music ? steady(0.2, play) : play(std::chrono::milliseconds(12)); // a stream that opens is silent for an update
        size_t start = 0;
        while (start < s.size() && s[start] == 0.0f) ++start;
        const long begun = static_cast<long>(start);
        const long before = numberOf(s[14000]) - 14000, after = numberOf(s[26000]) - static_cast<long>(kNew) - 26000;
        CHECK(before >= -begun && before <= 800 && after >= before - (music ? 3 : 803) && after <= before + (music ? 3 : static_cast<long>(kAhead)));
        if (music) { // from one to the other at once
            size_t zeros = 0;
            for (size_t i = start; i < s.size(); ++i) zeros += s[i] == 0.0f;
            CHECK(zeros <= 4);
        }
    }
    // Through Desc::readFile
    std::string bytes = counting(kLong);
    int reads = 0;
    Desc desc;
    desc.noDevice = true;
    desc.readFile = [&](const std::string&, std::vector<uint8_t>& out) {
        out.assign(bytes.begin(), bytes.end());
        ++reads;
        return true;
    };
    Mixer m;
    CHECK(m.init(desc));
    m.setEvents(eventFile("event e\nspatial false\nclips change\n").events);
    m.play2D("e");
    render(m, 9600);
    bytes = counting(kLong, kNew);
    reads = 0;
    CHECK(m.reloadClip(file) && reads == 1); // what was checked is what plays, also if the file changes again meanwhile
    CHECK(std::labs(numberOf(render(m, 4800)[1000]) - static_cast<long>(kNew + 9600 + 1000)) <= static_cast<long>(kAhead));
    std::remove(file.c_str());
}

// ---------------------------------------------------------------- Files that streams have in memory
std::string bytesOf(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
std::string toneOgg() { return bytesOf(std::string(MKAUDIO_TESTS_DIR) + "/tone.ogg"); } // 1 s of 440 Hz, three pages

// Music and a streamed event go on with the bytes they opened while an editor writes over the file, over many loop seams
void testStreamFromMemory() {
    const std::string ogg = toneOgg();
    CHECK(ogg.size() > 4000);
    std::string other = flat(48000, 0.25f);
    for (const std::string& name : {std::string("mkaudio_w_live.ogg"), clipFile("live")}) {
        const std::string first = name.ends_with(".ogg") ? ogg : flat(48000, 0.5f);
        EventFile f = eventFile("event e\nspatial false\nloop true\nstream true\nclips live\n\nmusic m\nstems live\ncrossfade 0\n");
        resolveClips(f, [&](const std::string&) { return name; });
        const auto run = [&](bool whole, int wait) { // whole: with reloadClip. false: a stream ran dry, this machine needs longer waits
            bool flows = true;
            writeBytes(name, first);
            Desc desc;
            desc.noDevice = true;
            desc.streamFromMemory = true;
            Mixer m;
            CHECK(m.init(desc));
            m.setEvents(f.events);
            m.setMusic(f.music);
            const auto play = [&](double seconds) { return renderLeft(m, seconds, [](int) {}, std::chrono::milliseconds(wait)); };
            CHECK(m.stats().streamBytes == 0);
            const Handle h = m.play2D("e");
            m.play2D("e");
            m.playMusic("m");
            flows = peakOf(play(0.5), 0.2, 0.5) > 0.1f;
            CHECK(m.stats().streamBytes == first.size()); // one for all three
            for (const size_t part : {size_t{0}, first.size() / 3, first.size() / 2}) {
                writeBytes(name, first.substr(0, part));
                if (whole) CHECK(!m.reloadClip(name));
                const std::vector<float> s = play(1.3);
                for (double at = 0.0; at < 1.25; at += 0.05) flows = flows && peakOf(s, at, at + 0.05) > 0.1f;
            }
            writeBytes(name, other);
            if (whole) {
                CHECK(m.reloadClip(name));
                m.play2D("e"); // shares the new one
                play(0.5);
                CHECK(m.stats().streamBytes == other.size());
                flows = flows && closeTo(play(0.3).back(), 4 * 0.25, 1e-3);
            } else { // without a reload the old sounds keep the old one and a new one gets what is there
                m.play2D("e");
                play(0.3);
                CHECK(m.stats().streamBytes == first.size() + other.size());
            }
            CHECK(m.playing(h));
            m.stopAll();
            m.stopMusic(0.0f);
            play(0.3);
            CHECK(m.stats().streamBytes == 0); // gone with the last one
            return flows;
        };
        for (const bool whole : {true, false}) CHECK(run(whole, 2) || run(whole, 12) || run(whole, 50));
        std::remove(name.c_str());
    }
}

// An OGG that ends anywhere either plays or is refused. One that passed the check and failed to open left miniaudio writing to freed memory (ASan sees it)
void testCutOgg() {
    const std::string ogg = toneOgg(), file = "mkaudio_w_cut.ogg";
    EventFile f = eventFile("event e\nspatial false\nstream true\nclips cut\n\nmusic m\nstems cut\ncrossfade 0\n");
    resolveClips(f, [&](const std::string&) { return file; });
    for (const int way : {0, 1, 2}) { // from the disk, from memory, through readFile
        std::string bytes;
        Desc desc;
        desc.noDevice = true;
        desc.streamFromMemory = way == 1;
        if (way == 2)
            desc.readFile = [&](const std::string&, std::vector<uint8_t>& out) {
                out.assign(bytes.begin(), bytes.end());
                return true;
            };
        Mixer m;
        CHECK(m.init(desc));
        m.setEvents(f.events);
        m.setMusic(f.music);
        size_t plays = 0;
        std::vector<size_t> cuts;
        for (size_t n = 0; n < ogg.size(); n += 61) cuts.push_back(n);
        const size_t last = ogg.rfind("OggS"); // the headers end here, and miniaudio's ways to open a file differ on what ends just before
        for (int again = 0; again < 3; ++again)
            for (size_t n = last - 80; n < last + 5; n += 2) cuts.push_back(n);
        cuts.push_back(ogg.size());
        for (const size_t n : cuts) {
            bytes = ogg.substr(0, n);
            if (way < 2) writeBytes(file, bytes);
            m.play2D("e");
            m.playMusic("m");
            m.update(0.01);
            plays += m.stats().realVoices > 0;
            m.stopAll();
            m.stopMusic(0.0f);
            m.update(0.01);
        }
        CHECK(plays > 0 && plays < cuts.size());
    }
    std::remove(file.c_str());
}

// The option changes nothing that is heard
void testSameFromMemory() {
    CHECK(writeWav(clipFile("same"), 0.45, 440.0)); // not 0.4: music that short has had gaps since 0.7, miniaudio's pages end with it
    const EventFile f = eventFile("event e\nspatial false\nloop true\nstream true\nclips same\n\nevent x\nspatial false\nstream true\nclip a same\na.from 0.1\na.to 0.3\na.loop true\n\n"
                                  "music m\nstems same\ncrossfade 0\n");
    const auto sound = [&](bool memory, int wait) {
        Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.streamFromMemory = memory;
        Mixer m;
        CHECK(m.init(desc));
        m.setEvents(f.events);
        m.setMusic(f.music);
        m.playMusic("m");
        m.play2D("e");
        m.play2D("x");
        const std::vector<float> s = renderLeft(m, 1.0, [](int) {}, std::chrono::milliseconds(wait));
        CHECK((m.stats().streamBytes > 0) == memory && peakOf(s, 0.0, 1.0) > 0.1f);
        return s;
    };
    const auto same = [&](int wait) { return sound(false, wait) == sound(true, wait); }; // on a busy machine a stream may run dry in one of them
    CHECK(same(3) || same(12) || same(50));
    std::remove(clipFile("same").c_str());
}

// What of a file has to be there before reloadClip takes it
void testWholeFiles() {
    const std::string ogg = toneOgg(), file = "mkaudio_w_whole.ogg";
    Quiet q;
    const auto takes = [&](const std::string& bytes) {
        writeBytes(file, bytes);
        return q.mixer.reloadClip(file);
    };
    CHECK(takes(ogg)); // though nothing uses it
    size_t taken = 0;
    for (size_t n = 0; n < ogg.size(); n += 13) taken += takes(ogg.substr(0, n));
    CHECK(taken == 0 && !takes(ogg.substr(0, ogg.size() - 1)));
    CHECK(takes(ogg + "TAG and more") && takes(ogg + std::string(500, '\0')) && takes(ogg + ogg));
    CHECK(!takes(ogg + "Og") && !takes(ogg + ogg.substr(0, 40)) && !takes(ogg + ogg.substr(0, ogg.size() - 100)));
    std::string open = ogg; // all of it, but the last page doesn't say that it is the last
    const size_t last = open.rfind("OggS");
    CHECK(open[last + 5] == 4);
    open[last + 5] = 0;
    CHECK(!takes(open));
    // A WAV that went through a pipe says all ones for its size. 0: its writer comes back for it
    std::string wav = flat(4800, 0.5f);
    const size_t size = wav.find("data") + 4;
    wav.replace(4, 4, 4, '\xFF').replace(size, 4, 4, '\xFF');
    CHECK(takes(wav) && takes(wav.substr(0, wav.size() - 3)));
    CHECK(!takes(wav.substr(0, size + 4)));
    CHECK(!takes(wav.replace(size, 4, 4, '\0')));
    std::remove(file.c_str());
}

// ---------------------------------------------------------------- Marks in a WAV
void testWavMarks() {
    std::string cue, labels = "adtl", smpl(28, '\0');
    put32(cue, 4);
    const uint32_t cues[4][2] = {{7, 24000}, {2, 480}, {3, 9600}, {9, 12000}}; // id, frame: not in order
    for (const auto& c : cues) {
        put32(cue, c[0]);
        put32(cue, 0);
        cue += "data";
        put32(cue, 0);
        put32(cue, 0);
        put32(cue, c[1]);
    }
    const auto label = [&](uint32_t id, const std::string& text) {
        std::string data;
        put32(data, id);
        labels += chunk("labl", data + text + '\0');
    };
    label(7, "big hit!");
    label(2, "v1.2");
    label(9, "big hit!");
    put32(smpl, 2);
    put32(smpl, 0);
    for (const uint32_t type : {1u, 0u}) // there and back first: not that one
        for (const uint32_t v : {0u, type, 4800u + type, 9599u, 0u, 0u}) put32(smpl, v);
    const std::vector<float> silence(100, 0.0f);
    const std::string file = wavBytes(silence, 48000, chunk("cue ", cue) + chunk("LIST", labels) + chunk("smpl", smpl));
    const auto read = [](const std::string& bytes, WavMarks& out) { return readWavMarks(std::vector<uint8_t>(bytes.begin(), bytes.end()), out); };
    WavMarks m;
    CHECK(read(file, m) && m.marks.size() == 4 && m.loop && m.loopFrom == 0.1 && m.loopTo == 0.2); // the last sample is played
    if (m.marks.size() == 4) {
        CHECK(m.marks[0].name == "v1_2" && m.marks[0].at == 0.01 && m.marks[1].name == "marker_1" && m.marks[1].at == 0.2);
        CHECK(m.marks[2].name == "big_hit" && m.marks[2].at == 0.25 && m.marks[3].name == "big_hit_2" && m.marks[3].at == 0.5);
    }
    // Cut off anywhere, and with any byte turned over: no reading outside (the vector is as long as the bytes, for ASan)
    size_t good = 0;
    for (size_t n = 0; n < file.size(); ++n) good += read(file.substr(0, n), m);
    CHECK(good > 0 && good < file.size() - 400);
    for (size_t i = 0; i < file.size(); ++i) {
        std::string bad = file;
        for (const char with : {'\xFF', '\0', '\x7F'}) {
            bad[i] = with;
            read(bad, m);
            for (const WavMarks::Mark& mark : m.marks) CHECK(validId(mark.name) && std::isfinite(mark.at));
        }
    }
    // From a pipe: the chunks before the samples count
    std::string piped = wavBytes(silence);
    const size_t data = piped.find("data");
    piped.replace(data + 4, 4, 4, '\xFF');
    CHECK(!read(piped, m) && read(piped.insert(data, chunk("cue ", cue) + chunk("LIST", labels)), m) && m.marks.size() == 4 && !m.loop);
    // Long labels: 64 characters, no half ones
    const auto named = [&](size_t count, const std::string& text) {
        std::string all;
        put32(all, static_cast<uint32_t>(count));
        for (uint32_t i = 0; i < count; ++i)
            for (const uint32_t v : {1u, 0u, 0u, 0u, 0u, i}) put32(all, v);
        std::string id;
        put32(id, 1);
        return wavBytes(silence, 48000, chunk("cue ", all) + chunk("LIST", "adtl" + chunk("labl", id + text)));
    };
    CHECK(read(named(1, std::string(64, 'a')), m) && m.marks[0].name == std::string(64, 'a') && read(named(1, std::string(65, 'a')), m) && m.marks[0].name == std::string(64, 'a'));
    std::string korean;
    for (int i = 0; i < 70; ++i) korean += "\xEB\xB0\x9C";
    CHECK(read(named(1, "x" + korean), m) && read(named(1, korean), m) && validId(m.marks[0].name));
    const auto begin = std::chrono::steady_clock::now();
    CHECK(read(named(1024, std::string(1000000, 'a')), m) && m.marks.size() == 1024 && m.marks[1023].name == std::string(64, 'a') + "_1024");
    CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(1)); // a few ms; it took 22 s
    CHECK(!read(wavBytes(silence), m) && !read("", m) && !read("OggS", m) && m.marks.empty() && !m.loop);
}

void testGroups() {
    const auto is = [](const std::vector<std::string>& files, const std::vector<ClipGroup>& want) {
        const std::vector<ClipGroup> got = groupClips(files);
        const bool same = std::equal(got.begin(), got.end(), want.begin(), want.end(), [](const ClipGroup& a, const ClipGroup& b) { return a.name == b.name && a.files == b.files; });
        if (!same)
            for (const ClipGroup& g : got) std::printf("  %s: %zu, first %s\n", g.name.c_str(), g.files.size(), g.files[0].c_str());
        return same;
    };
    CHECK(is({"s/hit_1.wav", "s/hit_2.wav", "s/hit_3.wav", "s/hit_4.wav", "s/hit_5.wav"}, {{"hit", {"s/hit_1.wav", "s/hit_2.wav", "s/hit_3.wav", "s/hit_4.wav", "s/hit_5.wav"}}}));
    CHECK(is({"hit_10.wav", "Hit 1.wav", "hit_2.wav", "hit-003.ogg", "boom.wav"}, {{"hit", {"hit_2.wav", "hit-003.ogg", "hit_10.wav"}}, {"Hit_1", {"Hit 1.wav"}}, {"boom", {"boom.wav"}}}));
    CHECK(is({"01.wav", "02.wav"}, {{"01", {"01.wav"}}, {"02", {"02.wav"}}}));
    CHECK(is({"a/step1.wav", "b/step1.wav", "a/step2.wav", "b\\step.wav"}, {{"step", {"a/step1.wav", "a/step2.wav"}}, {"step_2", {"b\\step.wav", "b/step1.wav"}}}) ||
          is({"a/step1.wav", "b/step1.wav", "a/step2.wav", "b\\step.wav"}, {{"step", {"a/step1.wav", "a/step2.wav"}}, {"step_2", {"b/step1.wav", "b\\step.wav"}}}));
    CHECK(is({"big hit (loud).wav", "\xEB\xB0\x9C.wav", "x/_7.wav"}, {{"big_hit_loud", {"big hit (loud).wav"}}, {"bal", {"\xEB\xB0\x9C.wav"}}, {"_7", {"x/_7.wav"}}}));
    // Names are ASCII. Korean "balsori" (footstep) and "mun" (door), in whole syllables or as single letters (macOS); numbered files are one sound
    CHECK(is({"\xEB\xB0\x9C\xEC\x86\x8C\xEB\xA6\xAC_1.wav", "\xEB\xB0\x9C\xEC\x86\x8C\xEB\xA6\xAC_2.wav", "door_\xEB\xAC\xB8.wav"},
             {{"balsori", {"\xEB\xB0\x9C\xEC\x86\x8C\xEB\xA6\xAC_1.wav", "\xEB\xB0\x9C\xEC\x86\x8C\xEB\xA6\xAC_2.wav"}}, {"door_mun", {"door_\xEB\xAC\xB8.wav"}}}));
    CHECK(is({"\xE1\x84\x86\xE1\x85\xAE\xE1\x86\xAB.wav", "(!).wav"}, {{"mun", {"\xE1\x84\x86\xE1\x85\xAE\xE1\x86\xAB.wav"}}, {"sound", {"(!).wav"}}}));
    // Other writing: a name of its own for each, a valid one
    const std::vector<ClipGroup> other = groupClips({"\xE9\x9F\xB3.wav", "\xE6\x89\x89.wav"});
    CHECK(other.size() == 2 && other[0].name != other[1].name);
    for (const ClipGroup& g : other) CHECK(g.name.rfind("sound_", 0) == 0 && validName(g.name));
    CHECK(groupClips({}).empty());
}

void testGolden() {
    writeFormat2Clips();
    std::vector<Envelope> now;
    renderFormat2(readText(kFlow + ".events"), &now);
    const std::string recorded = readText(kFlow + ".golden");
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
    CHECK(n == now.size() && n == 2);
    removeFormat2Clips();
}

} // namespace

int updateWorkflowGolden() {
    writeFormat2Clips();
    const std::string text = "# The sound of every event of workflow.events. mkaudio_tests --update-golden writes it\n" + renderFormat2(readText(kFlow + ".events"));
    removeFormat2Clips();
    if (g_failed) return 1;
    std::ofstream(kFlow + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kFlow.c_str());
    return 0;
}

void workflowTests() {
    writeBytes(clipFile("count"), counting(4800));
    writeBytes(clipFile("flat"), flat(24000, 0.5f));
    CHECK(writeWav(clipFile("tone"), 0.4, 440.0));
    testLoopRegion();
    testNoRegion();
    testRegionPlace();
    testRegionCut();
    testRegionChecks();
    testAudition();
    testAuditionEnds();
    testAuditionElsewhere();
    testOffIsTheSame();
    testSpectrum();
    testReload();
    testReloadElsewhere();
    testStreamFromMemory();
    testCutOgg();
    testSameFromMemory();
    testWholeFiles();
    testWavMarks();
    testGroups();
    testGolden();
    for (const char* name : {"count", "flat", "tone"}) std::remove(clipFile(name).c_str());
}
