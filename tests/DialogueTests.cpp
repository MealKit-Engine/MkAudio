// Dialogue: which line is said, languages, later subtitles, the mouth (MixerDialogue.cpp, CheckDialogue.cpp)
#include "Format2Golden.h"
#include "TestKit.h"

#include "mkaudio/Check.h"

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

const std::string kGolden = std::string(MKAUDIO_TESTS_DIR) + "/golden/dialogue";
const std::string kLong = "mkaudio_d_long.wav", kEn = "mkaudio_d_en.wav", kKo = "mkaudio_d_ko.wav", kTalk = "mkaudio_d_talk.wav";

struct Stage { // files say their language
    Mixer mixer;
    int asked = 0;
    Stage() {
        Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.languageOf = [this](const std::string& file) {
            ++asked;
            return file == kEn ? std::string("en") : file == kKo ? std::string("ko") : std::string();
        };
        CHECK(mixer.init(desc));
        mixer.setListener({}, {0.0f, 0.0f, 1.0f});
    }
    std::string shown() const { return mixer.subtitles().empty() ? std::string() : mixer.subtitles()[0].key; }
    float left() const { return mixer.subtitles().empty() ? 0.0f : mixer.subtitles()[0].secondsLeft; }
};

EventDef line(const char* name, std::vector<ConditionDef> conditions = {}, const char* speaker = "") {
    EventDef e = event(name, kLong);
    e.dialogue = "greet";
    e.speaker = speaker;
    e.conditions = std::move(conditions);
    return e;
}

// The line that say picks, which is waiting then
std::string said(Mixer& m, std::initializer_list<Param> params = {}) {
    m.stopLines(0.0f);
    m.say2D("greet", params);
    std::vector<LineInfo> lines;
    m.lines(lines);
    CHECK(lines.size() < 2 && (lines.empty() || lines[0].dialogue == "greet"));
    return lines.empty() ? std::string() : lines[0].event;
}

// ---------------------------------------------------------------- Which line
void testPick() {
    Stage s;
    Mixer& m = s.mixer;
    const ConditionDef hurt{"health", Compare::Less, "0.3"}, fight{"mood", Compare::Equal, "fight"};
    m.setEvents({line("any"), line("hurt", {hurt}), line("both", {hurt, fight})});
    CHECK(said(m, {{"health", 0.2f}, stateParam("mood", "fight")}) == "both");
    CHECK(said(m, {{"health", 0.2f}, stateParam("mood", "calm")}) == "hurt" && said(m, {{"health", 0.2f}}) == "hurt");
    CHECK(said(m, {{"health", 0.3f}}) == "any" && said(m) == "any");
    m.setEvents({line("hurt", {hurt}), line("other", {{"mood", Compare::NotEqual, "fight"}})});
    CHECK(said(m).empty() && culls(m, "greet", "no line fits") == 1); // a value nobody gave isn't another one either
    CHECK(said(m, {stateParam("mood", "calm")}) == "other" && said(m, {stateParam("mood", "fight")}).empty());

    // Values: what say was given, the event's own default, the global one
    EventDef states = line("states", {{"mood", Compare::GreaterEqual, "wary"}});
    ParamDef mood;
    mood.name = "mood";
    mood.max = 2.0f;
    mood.states = {{"calm", 0.0f}, {"wary", 1.0f}, {"fight", 2.0f}};
    states.params = {mood};
    m.setEvents({states});
    CHECK(said(m, {stateParam("mood", "fight")}) == "states" && said(m, {stateParam("mood", "calm")}).empty() && said(m, {{"mood", 1.0f}}) == "states" && said(m).empty());
    m.setGlobalParam("mood", 2.0f);
    CHECK(said(m).empty()); // its own default is there
    states.params[0].initial = 1.0f;
    states.params[0].hasInitial = true;
    m.setEvents({states});
    CHECK(said(m) == "states");
    m.setEvents({line("loud", {{"level", Compare::Greater, "0.5"}}), line("named", {{"place", Compare::Equal, "cave"}, {"level", Compare::LessEqual, "0.5"}})});
    m.setGlobalParam("level", 0.6f);
    m.setGlobalParam("place", "cave");
    CHECK(said(m) == "loud" && said(m, {{"level", 0.5f}}) == "named" && said(m, {{"level", 0.5f}, stateParam("place", "town")}).empty());

    // Who speaks
    m.setEvents({line("guard", {}, "guard"), line("smith", {}, "smith"), line("anyone")});
    CHECK(said(m, {stateParam("speaker", "guard")}) == "guard" && said(m, {stateParam("speaker", "smith")}) == "smith" && said(m, {stateParam("speaker", "cook")}) == "anyone");
    std::vector<LineInfo> lines;
    m.lines(lines);
    CHECK(lines.size() == 1 && lines[0].speaker == "cook");
    const std::string someone = said(m); // nobody in particular: one of those with the most conditions
    CHECK(someone == "guard" || someone == "smith");
    m.stopLines();
    m.say2D("greet", {stateParam("speaker", "guard")});
    m.say2D("greet", {stateParam("speaker", "guard")}); // waits only once
    m.say2D("greet", {stateParam("speaker", "smith")});
    m.lines(lines);
    CHECK(lines.size() == 2);

    // An event of that name goes first, and a line can be asked for by its own
    EventDef clash = event("greet", kLong);
    m.setEvents({line("any"), clash});
    m.stopLines();
    m.say2D("greet");
    m.lines(lines);
    CHECK(lines.size() == 1 && lines[0].event == "greet" && lines[0].dialogue.empty());
    m.setEvents({line("hurt", {hurt})});
    m.stopLines();
    m.say2D("hurt");
    m.say2D("nothing");
    m.lines(lines);
    CHECK(lines.size() == 1 && lines[0].event == "hurt" && culls(m, "nothing", "missing event") == 1);
}

void testDeck() {
    const std::vector<EventDef> six = {line("a"), line("b"), line("c"), line("d"), line("e"), line("f")};
    const auto deal = [&](int count) {
        Stage s;
        s.mixer.setEvents(six);
        std::vector<std::string> out;
        for (int i = 0; i < count; ++i) out.push_back(said(s.mixer));
        return out;
    };
    const std::vector<std::string> all = deal(60);
    std::map<std::string, int> times;
    for (const std::string& e : all) ++times[e];
    CHECK(times.size() == 6 && std::all_of(times.begin(), times.end(), [](const auto& t) { return t.second == 10; }));
    bool twice = false;
    for (size_t i = 0; i < all.size(); ++i) {
        if (i > 0) twice = twice || all[i] == all[i - 1];
        for (size_t k = i - i % 6; k < i; ++k) twice = twice || all[k] == all[i];
    }
    CHECK(!twice && deal(60) == all);
    // Lines that fit only sometimes keep their turn
    Stage s;
    s.mixer.setEvents({line("a"), line("b"), line("x", {{"wet", Compare::Equal, "1"}}), line("y", {{"wet", Compare::Equal, "1"}})});
    const std::string first = said(s.mixer), wet = said(s.mixer, {{"wet", 1.0f}}), second = said(s.mixer), wetter = said(s.mixer, {{"wet", 1.0f}});
    CHECK(first != second && wet != wetter && (wet == "x" || wet == "y") && (first == "a" || first == "b"));
}

// ---------------------------------------------------------------- Later subtitles
EventDef timed(const char* name) {
    EventDef e = event(name, kLong); // 3 s
    e.subtitle = "one";
    e.subtitleSeconds = 9.0f;
    e.speaker = "guard";
    e.cues = {{1.0f, "two", ""}, {2.0f, "-", ""}, {0.5f, "zwei", "de"}};
    return e;
}

void testCues() {
    Stage s;
    Mixer& m = s.mixer;
    EventDef slow = timed("slow"), later = timed("later");
    slow.pitch = 0.5f;
    later.delay = 0.5f;
    m.setEvents({timed("line"), slow, later});
    m.say2D("line");
    renderLeft(m, 0.9);
    CHECK(s.shown() == "one" && closeTo(s.left(), 0.1, 0.04) && m.subtitles()[0].speaker == "guard" && m.subtitles().size() == 1);
    renderLeft(m, 0.2);
    CHECK(s.shown() == "two" && closeTo(s.left(), 0.9, 0.04) && m.subtitles().size() == 1);
    renderLeft(m, 1.0);
    CHECK(m.subtitles().empty());
    renderLeft(m, 1.5);
    CHECK(m.stats().realVoices == 0);

    Handle h = m.play2D("slow"); // not only lines
    renderLeft(m, 1.8);
    CHECK(s.shown() == "one");
    renderLeft(m, 0.4);
    CHECK(s.shown() == "two" && closeTo(s.left(), 1.8, 0.08));
    m.stop(h);
    renderLeft(m, 2.0);
    CHECK(m.subtitles().empty());

    h = m.play2D("later");
    renderLeft(m, 1.3);
    CHECK(s.shown() == "one" && closeTo(s.left(), 0.2, 0.05));
    m.pause(h, true);
    renderLeft(m, 1.0);
    CHECK(s.shown() == "one" && closeTo(s.left(), 0.2, 0.05)); // it waits with the sound
    m.pause(h, false);
    m.seek(h, 1.5);
    renderLeft(m, 0.1);
    CHECK(s.shown() == "two" && m.subtitles().size() == 1);
    m.seek(h, 0.2);
    renderLeft(m, 0.1);
    CHECK(s.shown() == "one" && m.subtitles().size() == 1);
    m.stop(h, 0.0f);
    renderLeft(m, 1.0);
    CHECK(m.subtitles().empty());

    // A language with its own uses only those
    m.setLanguage("de");
    m.say2D("line");
    renderLeft(m, 0.4);
    CHECK(s.shown() == "one" && closeTo(s.left(), 0.1, 0.04));
    renderLeft(m, 0.8);
    CHECK(s.shown() == "zwei" && closeTo(s.left(), 1.8, 0.04));
    m.stopLines(); // takes the one with it that is shown now
    CHECK(m.subtitles().empty());
    renderLeft(m, 0.3);
    CHECK(m.subtitles().empty());

    // Another sound shows the same text longer
    EventDef hint = event("hint", kLong);
    hint.subtitle = "one";
    hint.subtitleSeconds = 5.0f;
    m.setLanguage("");
    m.setEvents({timed("line"), hint});
    h = m.play2D("line");
    renderLeft(m, 0.3);
    m.play2D("hint");
    renderLeft(m, 1.0);
    CHECK(m.subtitles().size() == 2);
}

// ---------------------------------------------------------------- Another language
void testLanguage() {
    const auto events = [](const std::string& file) {
        std::vector<EventDef> out;
        for (const char* name : {"plain", "parts", "far", "next"}) {
            EventDef e = event(name, file); // 1 s
            e.clips = {{"voices/a.wav", file}};
            e.subtitle = "one";
            e.cues = {{0.5f, "two", "en"}, {0.5f, "dul", "ko"}};
            e.lineWait = 9.0f;
            out.push_back(e);
        }
        ParamDef p;
        p.name = "p";
        CurveDef c;
        c.from = "p";
        c.target = "volume";
        c.points = {{0.0f, 1.0f}, {1.0f, 0.5f}};
        out[1].params = {p};
        out[1].curves = {c};
        out[2].length = 1.0f; // a timeline goes on while nobody hears it
        out[2].spatial = true;
        out[2].minDistance = 5.0f;
        out[2].maxDistance = 20.0f;
        return out;
    };
    for (const char* name : {"plain", "parts", "far"}) {
        Stage s;
        Mixer& m = s.mixer;
        const bool far_ = std::string(name) == "far";
        m.setLanguage("en");
        m.setEvents(events(kEn));
        std::string during;
        const std::vector<float> left = renderLeft(m, 2.5, [&](int i) {
            if (i == 0) m.say(name, {0.0f, 0.0f, 1.0f});
            if (i == 6 && far_) m.setListener({500.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
            if (i == 12) {
                CHECK(m.stats().realVoices == (far_ ? 0u : 1u));
                m.say2D("next");
                m.setLanguage("ko");
                m.setEvents(events(kKo));
            }
            if (i == 18) m.setListener({}, {0.0f, 0.0f, 1.0f});
            if (i == 36) during = s.shown();
        });
        CHECK(closeTo(hzOf(left, 0.4, 0.9), 300.0, 5.0) && during == "two"); // as it began
        CHECK(peakOf(left, 1.05, 1.15) == 0.0f && closeTo(hzOf(left, 1.4, 2.0), 900.0, 10.0) && s.shown().empty());
        CHECK(s.asked == 2); // once for each
    }
    // Nothing in the way of a loop, which would never end
    Stage s;
    std::vector<EventDef> hum = events(kEn);
    hum[1].loop = true;
    s.mixer.setEvents({hum[1]});
    s.mixer.play2D("parts");
    renderLeft(s.mixer, 0.2);
    hum[1].clips[0].file = kKo;
    s.mixer.setEvents({hum[1]});
    renderLeft(s.mixer, 0.1);
    CHECK(closeTo(hzOf(renderLeft(s.mixer, 0.5), 0.0, 0.5), 900.0, 10.0));
    // One that repeats changes with its next clip
    std::vector<EventDef> again = events(kEn);
    again[0].repeatMin = again[0].repeatMax = 0.2f;
    s.mixer.stopAll();
    s.mixer.setEvents({again[0]});
    s.mixer.play2D("plain");
    renderLeft(s.mixer, 0.3);
    again[0].clips[0].file = kKo;
    s.mixer.setEvents({again[0]});
    const std::vector<float> left = renderLeft(s.mixer, 1.6);
    CHECK(closeTo(hzOf(left, 0.0, 0.6), 300.0, 5.0) && closeTo(hzOf(left, 1.1, 1.6), 900.0, 10.0));
}

// ---------------------------------------------------------------- The mouth
void testMouth() {
    EventDef e = event("talk", kTalk); // half a second at -15 dB, half a second of silence, and again
    e.mouth = true;
    e.speaker = "guard";
    e.spatial = true;
    e.minDistance = 1.0f;
    e.maxDistance = 100.0f;
    EventDef parts = e, plain = e;
    parts.name = "parts";
    ParamDef p;
    p.name = "p";
    parts.params = {p};
    plain.name = "plain";
    plain.mouth = false;
    for (const char* name : {"talk", "parts"})
        for (const float distance : {1.0f, 30.0f}) {
            Stage s;
            BusDef sfx;
            sfx.name = "sfx";
            sfx.volume = distance > 1.0f ? 0.1f : 1.0f;
            s.mixer.setBuses({sfx});
            s.mixer.setEvents({e, parts, plain});
            const Handle h = s.mixer.play(name, {0.0f, 0.0f, distance});
            CHECK(s.mixer.mouth(h) == 0.0f);
            renderLeft(s.mixer, 0.3);
            CHECK(s.mixer.mouth(h) > 0.9f && s.mixer.mouthOf("guard") == s.mixer.mouth(h) && s.mixer.mouthOf("smith") == 0.0f);
            s.mixer.pause(h, true);
            renderLeft(s.mixer, 0.05);
            CHECK(s.mixer.mouth(h) == 0.0f);
            s.mixer.pause(h, false);
            renderLeft(s.mixer, 0.4);
            CHECK(s.mixer.mouth(h) < 0.05f);
        }
    Stage s;
    e.loop = true;
    s.mixer.setEvents({e, plain});
    const Handle h = s.mixer.play("talk", {0.0f, 0.0f, 500.0f}); // too far to be mixed
    renderLeft(s.mixer, 0.3);
    CHECK(s.mixer.playing(h) && s.mixer.stats().realVoices == 0 && s.mixer.mouth(h) == 0.0f);
    s.mixer.stop(h);
    const Handle quiet = s.mixer.play("plain", {0.0f, 0.0f, 1.0f});
    renderLeft(s.mixer, 0.3);
    CHECK(s.mixer.stats().realVoices == 1 && s.mixer.mouth(quiet) == 0.0f);

    // Measuring changes nothing
    for (const bool loop : {false, true})
        for (const float pitch : {1.0f, 1.13f}) {
            std::vector<float> out[2];
            for (const bool mouth : {false, true}) {
                EventDef one = event("one", kTalk);
                one.mouth = mouth;
                one.loop = loop;
                one.pitch = pitch;
                one.fadeIn = 0.05f;
                Stage t;
                t.mixer.setEvents({one});
                t.mixer.play2D("one");
                out[mouth ? 1 : 0] = renderLeft(t.mixer, 2.5);
            }
            CHECK(out[0] == out[1] && peakOf(out[0], 0.0, 0.4) > 0.1f);
        }
}

// The five vowels of a man's, a woman's and a child's throat: a buzz, softer the higher, through five resonances
bool writeVowels(const std::string& file, float size, double hz) {
    constexpr double kThroat[5][5] = {{780, 1300, 2600, 3500, 4500}, {290, 2250, 2900, 3500, 4500}, {330, 800, 2500, 3500, 4500}, {460, 1900, 2600, 3500, 4500}, {500, 850, 2550, 3500, 4500}};
    Rendered sound;
    sound.sampleRate = 44100;
    sound.channels = 1;
    double phase = 0.0, buzz = 0.0;
    for (const auto& throat : kThroat) {
        double y1[5] = {}, y2[5] = {};
        for (int i = 0; i < 17640; ++i) {
            phase += hz / 44100.0;
            double x = 0.0;
            if (phase >= 1.0) phase -= 1.0, x = 1.0;
            x = buzz += (x - buzz) * 0.03;
            for (int f = 0; f < 5; ++f) {
                const double r = std::exp(-3.14159265 * 80.0 / 44100.0), c = 2.0 * r * std::cos(6.2831853 * throat[f] * static_cast<double>(size) / 44100.0);
                const double y = x * (1.0 - c + r * r) + c * y1[f] - r * r * y2[f];
                y2[f] = y1[f], y1[f] = y, x = y;
            }
            sound.samples.push_back(static_cast<float>(x * 8.0));
        }
    }
    float peak = 0.0f;
    for (const float x : sound.samples) peak = std::max(peak, std::abs(x));
    for (float& x : sound.samples) x *= 0.6f / peak;
    for (int i = 0, n = 1; i < 8820; ++i) { // and a hiss
        n = static_cast<int>((static_cast<uint32_t>(n) * 1103515245u + 12345u) & 0x7fffffffu);
        const auto white = static_cast<float>(n >> 16) / 16384.0f - 1.0f;
        sound.samples.push_back(i % 2 == 0 ? white * 0.2f : -sound.samples.back());
    }
    const std::string bytes = mkaudio::writeWav(sound);
    std::ofstream(file, std::ios::binary) << bytes;
    return std::ifstream(file, std::ios::binary).good();
}

void testMouthShape() {
    const std::string file = "mkaudio_d_vowels.wav";
    for (const auto& [size, hz] : {std::pair{1.0f, 110.0}, std::pair{1.15f, 210.0}, std::pair{1.2f, 260.0}})
        for (const bool parts : {false, true}) {
            CHECK(writeVowels(file, size, hz));
            EventDef e = event("talk", file);
            e.mouth = true;
            e.speaker = "guard";
            ParamDef p;
            p.name = "p";
            if (parts) e.params = {p};
            Stage s;
            s.mixer.setEvents({e});
            const Handle h = s.mixer.play2D("talk");
            CHECK(s.mixer.mouthShape(h).open == 0.0f);
            double at = 0.0;
            for (int v = 0; v < 6; ++v) {
                const double to = v < 5 ? 0.4 * v + 0.3 : 2.1;
                renderLeft(s.mixer, to - at);
                at = to;
                const MouthShape m = s.mixer.mouthShape(h), of = s.mixer.mouthShapeOf("guard");
                const float all[5] = {m.a, m.i, m.u, m.e, m.o};
                const auto most = std::max_element(all, all + 5) - all;
                const bool blurred = v == 2 && hz > 250.0; // a child's u has no tone between those of o: either will do
                CHECK(most == (v == 5 ? 1 : v) || (blurred && most == 4));
                CHECK(std::abs(m.a + m.i + m.u + m.e + m.o - m.open) < 0.001f && m.open == s.mixer.mouth(h) && of.open == m.open && of.a == m.a);
                if (v < 5 && !blurred) CHECK(m.open > 0.6f && all[v] > 0.45f * m.open);
            }
            renderLeft(s.mixer, 0.5);
            CHECK(s.mixer.mouthShapeOf("guard").open == 0.0f && s.mixer.mouthShapeOf("smith").a == 0.0f);
        }
    std::remove(file.c_str());
}

// ---------------------------------------------------------------- Checks
void testChecks() {
    const std::string text = "@format audio-events 3\n\n"
                             "event a\nclips voices/a.wav\nsubtitle a\ndialogue greet\ncue 1 a.2\ncue 2 a.3\n\n"
                             "event b\nclips voices/b.wav\ndialogue greet\nif x < 1 and x > 2\ncue 2 b.2\ncue 1 b.3\n\n"
                             "event c\nclips voices/a.wav\ndialogue greet\nif x = 1\n\n"
                             "event d\nclips voices/a.wav\ndialogue greet\nif x > 0 and x <= 1\ncue 5 -\n\n"
                             "event e\nclips voices/a.wav\ndialogue greet\nspeaker guard\nif mood = calm and mood != calm\n\n"
                             "event f\nclips voices/a.wav\ndialogue a\nsubtitle f\n\n"
                             "event g\nclips other/voices/b.wav\ndialogue greet\nif x != 3 and x > 2\n";
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(text, f, &messages) && messages.empty());
    resolveClips(f, [](const std::string&) { return kLong; });
    CheckOptions options;
    options.languages = {"en", "ko"};
    options.voiceFiles = {"voices/en/a.wav", "voices/ko/a.wav", "voices/en/b.wav"};
    options.placeholders = {"voices/ko/a.wav"};
    options.texts = {{"en", {"a", "a.2", "a.3", "b.2", "b.3", "f"}}, {"ko", {"a", "a.2", "a.3", "b.2", "f"}}};
    const auto found = [&](Issue issue) {
        std::string out;
        for (const Problem& p : checkEvents(f, options))
            if (p.issue == issue) out += p.name + "/" + p.detail + (p.error ? "! " : " ");
        return out;
    };
    CHECK(found(Issue::MissingRecording) == "b/ko: b.wav ");
    CHECK(found(Issue::PlaceholderVoice) == "a/ko: a.wav ");
    CHECK(found(Issue::DialogueClash) == "f/a ");
    CHECK(found(Issue::NeverSaid) == "b/x c/d e/mood ");
    CHECK(found(Issue::CueOrder) == "b/1 s d/5 s ");
    CHECK(found(Issue::MissingText) == "b/ko: b.3 ");
    options = {};
    CHECK(found(Issue::MissingRecording).empty() && found(Issue::PlaceholderVoice).empty() && found(Issue::MissingText).empty()); // what isn't known isn't checked

    // Many of one language are told once
    f = {};
    for (int i = 0; i < 30; ++i) {
        const std::string name = "voices/" + std::to_string(i) + ".wav";
        EventDef e = event(("e" + std::to_string(i)).c_str(), "");
        e.clips = {{name, kLong}};
        f.events.push_back(e);
        if (i < 28) options.voiceFiles.push_back("voices/en/" + std::to_string(i) + ".wav");
        else options.voiceFiles.push_back("voices/ko/" + std::to_string(i) + ".wav");
    }
    options.languages = {"en", "ko"};
    CHECK(found(Issue::MissingRecording) == "e28/en: 28.wav e29/en: 29.wav /ko: 28 ");
}

// ---------------------------------------------------------------- Golden
std::string renderDialogue(std::vector<Envelope>& out) {
    writeFormat2Clips();
    EventFile file;
    CHECK(parseEvents(readText(kGolden + ".events"), file));
    resolveClips(file, format2Clip);
    const auto scene = [&](const char* name, const std::function<void(Mixer&, int)>& each) {
        Quiet q;
        q.mixer.setBuses(file.buses);
        q.mixer.setEvents(file.events);
        std::string shown;
        out.push_back(renderScene(q.mixer, name, 180, [&](int i) {
            each(q.mixer, i);
            if (!q.mixer.subtitles().empty() && !shown.ends_with(q.mixer.subtitles()[0].key + " ")) shown += q.mixer.subtitles()[0].key + " ";
        }));
        return shown;
    };
    CHECK(scene("in_turn", [](Mixer& m, int i) {
              if (i == 0) m.say2D("greet");
              if (i == 10) m.say2D("greet", {{"health", 0.1f}, stateParam("speaker", "guard")});
          }) == "line.calm line.calm.2 line.hurt ");
    CHECK(scene("interrupted", [](Mixer& m, int i) {
              if (i == 0) m.say2D("greet");
              if (i == 20) m.say2D("line.alarm");
              if (i == 60) m.say2D("line.alarm");
          }) == "line.calm line.alarm ");
    removeFormat2Clips();
    std::string text;
    for (const Envelope& e : out) text += writeEnvelope(e);
    return text;
}

void testDialogueGolden() {
    std::vector<Envelope> now;
    renderDialogue(now);
    CHECK(now.size() == 2);
    checkRecorded(kGolden + ".golden", now);
}

bool writeTalk() {
    Rendered sound;
    sound.sampleRate = 48000;
    sound.channels = 1;
    for (int i = 0; i < 96000; ++i) sound.samples.push_back(i / 24000 % 2 == 0 ? 0.178f * 1.4142f * std::sin(static_cast<float>(i % 480) * 6.2831853f / 160.0f) : 0.0f);
    const std::string bytes = mkaudio::writeWav(sound);
    std::ofstream(kTalk, std::ios::binary) << bytes;
    return std::ifstream(kTalk, std::ios::binary).good();
}

} // namespace

int updateDialogueGolden() {
    std::vector<Envelope> now;
    const std::string text = "# The scenes of DialogueTests.cpp with dialogue.events. mkaudio_tests --update-golden writes it\n" + renderDialogue(now);
    if (g_failed) return 1;
    std::ofstream(kGolden + ".golden", std::ios::binary) << text;
    std::printf("written: %s.golden\n", kGolden.c_str());
    return 0;
}

void dialogueTests() {
    CHECK(writeWav(kLong, 3.0, 440.0) && writeWav(kEn, 1.0, 300.0) && writeWav(kKo, 1.0, 900.0) && writeTalk());
    testPick();
    testDeck();
    testCues();
    testLanguage();
    testMouth();
    testMouthShape();
    testChecks();
    testDialogueGolden();
    for (const std::string& f : {kLong, kEn, kKo, kTalk}) std::remove(f.c_str());
}
