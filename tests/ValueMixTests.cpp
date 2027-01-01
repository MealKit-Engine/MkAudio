// Game values that move buses and snapshots ("parameter" and "curve" lines of a mixbus or snapshot block), measured in what is mixed
#include "TestKit.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"

#include <algorithm>

using namespace mkaudio;

namespace {

const std::string kTone = "mkaudio_v_tone.wav";
constexpr float kFull = 16000.0f / 32768.0f;

// The level after `seconds` of frames: the highest of the last tenth of a second
float level(Mixer& mixer, double seconds = 0.6) {
    const int frames = static_cast<int>(seconds * 60.0);
    float peak = 0.0f;
    for (int i = 0; i < frames; ++i) {
        const float p = frame(mixer);
        if (i >= frames - 6) peak = std::max(peak, p);
    }
    return peak;
}

bool near(float a, float b, float by = 0.005f) { return std::fabs(a - b) <= by; }

const BusInfo* busNamed(const std::vector<BusInfo>& all, const char* name) {
    for (const BusInfo& b : all)
        if (b.name == name) return &b;
    return nullptr;
}

const char* const kFile = R"(@format audio-events 3

mixbus sfx
parameter health
health.max 100
health.default 100
curve health volume 0:0.25 100:1
send hall 1
parameter wet
curve wet send.hall 0:0 1:1
parameter dip
effect tone eq
tone.eqMidHz 440
curve dip tone.eqMid 0:0 1:-24

mixbus hall

mixbus music
parameter room
room.state open 0
room.state cave 1
curve room volume 0:1 1:0.5

snapshot hurt
fade 0.2
parameter pain
pain.max 10
curve pain intensity 0:0 10:1
volume ui 0.2
)";

} // namespace

void testValueMix() {
    CHECK(writeWav(kTone, 1.0, 440.0));
    EventFile file;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(kFile, file, &messages));
    for (const ParseMessage& m : messages) std::printf("line %u: %s\n", m.line, m.text.c_str());
    CHECK(messages.empty());
    CHECK(file.buses.size() == 3 && file.buses[0].params.size() == 3 && file.buses[0].curves.size() == 3 && file.buses[0].effects.size() == 1);
    CHECK(file.snapshots.size() == 1 && file.snapshots[0].params.size() == 1 && file.snapshots[0].curves.size() == 1);
    CHECK(file.buses[0].params[0].max == 100.0f && file.buses[0].params[0].initial == 100.0f);

    // Written and read again, it says the same, and needs format 3
    const std::string written = writeEvents(file);
    EventFile again;
    CHECK(parseEvents(written, again, &messages) && messages.empty());
    CHECK(writeEvents(again) == written && eventsFormatOf(again) == 3);
    for (const char* line : {"curve health volume 0:0.25 100:1\n", "health.default 100\n", "curve wet send.hall 0:0 1:1\n", "curve pain intensity 0:0 10:1\n",
                             "room.state cave 1\n"})
        CHECK(written.find(line) != std::string::npos);
    EventFile plain; // a file without them stays a 2
    CHECK(parseEvents("@format audio-events 2\n\nmixbus sfx\nvolume 0.5\n\nsnapshot pause\nvolume sfx 0.5\n", plain) && eventsFormatOf(plain) == 2);
    for (const Problem& p : checkEvents(file, {})) CHECK(p.kind != "mixbus" && p.kind != "snapshot");

    Quiet q;
    Mixer& mixer = q.mixer;
    mixer.setBuses(file.buses);
    mixer.setSnapshots(file.snapshots);
    EventDef e = event("tone", kTone);
    e.loop = true;
    EventDef ui = event("click", kTone);
    ui.loop = true;
    ui.bus = "ui";
    EventDef song = event("song", kTone);
    song.loop = true;
    song.bus = "music";
    mixer.setEvents({e, ui, song});

    // Volume: the default of the parameter, then the game's values, held inside its range
    Handle h = mixer.play2D("tone");
    CHECK(near(level(mixer), kFull));
    mixer.setGlobalParam("health", 0.0f);
    CHECK(near(level(mixer), kFull * 0.25f));
    mixer.setGlobalParam("health", 50.0f);
    CHECK(near(level(mixer), kFull * 0.625f));
    mixer.setGlobalParam("health", 500.0f);
    CHECK(near(level(mixer), kFull));

    // A send: nothing goes to the hall at 0, all of it on top at 1 (the hall gives it to master)
    std::vector<BusDef> buses = file.buses;
    CHECK(near(level(mixer), kFull));
    mixer.setGlobalParam("wet", 0.5f);
    CHECK(near(level(mixer), kFull * 1.5f, 0.01f));
    std::vector<BusInfo> info;
    mixer.buses(info);
    CHECK(busNamed(info, "sfx") && busNamed(info, "sfx")->sends.size() == 1 && near(busNamed(info, "sfx")->sends[0].amount, 0.5f));
    mixer.setGlobalParam("wet", 0.0f);

    // A value of an effect
    mixer.setGlobalParam("dip", 1.0f);
    CHECK(near(level(mixer), kFull * std::pow(10.0f, -24.0f / 20.0f)));
    mixer.setGlobalParam("dip", 0.0f);
    CHECK(near(level(mixer), kFull));

    // A state by name, on another bus
    mixer.stop(h, 0.0f);
    mixer.play2D("song");
    CHECK(near(level(mixer), kFull));
    mixer.setGlobalParam("room", "cave");
    CHECK(near(level(mixer), kFull * 0.5f));
    mixer.stopAll();

    // A snapshot's intensity: on by itself, as much as the value says, faded
    mixer.play2D("click");
    CHECK(near(level(mixer), kFull));
    mixer.setGlobalParam("pain", 10.0f);
    for (int i = 0; i < 5; ++i) frame(mixer);
    const float early = frame(mixer); // half of the fade
    CHECK(early > kFull * 0.4f && early < kFull * 0.8f);
    CHECK(near(level(mixer), kFull * 0.2f));
    mixer.setGlobalParam("pain", 5.0f);
    CHECK(near(level(mixer), kFull * 0.6f));
    std::vector<SnapshotInfo> on;
    mixer.snapshots(on);
    CHECK(on.size() == 1 && near(on[0].weight, 0.5f)); // how much of it is heard
    mixer.setSnapshotIntensity("hurt", 0.5f); // the game's, times the curve
    CHECK(near(level(mixer), kFull * 0.8f));
    mixer.setSnapshot("hurt", false); // has no say
    CHECK(near(level(mixer), kFull * 0.8f));
    mixer.setSnapshotIntensity("hurt", 1.0f);
    CHECK(near(level(mixer), kFull * 0.6f));
    mixer.setSnapshots(file.snapshots); // read again: as it was, no jump
    CHECK(near(level(mixer, 0.1), kFull * 0.6f));

    // A match is over: the values are forgotten, and the mix is that of the defaults
    mixer.resetMixParams();
    CHECK(near(level(mixer), kFull));
    std::vector<std::pair<std::string, float>> params;
    mixer.globalParams(params);
    CHECK(params.empty());

    // Curves taken out of the file: nothing is left of them
    mixer.stopAll();
    mixer.play2D("tone");
    mixer.setGlobalParam("health", 0.0f);
    CHECK(near(level(mixer), kFull * 0.25f));
    buses = file.buses;
    buses[0].curves.clear();
    mixer.setBuses(buses);
    CHECK(near(level(mixer), kFull * 2.0f, 0.01f)); // the volume of the file, and the send of the file (1) on top
    buses[0].sends.clear();
    mixer.setBuses(buses);
    CHECK(near(level(mixer), kFull));

    // A snapshot that sets the same value goes from where the curve has it
    BusDef sfx;
    sfx.name = "sfx";
    CHECK(parseEvents("@format audio-events 3\n\nmixbus sfx\neffect tone eq\ntone.eqMidHz 440\nparameter dip\ncurve dip tone.eqMid 0:-12 1:-24\n\n"
                      "snapshot flat\nfade 0\nset sfx tone.eqMid 0\n", again, &messages) && messages.empty());
    mixer.setGlobalParam("dip", 0.0f);
    mixer.setBuses(again.buses);
    mixer.setSnapshots(again.snapshots);
    CHECK(near(level(mixer), kFull * std::pow(10.0f, -12.0f / 20.0f)));
    mixer.setSnapshot("flat", true);
    CHECK(near(level(mixer), kFull));
    mixer.setSnapshot("flat", false);
    CHECK(near(level(mixer), kFull * std::pow(10.0f, -12.0f / 20.0f)));

    // A parameter with a speed moves at it
    CHECK(parseEvents("@format audio-events 3\n\nmixbus sfx\nparameter slow\nslow.speed 0.5\ncurve slow volume 0:1 1:0\n", again, &messages) && messages.empty());
    mixer.setSnapshots({});
    mixer.setBuses(again.buses);
    CHECK(near(level(mixer), kFull));
    mixer.setGlobalParam("slow", 1.0f);
    const float halfway = level(mixer, 1.0); // 0.5 of it a second
    CHECK(halfway > kFull * 0.4f && halfway < kFull * 0.6f);
    CHECK(near(level(mixer, 2.0), 0.0f));

    // A lowpass, closed by a value
    CHECK(parseEvents("@format audio-events 3\n\nmixbus sfx\nparameter under\ncurve under lowpass 0:20000 1:50:exp\n", again, &messages) && messages.empty());
    mixer.setBuses(again.buses);
    CHECK(near(level(mixer), kFull));
    mixer.setGlobalParam("under", 1.0f);
    CHECK(level(mixer) < kFull * 0.05f);

    // What the checks say about mistakes
    CHECK(parseEvents("@format audio-events 3\n\nmixbus sfx\nparameter a\na.max 0\ncurve nobody volume 0:0 1:1\ncurve a wobble 0:0 1:1\ncurve a volume 1:0 0:1\n\n"
                      "snapshot s\ncurve x volume 0:1\n\nsnapshot o\noutput true\nparameter y\ncurve y intensity 0:0 1:2\n", again, &messages));
    size_t source = 0, target = 0, order = 0, range = 0;
    for (const Problem& p : checkEvents(again, {})) {
        source += p.issue == Issue::UnknownSource;
        target += p.issue == Issue::UnknownTarget;
        order += p.issue == Issue::CurveOrder;
        range += p.issue == Issue::ParamRange;
    }
    CHECK(source == 2 && target == 3 && order == 1 && range == 1);
}
