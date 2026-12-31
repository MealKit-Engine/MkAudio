// What events do beside sounding ("do" lines)
#include "TestKit.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/PlayedNames.h"

#include <string>
#include <vector>

using namespace mkaudio;

namespace {

std::string clipFile(const std::string&) { return "mkaudio_a_tone.wav"; }

EventFile parsed(const std::string& text, size_t warnings = 0) {
    EventFile f;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents("@format audio-events 3\n\n" + text, f, &messages));
    CHECK(messages.size() == warnings);
    resolveClips(f, clipFile);
    return f;
}

void run(Mixer& m, int frames) {
    for (int i = 0; i < frames; ++i) frame(m);
}

size_t sounding(const Mixer& m, const char* event) {
    std::vector<VoiceInfo> voices;
    m.voices(voices);
    size_t n = 0;
    for (const VoiceInfo& v : voices)
        if (v.event == event) ++n;
    return n;
}

void testActionLines() {
    const std::string text = "preset p\ndo start snapshot quiet on\n\n"
                             "snapshot quiet\nvolume sfx 0.5\n\n"
                             "event a\nclips tone\ndo start play b after 0.5 with\ndo start set weather storm\ndo end stop b fade 0.25\ndo end music none\n\n"
                             "event b\nbase p\nclips tone\n\n"
                             "event c\nbase p\nclips tone\nnone do\n";
    const EventFile f = parsed(text);
    CHECK(f.events.size() == 3 && f.events[0].actions.size() == 4);
    CHECK(f.events[0].actions[0].with && f.events[0].actions[0].after == 0.5f && f.events[0].actions[2].fade == 0.25f);
    CHECK(f.events[1].actions.size() == 1 && f.events[2].actions.empty()); // of the preset, and dropped
    const EventFile again = parsed(writeEvents(f).substr(writeEvents(f).find("preset p")));
    CHECK(again.events[0].actions == f.events[0].actions && again.events[1].actions == f.events[1].actions && again.events[2].actions.empty());
    // All of a line or nothing
    CHECK(parsed("event a\nclips tone\ndo start play\ndo end play a with\ndo start snapshot q maybe\ndo later play a\ndo start stop a after -1\n", 5).events[0].actions.empty());

    EventFile renamed = f;
    renameActionTargets(renamed, ActionKind::Play, "b", "d");
    CHECK(renamed.events[0].actions[0].target == "d" && renamed.events[0].actions[2].target == "d");
    renameActionTargets(renamed, ActionKind::Snapshot, "quiet", "loud");
    CHECK(renamed.presets[0].actions[0].target == "loud" && renamed.events[1].actions[0].target == "loud");
}

void testActionChecks() {
    const EventFile f = parsed("event a\nclips tone\ndo start play b\ndo start stop gone\ndo start music none\ndo start set anything 1\n\n"
                               "event b\nclips tone\ndo start play a\n\nevent c\nclips tone\ndo start play c after 1\n");
    size_t unknown = 0, loops = 0;
    for (const Problem& p : checkEvents(f)) {
        unknown += p.issue == Issue::UnknownAction;
        loops += p.issue == Issue::ActionLoop;
    }
    CHECK(unknown == 1 && loops == 2); // a and b; c waits in between
    const PlayedCheck played = checkPlayed(f, {});
    CHECK(played.never == std::vector<std::string>{"c"}); // a and b are started by each other, c only by itself
}

void testActionsPlay() {
    Quiet q;
    Mixer& m = q.mixer;
    const EventFile f = parsed("snapshot quiet\nfade 0\nvolume sfx 0.5\n\n"
                               "event main\nspatial false\nclips tone\nloop true\ndo start snapshot quiet on\ndo start play layer with\n"
                               "do start play later after 0.5\ndo end snapshot quiet off\ndo end play tail\n\n"
                               "event layer\nspatial false\nclips tone\nloop true\n\n"
                               "event later\nspatial false\nclips tone\nloop true\n\n"
                               "event tail\nspatial false\nclips tone\nloop true\n\n"
                               "event hush\nspatial false\nclips tone\ndo start stop layer\n\n"
                               "event self\nspatial false\nclips tone\nloop true\ndo start stop self\n");
    m.setEvents(f.events);
    m.setSnapshots(f.snapshots);
    Handle h = m.play2D("main");
    run(m, 4);
    CHECK(sounding(m, "layer") == 1 && sounding(m, "later") == 0 && m.snapshot("quiet"));
    run(m, 40);
    CHECK(sounding(m, "later") == 1);
    m.stop(h);
    run(m, 4);
    CHECK(sounding(m, "layer") == 0 && sounding(m, "tail") == 1 && !m.snapshot("quiet"));
    CHECK(sounding(m, "later") == 1); // it had begun, and goes on

    // A start action that still waits goes with its sound
    m.stopAll();
    run(m, 2);
    CHECK(sounding(m, "tail") == 0); // stopping everything starts nothing
    h = m.play2D("main");
    run(m, 4);
    m.stop(h);
    run(m, 60);
    CHECK(sounding(m, "later") == 0);

    m.stopAll();
    m.play2D("layer");
    m.play2D("layer");
    run(m, 2);
    m.play2D("hush");
    run(m, 4);
    CHECK(sounding(m, "layer") == 0);

    // "stop" of its own name leaves the newest one
    m.stopAll();
    const Handle first = m.play2D("self");
    run(m, 4);
    const Handle second = m.play2D("self");
    run(m, 4);
    CHECK(!m.playing(first) && m.playing(second));
}

// A sound that is over takes what stays with it
void testActionsFinish() {
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents(parsed("event once\nspatial false\nclips tone\ndo start play bed with\ndo start play after after 2\n\n"
                       "event bed\nspatial false\nclips tone\nloop true\n\nevent after\nspatial false\nclips tone\nloop true\n")
                    .events);
    const Handle h = m.play2D("once");
    run(m, 10);
    CHECK(sounding(m, "bed") == 1);
    run(m, 80); // the tone is a second long
    CHECK(!m.playing(h) && sounding(m, "bed") == 0 && sounding(m, "after") == 0);
    run(m, 60);
    CHECK(sounding(m, "after") == 1); // it was over by itself: what waits still comes
}

} // namespace

void actionTests() {
    CHECK(writeWav("mkaudio_a_tone.wav", 1.0, 500.0));
    testActionLines();
    testActionChecks();
    testActionsPlay();
    testActionsFinish();
    std::remove("mkaudio_a_tone.wav");
}
