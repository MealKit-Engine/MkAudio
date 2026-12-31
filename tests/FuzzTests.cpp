// Broken event files, tables and clips: nothing may crash, and what was read must come out the same after it was written and read again.
// Options in mkcontract/Fuzz.h
#include "mkaudio/Check.h"
#include "mkaudio/Clips.h"
#include "mkaudio/Csv.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"

#include <mkcontract/Fuzz.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

using namespace mkaudio;

namespace {

void must(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "wrong: %s\n", what);
    std::abort();
}

std::string file(const char* path) {
    std::ifstream f(path, std::ios::binary);
    must(static_cast<bool>(f), path);
    return {std::istreambuf_iterator<char>(f), {}};
}

void readEvents(std::string_view in) {
    EventFile events, again;
    std::vector<ParseMessage> messages;
    if (!parseEvents(in, events, &messages)) return;
    const std::string text = writeEvents(events);
    messages.clear();
    must(parseEvents(text, again, &messages), "a written file can't be read");
    must(writeEvents(again) == text, "a written file reads as another one");
    resolveClips(events, [](const std::string&) { return std::string(); });
    checkEvents(events);
}

void readCsv(std::string_view in) {
    std::vector<std::vector<std::string>> rows, again;
    std::string error;
    if (parseCsv(in, rows, error)) must(parseCsv(csvText(rows), again, error), "a written table can't be read");
}

void readClip(std::string_view in, const char* name) {
    WavMarks marks;
    readWavMarks({in.begin(), in.end()}, marks);
    {
        std::ofstream(name, std::ios::binary) << in;
    }
    ClipInfo info;
    readClipInfo(name, info);
    // Played, whole in memory and as a stream
    for (const char* how : {"event a\nclips a\n", "event a\nclips a\nstream true\n"}) {
        EventFile events;
        parseEvents(how, events);
        resolveClips(events, [&](const std::string&) { return std::string(name); });
        Envelope heard;
        std::string error;
        renderEnvelope(events, "a", heard, error, {.maxSeconds = 0.2f, .loopSeconds = 0.1f, .tailSeconds = 0.0f});
    }
}

std::string wav() {
    std::string data(400, '\1'), out = "RIFF";
    const auto put = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) out += static_cast<char>(v >> (8 * i)); };
    put(36 + 400 + 36 + 68 + 26, 4), out += "WAVEfmt ", put(16, 4), put(1, 2), put(1, 2), put(8000, 4), put(16000, 4), put(2, 2), put(16, 2);
    out += "data", put(400, 4), out += data;
    out += "cue ", put(28, 4), put(1, 4), put(1, 4), put(0, 4), out += "data", put(0, 4), put(0, 4), put(100, 4);
    out += "smpl", put(60, 4);
    for (uint32_t v : {0u, 0u, 0u, 60u, 0u, 0u, 0u, 1u, 0u, 0u, 0u, 10u, 90u, 0u, 0u}) put(v, 4);
    out += "LIST", put(18, 4), out += "adtllabl", put(6, 4), put(1, 4), out += "a", out += '\0';
    return out;
}

} // namespace

std::vector<mkcontract::fuzz::Target> mkcontract::fuzz::targets() {
    const std::string events =
        "@format audio-events 3\nmaterial wood volume 0.35 lowpass 1200\nmixbus sfx\nvolume 0.8\neffect verb reverb\nverb.room 0.7\nsend music 0.3\nhdrWindow 20\npreset base\nvolumeRandom 0.1\nparameter speed\nspeed.max 9\n"
        "event step\nbase base\ncontainer switch\nparam surface\nparameter surface\nsurface.state grass 0\nsurface.state wood 1\ngroup grass shuffle\ngrass.clips a.wav b.wav\ngrass.when grass\nclip wood sounds/wood.wav\nwood.when wood\n"
        "modulator lfo1 lfo\ncurve lfo1 volume 0:0 1:1:smooth\ntrack t\nmarker hit 0.5\nif health < 0.3 and situation = combat\ncue 2.4 line.a.2 en\ntag loud combat\ncompress opus 64\nevent wind\nsynth w wind\ncurve speed w.gust 0:0 9:1\n"
        "snapshot pause\nfade 0.3\npriority 2\nvolume music 0.5\nlowpass sfx 800\nset sfx verb.room 0.2\n";
    const std::string music =
        "@format audio-events 3\nmusic battle\nstems a.wav b.wav\nbpm 120\ntempo 48 140 3\nsection intro 0\nsection a 8\nsection outro 48 56\nparameter threat\nthreat.state calm 0\nthreat.state boss 1\nstem choir c.wav\nchoir.volume 0.8\n"
        "group mood random\ncurve threat choir.volume 0:0 1:1:smooth\njump intro a at bar if threat = boss chance 0.5 keep fade 1 fill roll 2\njump a a\nenter explore at bar land same out 1 in 1\nenter * land section a\nstingerDuck 0.5\nmarker drop 32.5\n"
        "music radio\ntracks x y\norder shuffle\ngap 2\nrepeats 3\nevent hit\nclips a.wav\n";
    return {{"events", readEvents, {events, music, "event old\nclips a.wav\nvolume 0.5\nbus sfx\n"}},
            {"conditions", [](std::string_view in) { std::vector<ConditionDef> out; std::string error; parseConditions(in, out, error); }, {"health < 0.3 and situation = combat", "a != b"}},
            {"csv", readCsv, {"id;text;who\na;\"x;\"\"y\"\"\";z\n", "\xEF\xBB\xBFid,text\na,'=1\n"}},
            {"envelope", [](std::string_view in) { Envelope out; std::string error; parseEnvelope(std::string(in), out, error); }, {writeEnvelope({"hit", 48000, 480, {-10, -20.5f}, {-3, -90}})}},
            {"wav", [](std::string_view in) { readClip(in, "fuzz_clip.wav"); }, {wav()}},
            {"ogg", [](std::string_view in) { readClip(in, "fuzz_clip.ogg"); }, {file(MKAUDIO_TESTS_DIR "/tone.ogg")}}};
}

MKCONTRACT_FUZZ_MAIN
