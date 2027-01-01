// What the tool keeps by the name of an event, through undo, redo and a reload (tool/ToolState.h), its edits of effects and snapshots (tool/Mixing.h), markers (tool/Markers.h), music (tool/MusicEdit.h), space (tool/Space.h), and its files in the user's folder (tool/UserStore.h)
#include "TestKit.h"

#include "../tool/Dialogue.h"
#include "../tool/GameSession.h"
#include "../tool/Markers.h"
#include "../tool/Mixing.h"
#include "../tool/MusicEdit.h"
#include "../tool/Shipping.h"
#include "../tool/Space.h"
#include "../tool/SynthEdit.h"
#include "../tool/Clipboard.h"
#include "../tool/ToolState.h"
#include "../tool/Uses.h"
#include "../tool/UserStore.h"
#include "../tool/VoiceProgram.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

using namespace mkaudio;
using namespace mkaudio::tool;

namespace {

std::vector<EventDef> events(const std::vector<std::string>& names) {
    std::vector<EventDef> out(names.size());
    for (size_t i = 0; i < names.size(); ++i) out[i].name = names[i];
    return out;
}

// Where the project names a sound, and renaming it there: data files are changed, game code is only listed
void testNameUses() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mkaudio_uses_test";
    fs::remove_all(root);
    fs::create_directories(root / "assets" / "scenes");
    fs::create_directories(root / "app");
    const auto put = [&](const char* file, const char* text) { std::ofstream(root / file, std::ios::binary) << text; };
    const auto get = [&](const char* file) {
        std::string out;
        uses::read(root / file, out);
        return out;
    };
    put("assets/game.feedback", "on hit\n  sound hit\n  sound hit_big\n  effect hit\n# sound hit\n");
    put("assets/ui.ui", "sound press hit\n");
    put("assets/scenes/a.scene", "field door.sound hit\nfield door.name hit\nopenSound hit\n");
    put("app/Game.cpp", "// play(\"hit\")\nctx.audio.play(\"hit\", pos);\n");
    const std::string project = root.string();
    const std::vector<NameUse> found = findNameUses(project, UseKind::Event, "hit");
    CHECK(found.size() == 5);
    CHECK(std::count_if(found.begin(), found.end(), [](const NameUse& u) { return u.data; }) == 4);
    CHECK(findNameUses(project, UseKind::Snapshot, "hit").size() == 1); // code only
    CHECK(renameNameUses(project, found, "hit", "thud").empty());
    CHECK(get("assets/game.feedback") == "on hit\n  sound thud\n  sound hit_big\n  effect hit\n# sound hit\n");
    CHECK(get("assets/ui.ui") == "sound press thud\n");
    CHECK(get("assets/scenes/a.scene") == "field door.sound thud\nfield door.name hit\nopenSound thud\n");
    CHECK(get("app/Game.cpp").find("\"hit\", pos") != std::string::npos);
    fs::remove_all(root);
}

// Where the check looks for the names the code plays
void testCodeFolders() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mkaudio_code_test";
    fs::remove_all(root);
    const auto put = [&](const char* file, const char* text) {
        fs::create_directories((root / file).parent_path());
        std::ofstream(root / file, std::ios::binary) << text;
    };
    put("CMakeLists.txt", "");
    put("source/app/Game.cpp", "ctx.audio.stinger(\"stinger\");\n"); // a project made from a template
    put("modules/audio/src/Audio.cpp", "play(\"step\");\n");
    put("modules/audio/tests/AudioTests.cpp", "engine.say2D(\"middle\");\n");
    EventFile file;
    file.events = events({"stinger", "step"});
    CheckOptions options;
    codeOptions(root, codeFolders(root), file, options);
    const PlayedCheck played = checkPlayed(file, options.played);
    CHECK(played.unknown.empty());
    CHECK(played.never.empty());
    fs::remove_all(root);
}

// Events to the clipboard and into another project, with what they need and their clip files
void testClipboard() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mkaudio_clipboard_test";
    fs::remove_all(root);
    fs::create_directories(root / "a" / "assets" / "sounds");
    fs::create_directories(root / "b" / "assets" / "sounds");
    std::ofstream(root / "a" / "assets" / "sounds" / "hit.wav", std::ios::binary) << "abc";
    std::ofstream(root / "a" / "assets" / "sounds" / "own.wav", std::ios::binary) << "mine";
    std::ofstream(root / "b" / "assets" / "sounds" / "own.wav", std::ios::binary) << "theirs";
    EventFile a;
    CHECK(parseEvents("@format audio-events 2\nmixbus weapons\nparent sfx\nevent hit\nclips sounds/hit.wav sounds/own.wav sounds/gone.wav\nbus weapons\nevent both\nclips event:hit\nevent other\nclips sounds/hit.wav\n", a));
    const std::string text = copyEvents(a, {"both"}, (root / "a").string());
    EventFile b;
    CHECK(parseEvents("@format audio-events 2\nevent hit\n", b));
    Pasted result;
    CHECK(!pasteEvents(b, "some text", root / "b" / "assets", result));
    CHECK(pasteEvents(b, text, root / "b" / "assets", result));
    CHECK(result.events == (std::vector<std::string>{"hit_2", "both"}));
    CHECK(b.events.size() == 3);
    CHECK(b.events.back().clips.front().name == "event:hit_2");
    CHECK(b.buses.size() == 1 && b.buses.front().name == "weapons");
    CHECK(result.clipsCopied == 1);
    CHECK(fs::exists(root / "b" / "assets" / "sounds" / "hit.wav"));
    CHECK(result.different == std::vector<std::string>{"sounds/own.wav"});
    CHECK(result.missing == std::vector<std::string>{"sounds/gone.wav"});
    fs::remove_all(root);
}

void testSelection() {
    using Names = std::vector<std::string>;
    // Z was duplicated, X and Y below it selected, and the undo takes the copy away
    Names also{"X"};
    CHECK(carrySelection(events({"Z", "X", "Y", "W"}), "Y", 3, also) == 2 && also == Names{"X"});
    // ...and the redo brings it back
    CHECK(carrySelection(events({"Z", "Z_copy", "X", "Y", "W"}), "Y", 2, also) == 3 && also == Names{"X"});
    // The primary one is gone: another selected one, never a neighbor
    also = {"X", "V"};
    CHECK(carrySelection(events({"Z", "X", "V", "W"}), "Y", 3, also) == 2 && also == Names{"X"});
    // A reload without two of them
    also = {"X", "Z"};
    CHECK(carrySelection(events({"Y", "Z"}), "Y", 3, also) == 0 && also == Names{"Z"});
    // One alone and gone: what is at its place
    also = {};
    CHECK(carrySelection(events({"Z", "X"}), "Y", 2, also) == 1);
    CHECK(carrySelection(events({"A", "B", "C"}), "Y", 1, also) == 1);
    CHECK(carrySelection(events({}), "Y", 1, also) == -1);
    CHECK(carrySelection(events({"A"}), "", -1, also) == -1);
}

void change(Versions& v, const std::string& event, const std::string& text) {
    v.add(event, {.event = {}, .time = {}, .text = "first of " + event, .summary = {}}, {.event = {}, .time = {}, .text = text, .summary = {}});
}
std::string last(const Versions& v, const std::string& event) { return v.of(event) ? v.of(event)->back().text : std::string("-"); }

void testRenames() {
    Versions v;
    change(v, "a", "a1");
    change(v, "gone", "g1");
    const size_t bytes = v.bytes();
    v.commit("0", "1"); // no rename in it
    CHECK(v.of("a")->size() == 2);

    // "gone" is deleted (1 to 2), then a gets its name (2 to 3)
    v.renamed("a", "gone");
    v.commit("2", "3");
    CHECK(last(v, "gone") == "a1" && !v.of("a"));
    change(v, "gone", "a2");
    std::vector<Renamed> done = v.step("4", "3"); // an undo of something else
    CHECK(done.empty() && last(v, "gone") == "a2");
    done = v.step("3", "2");
    CHECK(done.size() == 1 && done[0].from == "gone" && done[0].to == "a");
    CHECK(last(v, "a") == "a2" && last(v, "gone") == "g1");
    CHECK(v.step("2", "1").empty() && last(v, "gone") == "g1"); // the deleted one is back, with its own
    done = v.step("2", "3");
    CHECK(done.size() == 1 && done[0].from == "a" && last(v, "gone") == "a2" && !v.of("a"));
    CHECK(v.step("2", "3").empty() && last(v, "gone") == "a2"); // done already
    v.step("3", "2");
    CHECK(v.bytes() == bytes + 2);

    // Twice in one step, and one that is taken back before it became a step
    v.renamed("a", "b");
    v.renamed("b", "c");
    v.commit("2", "5");
    CHECK(last(v, "c") == "a2");
    v.renamed("c", "d");
    done = v.step("5", "2");
    CHECK(done.size() == 3 && done[0].from == "d" && done[1].from == "c" && done[2].from == "b" && done[2].to == "a" && last(v, "a") == "a2" && !v.of("d"));

    // A new event with the name of a deleted one
    v.created("gone");
    v.commit("2", "6");
    CHECK(!v.of("gone"));
    change(v, "gone", "new");
    CHECK(v.step("6", "2").empty() && last(v, "gone") == "g1");
    CHECK(v.step("2", "6").empty() && last(v, "gone") == "new");
}

void testRunningGames() {
    using S = PreviewState;
    CHECK(playNeeds(true, {S::On, S::Off, S::NoAnswer}) == PlayNeeds::Wait);
    for (const S s : {S::Old, S::Taken, S::Refused, S::TooLarge}) CHECK(playNeeds(true, {S::On, s}) == PlayNeeds::Save);
    CHECK(playNeeds(false, {S::On}) == PlayNeeds::Save);
    CHECK(takenByAnother("another tool is previewing") && !takenByAnother("no preview") && !takenByAnother(""));
}

std::string bytesOf(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::stringstream out;
    out << in.rdbuf();
    return out.str();
}

void testUserStore() {
    namespace fs = std::filesystem;
    const fs::path file = "tool_state_kept.txt";
    fs::remove_all(file);
    CHECK(readKept(file, "/a") && readKept(file, "/a")->empty()); // not there: nothing kept yet
    CHECK(writeKept(file, "/a", {"one", "two"}) && writeKept(file, "/b", {"three"}) && writeKept(file, "/a", {"four"}));
    CHECK(*readKept(file, "/a") == std::vector<std::string>{"four"} && *readKept(file, "/b") == std::vector<std::string>{"three"});
    CHECK(bytesOf(file) == "project /b\nthree\nproject /a\nfour\n");
    fs::remove(file);
    // Something that is there and can't be read as a file
    fs::create_directory(file);
    CHECK(!readKept(file, "/a") && !writeKept(file, "/a", {"five"}) && fs::is_directory(file) && !fs::exists("tool_state_kept.txt.new"));
    fs::remove(file);
}

EventFile mixFile() {
    EventFile file;
    CHECK(parseEvents("@format audio-events 3\n\nmixbus weapons\nparent sfx\nvolume 0.5\nsend hall 0.25\neffect glue compressor\neffect grit distortion\ngrit.drive 6\n\n"
                      "mixbus hall\neffect verb reverb\n\nmixbus ui.menu\nparent ui\nsend hall 0.1\n\n"
                      "event gun\nbus weapons\nclips a.wav\n\n"
                      "snapshot under\nset weapons grit.drive 0\nset weapons send.hall 0.8\n",
                      file));
    return file;
}

std::string setLine(const SnapshotDef& s, const char* bus, const char* what) {
    for (const SnapshotSet& x : s.sets)
        if (x.bus == bus && x.what == what) return std::to_string(x.value).substr(0, 4);
    return "none";
}

void testStrips() {
    EventFile file = mixFile();
    std::string order;
    for (const Strip& s : strips(file)) order += s.name + (s.back ? "* " : " ");
    CHECK(order == "music sfx weapons ui ui.menu voice hall* master ");
    CHECK(canSend(file, "sfx", "hall") && !canSend(file, "hall", "weapons") && !canSend(file, "master", "hall") && canSend(file, "weapons", "sfx"));
    CHECK(!canSend(file, "sfx", "weapons") && !canSend(file, "hall", "ui.menu") && !canSend(file, "hall", "hall"));
    file.events[0].bus = "hall"; // something plays on it: no return
    CHECK(!isReturn(file, "hall"));
    busIn(file, "weapons")->parent = "hall"; // a circle through the send ends all the same
    busIn(file, "hall")->parent = "weapons";
    CHECK(strips(file).size() == 8 && strips(file).back().name == "master");
}

void testMoveEffects() {
    EventFile file = mixFile();
    std::string id = "grit";
    CHECK(moveEffect(file, "weapons", id, "weapons", 0, false) && id == "grit" && busIn(file, "weapons")->effects[0].id == "grit");
    CHECK(moveEffect(file, "weapons", id, "weapons", 2, false) && busIn(file, "weapons")->effects[1].id == "grit"); // to the end of the same one
    CHECK(moveEffect(file, "weapons", id, "weapons", 0, true) && id != "grit" && busIn(file, "weapons")->effects.size() == 3); // a copy has its own name
    id = "grit";
    CHECK(moveEffect(file, "weapons", id, "music", 0, false) && busIn(file, "music")->effects.size() == 1 && valueOf(busIn(file, "music")->effects[0], "drive") == 6.0f);
    CHECK(setLine(file.snapshots[0], "music", "grit.drive") == "0.00" && setLine(file.snapshots[0], "weapons", "grit.drive") == "none"); // its set went along
    renameEffect(file, "music", "grit", "dirt");
    CHECK(setLine(file.snapshots[0], "music", "dirt.drive") == "0.00");
    removeEffect(file, "music", "dirt");
    CHECK(file.snapshots[0].sets.size() == 1 && busIn(file, "music")->effects.empty());
    busIn(file, "hall")->effects.resize(kMaxBusEffects);
    id = "glue";
    CHECK(!moveEffect(file, "weapons", id, "hall", 0, false) && effectIn(busIn(file, "weapons")->effects, "glue")); // no room: it stays
}

void testFreeOrder() {
    EventFile file = mixFile();
    BusDef& b = *busIn(file, "weapons");
    b.eqLow = 3.0f, b.compressor = true, b.compRatio = 8.0f, b.sidechain = "voice", b.echoTime = 0.2f, b.limiter = b.reverb = true;
    file.snapshots[0].sets.push_back({"weapons", "compRatio", 2.0f});
    CHECK(fixedToFree(b) == 3 && freeOrder(file, "weapons"));
    std::string order;
    for (const EffectDef& d : b.effects) order += d.id + " ";
    CHECK(order == "eq comp echo glue grit " && fixedToFree(b) == 0 && b.limiter && b.reverb && b.sidechain.empty());
    CHECK(valueOf(b.effects[0], "eqLow") == 3.0f && valueOf(b.effects[1], "ratio") == 8.0f && b.effects[1].sidechain == "voice" && valueOf(b.effects[2], "time") == 0.2f);
    CHECK(setLine(file.snapshots[0], "weapons", "comp.ratio") == "2.00");
    CHECK(!freeOrder(file, "weapons") && !freeOrder(file, "music")); // nothing more to do
    const std::string text = writeEvents(file);
    EventFile again;
    CHECK(parseEvents(text, again) && writeEvents(again) == text);
    // A snapshot that turns the echo off still does, and one with another time has that time
    file = mixFile();
    busIn(file, "hall")->echoTime = 0.2f;
    file.snapshots[0].sets.push_back({"hall", "echoTime", 0.0f});
    file.snapshots.push_back({});
    file.snapshots[1].name = "slow";
    file.snapshots[1].sets.push_back({"hall", "echoTime", 0.5f});
    CHECK(freeOrder(file, "hall") && setLine(file.snapshots[0], "hall", "echo.on") == "0.00" && setLine(file.snapshots[0], "hall", "echo.time") == "none");
    CHECK(setLine(file.snapshots[1], "hall", "echo.time") == "0.50" && setLine(file.snapshots[1], "hall", "echo.on") == "none");
}

// "Set from here": values go into the snapshot, all else into the bus, and what the bus had stays
void testRecord() {
    EventFile file = mixFile();
    SnapshotDef& s = file.snapshots[0];
    BusDef base = *busIn(file, "weapons");
    const BusDef shown = withSnapshot(base, s);
    CHECK(shown.volume == 0.5f && valueOf(shown.effects[1], "drive") == 0.0f && shown.sends[0].amount == 0.8f);
    BusDef edited = shown;
    edited.volume = 0.25f, edited.eqHigh = -12.0f, edited.sends[0].amount = 1.0f, edited.effects[0].on = false, edited.parent = "ui";
    edited.effects.push_back(defaultEffect(EffectKind::Echo));
    edited.effects.back().id = "echo";
    std::swap(edited.effects[0], edited.effects[1]);
    recordEdit(base, s, shown, edited);
    CHECK(base.volume == 0.5f && base.eqHigh == 0.0f && base.sends[0].amount == 0.25f && base.parent == "ui" && base.effects.size() == 3);
    CHECK(base.effects[0].id == "grit" && valueOf(base.effects[0], "drive") == 6.0f && base.effects[1].on);
    CHECK(s.buses.size() == 1 && s.buses[0].volume == 0.5f && setLine(s, "weapons", "eqHigh") == "-12." && setLine(s, "weapons", "send.hall") == "1.00" &&
          setLine(s, "weapons", "glue.on") == "0.00" && setLine(s, "weapons", "grit.drive") == "0.00" && setLine(s, "weapons", "echo.time") == "none");
    // A new name keeps the values of the bus
    const BusDef before = withSnapshot(base, s);
    edited = before;
    edited.effects[0].id = "dirt";
    recordEdit(base, s, before, edited);
    CHECK(base.effects[0].id == "dirt" && valueOf(base.effects[0], "drive") == 6.0f);
    // Two rows for one bus multiply: the fader is where it was put all the same
    s.buses = {{"weapons", 0.5f, 0.0f}, {"music", 0.7f, 0.0f}, {"weapons", 0.0f, 800.0f}};
    const BusDef twice = withSnapshot(base, s);
    edited = twice;
    edited.volume = 0.25f;
    recordEdit(base, s, twice, edited);
    CHECK(twice.volume == 0.0f && withSnapshot(base, s).volume == 0.25f && s.buses.size() == 3 && s.buses[1].volume == 0.7f && s.buses[2].lowpass == 800.0f);
    // The echo of a bus that has none stays off, as in the mixer
    s.sets.push_back({"weapons", "echoTime", 0.3f});
    CHECK(withSnapshot(base, s).echoTime == 0.0f);
    base.echoTime = 0.1f;
    CHECK(withSnapshot(base, s).echoTime == 0.3f);
}

void testDropBus() {
    EventFile file = mixFile();
    SnapshotDef& s = file.snapshots[0];
    s.buses = {{"weapons", 0.5f, 0.0f}, {"music", 0.5f, 0.0f}};
    s.sets.push_back({"weapons", "eqLow", 3.0f});
    s.sets.push_back({"music", "eqLow", 3.0f});
    dropBus(file, "weapons");
    CHECK(!busIn(file, "weapons") && s.sets.size() == 1 && s.sets[0].bus == "music" && s.buses.size() == 1 && s.buses[0].bus == "music");
    // A standard bus stays, and so do its own numbers
    makeBus(file, "music").effects.push_back(defaultEffect(EffectKind::Echo));
    busIn(file, "music")->effects[0].id = "echo";
    s.sets.push_back({"music", "echo.mix", 0.5f});
    dropBus(file, "music");
    CHECK(s.sets.size() == 1 && s.sets[0].what == "eqLow" && s.buses.size() == 1);
    // An output preset with nothing left goes, one that sets more stays. An empty snapshot of the user isn't touched
    bool limiter = false;
    addOutput(file, OutputTemplate::Night, limiter);
    addOutput(file, OutputTemplate::Tv, limiter);
    file.snapshots[2].sets.push_back({"master", "eqLow", -3.0f});
    file.snapshots.push_back({});
    file.snapshots.back().name = "empty";
    file.snapshots.back().output = true;
    dropBus(file, "master");
    CHECK(file.snapshots.size() == 3 && file.snapshots[0].name == "under" && file.snapshots[1].name == "tv" && file.snapshots[1].sets.size() == 1 && file.snapshots[2].name == "empty");
}

void testDropOutput() {
    EventFile file = mixFile();
    bool limiter = false;
    for (int i = 0; i < 6; ++i) { // the effects go with it, so there is always room
        CHECK(addOutput(file, OutputTemplate::Night, limiter) == "night" && busIn(file, "master")->effects.size() == 2 && effectIn(busIn(file, "master")->effects, "night"));
        dropSnapshot(file, "night");
        CHECK(busIn(file, "master")->effects.empty() && file.snapshots.size() == 1);
    }
    // One that is on, or that another snapshot names, stays
    addOutput(file, OutputTemplate::Night, limiter);
    addOutput(file, OutputTemplate::Tv, limiter);
    std::vector<EffectDef>& effects = busIn(file, "master")->effects;
    effectIn(effects, "night")->on = true;
    file.snapshots[0].sets.push_back({"master", "nighteq.eqLow", -8.0f});
    dropSnapshot(file, "night");
    CHECK(effects.size() == 4 && file.snapshots.size() == 2);
    dropSnapshot(file, "tv");
    CHECK(effects.size() == 2 && effects[0].id == "night" && effects[1].id == "nighteq");
    dropSnapshot(file, "under"); // no output preset: the bus isn't touched
    CHECK(effects.size() == 2 && file.snapshots.empty());
}

void testOutputs() {
    EventFile file = mixFile();
    bool limiter = false;
    CHECK(addOutput(file, OutputTemplate::Night, limiter) == "night" && limiter && busIn(file, "master")->limiter);
    CHECK(addOutput(file, OutputTemplate::Tv, limiter) == "tv" && !limiter && busIn(file, "master")->effects.size() == 4);
    const BusDef heard = withSnapshot(*busIn(file, "master"), file.snapshots[1]);
    CHECK(!busIn(file, "master")->effects[0].on && heard.effects[0].on && heard.effects[1].on && !heard.effects[2].on);
    CHECK(addOutput(file, OutputTemplate::Night, limiter) == "night_2" && addOutput(file, OutputTemplate::Tv, limiter) == "tv_2" && addOutput(file, OutputTemplate::Night, limiter).empty());
    CHECK(hdrBus(file, "weapons").empty());
    makeBus(file, "sfx").hdrWindow = 30.0f;
    CHECK(hdrBus(file, "weapons") == "sfx" && hdrBus(file, "voice").empty());
    CHECK(faderGain(0.0f) == 1.0f && faderGain(-60.0f) == 0.0f && toDb(faderGain(12.0f)) > 11.9f);
}

void testMarkers() {
    const auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    MusicDef d;
    d.bpm = 120.0f;
    d.offset = 0.25f;
    CHECK(near(nearestBeat(d, 1.3), 1.25) && near(nearestBeat(d, 1.6), 1.75) && near(nearestBeat(d, 0.3), 0.25));
    CHECK(near(nearestBeat(d, 0.2), 0.25) && near(nearestBeat(d, 0.05), 0.0)); // in the pickup: the first beat, or the start
    d.markers = {{"b", 2.0f}, {"a", 1.0f}, {"marker", 2.0f}};
    CHECK(byTime(d.markers) == std::vector<int>({1, 0, 2}));
    CHECK(freeMarker(d, "marker") == "marker_2" && freeMarker(d, "drop") == "drop");

    // Without a timeline a marker counts what plays of the clip
    EventDef e;
    e.name = "x";
    NodeDef clip;
    clip.id = "hit";
    clip.clip.name = "hit.wav";
    clip.from = 0.5f, clip.pitch = 2.0f;
    e.nodes = {clip};
    const auto plain = spanOf(e, e.nodes[0]);
    CHECK(plain && near(plain->inFile(1.0), 1.5) && near(plain->inEvent(1.5), 1.0));
    // On a track it counts the timeline: the clip starts at 2 and plays twice as fast
    NodeDef track;
    track.id = "steps";
    track.kind = NodeKind::Track;
    e.nodes = {track, clip};
    e.nodes[1].in = "steps", e.nodes[1].at = 2.0f;
    const auto timed = spanOf(e, e.nodes[1]);
    CHECK(timed && near(timed->inFile(2.5), 1.5) && near(timed->inEvent(1.5), 2.5));
    // The end part plays beside it
    e.nodes[1].in.clear(), e.nodes[1].part = Part::End;
    CHECK(!spanOf(e, e.nodes[1]));

    CHECK(markerIn("hit at 3.20 s") == "hit" && markerIn("step_1") == "step_1" && markerIn("").empty());
}

void testNameHeader() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "mkaudio_header_test", file = dir / "generated" / "sounds.h";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    CHECK(headerState(file, "a\nb\n") == HeaderState::Missing);
    CHECK(writeHeader(file, "a\nb\n") && headerState(file, "a\nb\n") == HeaderState::Same);
    CHECK(headerState(file, "a\r\nb\r\n") == HeaderState::Same && headerState(file, "a\n") == HeaderState::Differs); // line ends don't count
    const auto before = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
    std::filesystem::last_write_time(file, before, ec);
    const auto written = std::filesystem::last_write_time(file, ec);
    CHECK(writeHeader(file, "a\nb\n") && std::filesystem::last_write_time(file, ec) == written); // the same: it isn't touched
    CHECK(writeHeader(file, "c\n") && headerState(file, "c\n") == HeaderState::Same);
    CHECK(!writeHeader(dir, "c\n")); // a folder
    std::filesystem::remove_all(dir, ec);
}

void testMusicBars() {
    const auto near = [](double a, double b) { return std::fabs(a - b) < 1e-5; };
    MusicDef d;
    d.bpm = 120.0f, d.offset = 0.5f; // bars of 2 s from 0.5
    CHECK(near(nearestBar(d, 2.4), 2.5) && near(nearestBar(d, 0.1), 0.0) && near(nearestBeat(d, 2.8), 3.0));
    // At 5.5 s, one second into the third bar, 3/4 at 60: that bar ends early and still counts
    TempoDef slow;
    slow.at = 5.5f, slow.bpm = 60.0f, slow.beats = 3;
    d.tempos = {slow};
    const std::vector<TempoPart> map = tempoMap(d);
    CHECK(map.size() == 2 && map[1].bar == 3 && map[1].beats == 3 && near(map[1].beat, 1.0));
    CHECK(near(nearestBar(d, 5.3), 5.5) && near(nearestBar(d, 8.0), 8.5) && near(nearestBeat(d, 7.4), 7.5));
    // One without beats keeps them; one that goes back in time isn't used
    TempoDef fast, back;
    fast.at = 11.5f, fast.bpm = 180.0f;
    back.at = 3.0f, back.bpm = 90.0f;
    d.tempos = {slow, fast, back};
    CHECK(tempoMap(d).size() == 3 && tempoMap(d)[2].beats == 3 && tempoMap(d)[2].bar == 5);
}

void testMusicSections() {
    const auto near = [](double a, double b) { return std::fabs(a - b) < 1e-5; };
    MusicDef d;
    d.name = "battle";
    d.loop = true, d.loopStart = 8.0f;
    useSections(d);
    CHECK(d.sections.size() == 2 && d.sections[0].name == "intro" && d.sections[1].name == "main");
    CHECK(d.jumps.size() == 1 && d.jumps[0].from == "main" && d.jumps[0].to == "main" && d.jumps[0].at == "end" && d.jumps[0].conditions.empty());
    CHECK(near(sectionEnd(d, 0, 40.0), 8.0) && near(sectionEnd(d, 1, 40.0), 40.0));
    CHECK(sectionAt(d, 3.0, 40.0) == 0 && sectionAt(d, 8.0, 40.0) == 1 && sectionAt(d, 40.0, 40.0) == -1);
    MusicDef once;
    once.loop = false;
    useSections(once);
    CHECK(once.sections.size() == 1 && once.jumps.empty()); // it ends, as before

    // The second half is where the section ends now, so its jump at the end goes there. One at a bar can come in both halves
    JumpDef early;
    early.from = "main", early.to = "intro", early.at = "bar";
    d.jumps.push_back(early);
    CHECK(splitSection(d, 24.0, 40.0) == "section" && d.sections.size() == 3 && d.jumps.size() == 3);
    CHECK(d.jumps[0].at == "end" && d.jumps[0].from == "section" && d.jumps[0].to == "main");
    CHECK(d.jumps[1].at == "bar" && d.jumps[1].from == "main" && d.jumps[2].at == "bar" && d.jumps[2].from == "section" && d.jumps[2].to == "intro");
    CHECK(near(sectionEnd(d, 1, 40.0), 24.0) && splitSection(d, 24.0, 40.0).empty());

    // Borders of sections that touch move together, and no section disappears
    moveSectionEnd(d, 0, 10.0, 40.0);
    CHECK(near(d.sections[0].to, 10.0) && near(d.sections[1].from, 10.0));
    moveSectionStart(d, 1, 30.0, 40.0);
    CHECK(d.sections[1].from < 24.0f && d.sections[0].to == d.sections[1].from);
    moveSectionEnd(d, 2, 36.0, 40.0);
    CHECK(near(d.sections[2].to, 36.0));
    moveSection(d, 2, 100.0, 40.0);
    CHECK(near(d.sections[2].from, 28.0) && near(d.sections[2].to, 40.0));

    CHECK(freeSection(d, "intro") == "intro_2" && freeSection(d, "end") == "end_2" && freeMarker(d, "same") == "same_2" && reservedInMusic("none") && !reservedInMusic("main"));
    std::vector<int> items{1, 2, 3, 4};
    moveItem(items, 0, 2);
    CHECK(items == std::vector<int>({2, 3, 1, 4}));
    moveItem(items, 3, 0);
    CHECK(items == std::vector<int>({4, 2, 3, 1}));
}

void testMusicRenames() {
    std::vector<MusicDef> music(4);
    music[0].name = "boss", music[1].name = "boss.phase2", music[2].name = "calm", music[3].name = "list";
    SectionDef a, b;
    a.name = "a", b.name = "phase2", b.from = 8.0f;
    music[0].sections = {a, b};
    music[0].markers = {{"drop", 2.0f}};
    JumpDef j;
    j.from = "a", j.to = "phase2", j.at = "drop";
    music[0].jumps = {j};
    EnterDef track, section, marker, any;
    track.from = "boss.phase2"; // the track of that name, not the section
    section.from = "boss.a";
    marker.from = "boss", marker.at = "drop";
    any.from = "*", any.at = "drop";
    music[2].enters = {track, section, marker, any};
    music[3].tracks = {"calm", "boss"};
    CHECK(enterFrom(music, "boss.phase2") == std::pair(std::string("boss.phase2"), std::string()) && enterFrom(music, "boss.a") == std::pair(std::string("boss"), std::string("a")));

    renameSection(music, 0, "a", "intro");
    renameMarker(music, 0, "drop", "hit");
    CHECK(music[0].jumps[0].from == "intro" && music[0].jumps[0].at == "hit" && music[2].enters[1].from == "boss.intro" && music[2].enters[2].at == "hit" && music[2].enters[3].at == "drop");
    renameTrack(music, "boss", "king");
    CHECK(music[0].name == "king" && music[2].enters[0].from == "boss.phase2" && music[2].enters[1].from == "king.intro" && music[2].enters[2].from == "king");
    CHECK(music[3].tracks == std::vector<std::string>({"calm", "king"}));
    removeSection(music, 0, "intro");
    CHECK(music[0].sections.size() == 1 && music[0].jumps.empty() && music[2].enters.size() == 3);
}

void testMusicStems() {
    MusicDef d;
    d.stems = {{"music/bass.wav", {}}, {"music/drums.wav", {}}, {"other/bass.wav", {}}};
    d.stemParam = "tension";
    CHECK(ownStems(d) && d.stems.empty() && d.stemParam.empty() && d.stemItems.size() == 3);
    CHECK(d.stemItems[0].name == "bass" && d.stemItems[1].name == "drums" && d.stemItems[2].name != "bass");
    // The first always plays, the second comes in over the first half of the range, the third over the second
    CHECK(d.params.size() == 1 && d.params[0].name == "tension" && d.curves.size() == 2 && d.curves[0].target == "drums.volume");
    CHECK(curveValue(d.curves[0].points, 0.25f) == 0.5f && curveValue(d.curves[0].points, 0.5f) == 1.0f);
    CHECK(curveValue(d.curves[1].points, 0.5f) == 0.0f && curveValue(d.curves[1].points, 1.0f) == 1.0f);

    renameStem(d, "drums", "beat");
    renameMusicParam(d, "tension", "threat");
    CHECK(d.stemItems[1].name == "beat" && d.curves[0].target == "beat.volume" && d.curves[0].from == "threat");
    StemGroupDef outer, inner;
    outer.name = "all", inner.name = "low", inner.in = "all";
    d.groups = {outer, inner};
    d.stemItems[0].in = "low";
    CHECK(insideGroup(d, "low", "all") && !insideGroup(d, "all", "low"));
    renameStemGroup(d, "low", {}); // gone: what was in it moves up
    CHECK(d.groups.size() == 1 && d.stemItems[0].in == "all");
    renameStem(d, "beat", {});
    CHECK(d.stemItems.size() == 2 && d.curves.size() == 1);

    MusicDef odd;
    odd.stems = {{"a.wav", {}}, {"b.wav", {}}};
    odd.stemParam = "two words"; // can't be declared: nothing changes
    CHECK(!ownStems(odd) && odd.stems.size() == 2);

    ParamDef p;
    p.name = "threat";
    p.states = {{"calm", 0.0f}, {"boss", 1.0f}};
    CHECK(conditionText(newCondition(p)) == "threat = calm");
    p.states.clear();
    CHECK(conditionText(newCondition(p)) == "threat >= 0.5");

    // Without its parameter a jump keeps the condition: else the music would leave at the next bar
    MusicDef lost;
    CurveDef turns;
    turns.from = "threat", turns.target = "bass.volume";
    JumpDef j;
    j.from = "main", j.to = "boss", j.conditions = {newCondition(p)};
    lost.params = {p}, lost.curves = {turns}, lost.jumps = {j};
    renameMusicParam(lost, "threat", {});
    CHECK(lost.curves.empty() && lost.jumps.size() == 1 && lost.jumps[0].conditions.size() == 1 && lost.jumps[0].conditions[0].param == "threat");
}

void testCone() {
    EventDef e;
    CHECK(!hasCone(e) && coneOutside(e, 180.0f) == 0.0f);
    setConeAngle(e, false, 90.0f);
    setConeAngle(e, true, 180.0f);
    CHECK(coneOutside(e, 45.0f) == 0.0f && coneOutside(e, 67.5f) == 0.5f && coneOutside(e, -67.5f) == 0.5f && coneOutside(e, 90.0f) == 1.0f);
    setConeAngle(e, true, 40.4f); // takes the inner one along
    CHECK(e.coneOuter == 40.0f && e.coneInner == 40.0f && coneOutside(e, 20.0f) == 0.0f && coneOutside(e, 21.0f) == 1.0f && coneOutside(e, -21.0f) == 1.0f && coneOutside(e, -20.0f) == 0.0f);
    setConeAngle(e, false, 500.0f);
    CHECK(e.coneInner == kWidestCone && e.coneOuter == kWidestCone && hasCone(e)); // still a cone: only its checkbox takes it away
    setConeAngle(e, true, 360.0f);
    CHECK(e.coneOuter == 360.0f);
}

void testDistanceCurves() {
    EventDef e;
    e.minDistance = 2.0f, e.maxDistance = 50.0f;
    CHECK(addDistanceCurve(e, "lowpass") && !addDistanceCurve(e, "lowpass"));
    CHECK(e.params.size() == 1 && e.params[0].source == ParamSource::Distance && e.params[0].max == 50.0f);
    CHECK(e.curves.size() == 1 && curveValue(e.curves[0].points, 2.0f) == 20000.0f && curveValue(e.curves[0].points, 50.0f) == 2500.0f);
    CHECK(addDistanceCurve(e, "flat") && e.params.size() == 1 && e.curves.size() == 2); // the same parameter
    CHECK(curveValue(e.curves[1].points, 0.0f) == 1.0f && curveValue(e.curves[1].points, 50.0f) == 0.0f);
    CHECK(addDistanceCurve(e, "send.hall") && e.curves[2].from == e.params[0].name);
}

void testWalls() {
    MaterialDef m;
    m.name = "wood", m.volume = 0.3f; // without a low-pass
    const Occlusion o = wallOf(m, 0.5f);
    CHECK(o.blocked == 0.5f && o.volume == 0.3f && o.lowpass == 0.0f);
    std::istringstream scene("entity wall\n  field surface wood\r\n\tfield surface \"thick glass\"\n  field surface wood\n  field surfaces x\n  field surface \n");
    std::vector<std::string> names;
    surfacesIn(scene, names);
    CHECK((names == std::vector<std::string>{"wood", "thick glass"}));

    const std::filesystem::path assets = std::filesystem::temp_directory_path() / "mkaudio_surfaces_test";
    std::error_code ec;
    std::filesystem::remove_all(assets, ec);
    std::filesystem::create_directories(assets / "prefabs", ec);
    std::ofstream(assets / "a.scene") << "entity wall\n  field surface wood\n";
    std::ofstream(assets / "prefabs" / "crate.prefab") << "entity crate\n  field surface metal\n";
    std::ofstream(assets / "notes.txt") << "field surface paper\n";
    CHECK((sceneSurfaces(assets) == std::vector<std::string>{"metal", "wood"}));
    std::filesystem::remove_all(assets, ec);
}

void testTimedText() {
    const std::vector<TextPiece> p = timedText("Stop there! {2.4} I said {player} stop.");
    CHECK(p.size() == 2 && p[0].text == "Stop there!" && p[1].at == 2.4f && p[1].text == "I said {player} stop.");
    CHECK(timedText(p) == "Stop there! {2.4} I said {player} stop.");
    CHECK(timedText(timedText("A {1.5}")) == "A {1.5}"); // hidden from there on
    CHECK(spokenText(p) == "Stop there! I said {player} stop.");
    CHECK(plainText(escapedText("a\nb\\n")) == "a\nb\\n");
    CHECK(storedText(" a \r\nb ") == "a \nb" && storedText("a\n") == "a\n");
    CHECK(textKey("sub.door-1") && !textKey("1a") && !textKey("a/b") && !textKey(""));
    const std::vector<TextPiece> todo = timedText("A {1.5} {todo}");
    CHECK(todo.size() == 2 && todo[1].missing && !todo[1].hidden() && timedText(todo) == "A {1.5} {todo}" && spokenText(todo) == "A");
}

void testStringsFile() {
    const std::string file = "@format strings 1\n# menu\nmenu.play = Play\nline.a = Old\nmenu.quit = Quit\n";
    CHECK(readTexts(file).at("line.a") == "Old");
    const std::string next = withTexts(file, {{"line.a", "New"}, {"line.b", "B"}});
    CHECK(next == "@format strings 1\n# menu\nmenu.play = Play\nline.a = New\nline.b = B\nmenu.quit = Quit\n");
    CHECK(withTexts(next, {{"line.b", std::nullopt}, {"line.a", "Old"}}) == file);
    CHECK(withTexts(file, {}) == file);
    CHECK(withTexts("a = 1\r\n", {{"line.x", "X"}}) == "a = 1\r\nline.x = X\r\n");
    CHECK(withTexts("", {{"line.x", "X"}}) == "@format strings 1\n\nline.x = X\n");
    Texts texts;
    texts["ko"]["line.a"] = "one\ntwo";
    CHECK(readNote("event x\n" + noteOf(texts)) == texts);
}

void testDialogueTable() {
    EventFile file;
    EventDef other;
    other.name = "door";
    other.clips.push_back({"sounds/door.wav", {}});
    file.events.push_back(other);
    Texts texts;
    const std::string csv = "id,dialogue,speaker,if,text.en,text.ko\n"
                            "guard.hurt,greet,guard,health < 0.3,Stop! {2.4} I said stop.,Meom {2.4} stop\n"
                            "guard.hi,greet,guard,,Hello,\n"
                            "guard.hi,greet,guard,,Again,\n"
                            "bad id,,,,x,\n";
    Table table;
    std::vector<TableNote> notes;
    std::string error;
    CHECK(readTable(csv, table, notes, error) && notes.empty());
    ImportPlan plan = planImport(file, texts, table);
    CHECK(plan.changes.size() == 2 && plan.notes.size() == 2 && plan.changes[0].kind == LineEdit::New);
    applyImport(file, texts, plan);
    CHECK(file.events.size() == 3 && file.events[1].name == "line.guard.hurt" && file.events[1].bus == "voice");
    const EventDef& hurt = file.events[1];
    CHECK(clipNames(hurt) == std::vector<std::string>{"voices/guard/guard.hurt.wav"});
    CHECK(hurt.conditions.size() == 1 && hurt.subtitle == "line.guard.hurt");
    CHECK(hurt.cues.size() == 1 && hurt.cues[0].language.empty() && hurt.cues[0].key == "line.guard.hurt.2");
    CHECK(texts["en"]["line.guard.hurt.2"] == "I said stop." && !texts["ko"].contains("line.guard.hi"));

    // A writer's round trip changes nothing
    const std::string out = csvText(tableOf(file, texts, {"en", "ko"}));
    CHECK(readTable(out, table, notes, error));
    CHECK(planImport(file, texts, table).changes.empty() && planImport(file, texts, table).notes.empty());

    // Other times in one language: each has its own. A line that is gone waits for its tick
    CHECK(readTable("id;text.ko\nguard.hurt;Meom {3} stop\n", table, notes, error));
    plan = planImport(file, texts, table);
    CHECK(plan.changes.size() == 2 && plan.changes[1].kind == LineEdit::Gone && !plan.changes[1].take);
    applyImport(file, texts, plan);
    CHECK(file.events.size() == 3 && file.events[1].cues.size() == 2 && !file.events[1].cues[0].language.empty());
    CHECK(piecesOf(file.events[1], texts, "ko")[1].at == 3.0f && piecesOf(file.events[1], texts, "en")[1].at == 2.4f);
    CHECK(!readTable("id,file\n\"a\n\",b\n\"c\n", table, notes, error));
    CHECK(std::string(tableError(error).text) == "line %s: a quote isn't closed" && tableError(error).detail == "4");
    CHECK(!*tableError("the table is empty").text);
    CHECK(!readTable("name\nx\n", table, notes, error) && !readTable("id\n\xFF\n", table, notes, error));
}

ImportPlan imported(EventFile& file, Texts& texts, const std::string& csv) {
    Table table;
    std::vector<TableNote> notes;
    std::string error;
    CHECK(readTable(csv, table, notes, error));
    ImportPlan plan = planImport(file, texts, table);
    applyImport(file, texts, plan);
    return plan;
}
const EventDef& eventNamed(const EventFile& file, const std::string& name) {
    static const EventDef none;
    for (const EventDef& e : file.events)
        if (e.name == name) return e;
    CHECK(false);
    return none;
}

// Two lines never share the key of a text
void testDialogueKeys() {
    EventFile file;
    Texts texts;
    imported(file, texts, "id,text.en\nguard.hi,One {1} Two {2} Three\nguard.hi.2,Other\n");
    const EventDef& hi = eventNamed(file, "line.guard.hi");
    CHECK(hi.cues.size() == 2 && hi.cues[0].key == "line.guard.hi.3" && hi.cues[1].key == "line.guard.hi.4");
    CHECK(texts["en"]["line.guard.hi.2"] == "Other" && texts["en"]["line.guard.hi.3"] == "Two" && texts["en"]["line.guard.hi.4"] == "Three");
    // The part was there first, and the line comes later
    EventFile later;
    Texts laterTexts;
    imported(later, laterTexts, "id,text.en\na,One {1} Two\n");
    imported(later, laterTexts, "id,text.en\na.2,Other\n");
    CHECK(laterTexts["en"]["line.a.2"] == "Two" && eventNamed(later, "line.a.2").subtitle != "line.a.2");
    CHECK(piecesOf(eventNamed(later, "line.a.2"), laterTexts, "en")[0].text == "Other");
}

// "guard" and "line.guard" are two lines, and a line without a clip stays without
void testDialogueRoundTrip() {
    EventFile file;
    for (const char* name : {"guard", "line.guard"}) {
        EventDef e;
        e.name = name;
        e.dialogue = "greet";
        file.events.push_back(e);
    }
    Texts texts;
    const std::vector<std::vector<std::string>> rows = tableOf(file, texts, {"en"});
    CHECK(rows.size() == 3 && rows[1][0] == "guard" && rows[2][0] == "line.guard");
    ImportPlan plan = imported(file, texts, csvText(rows));
    CHECK(plan.changes.empty() && plan.notes.empty());
    imported(file, texts, "id,text.en\nguard,A\nline.guard,B\n");
    CHECK(piecesOf(file.events[0], texts, "en")[0].text == "A" && piecesOf(file.events[1], texts, "en")[0].text == "B");
    CHECK(clipNames(file.events[0]).empty());
    EventFile empty; // neither is there yet
    Texts none;
    imported(empty, none, "id,text.en\nguard,A\nline.guard,B\n");
    CHECK(empty.events.size() == 2 && empty.events[0].name == "guard" && empty.events[1].name == "line.guard");

    // A part that isn't translated stays one, also when another language changes
    EventFile parts;
    Texts said;
    imported(parts, said, "id,text.en,text.ko\na,One {1} Two,Hana {1} {todo}\n");
    const EventDef& a = parts.events[0];
    CHECK(a.cues.size() == 1 && a.cues[0].language.empty() && a.cues[0].key == "line.a.2" && !said["ko"].contains("line.a.2"));
    CHECK(tableOf(parts, said, {"ko"})[1].back() == "Hana {1} {todo}");
    imported(parts, said, "id,text.en\na,Uno {1} Due\n");
    CHECK(parts.events[0].cues.size() == 1 && parts.events[0].cues[0].key == "line.a.2" && said["en"]["line.a.2"] == "Due");
}

void testCandidates() {
    EventFile file;
    std::string error;
    const auto line = [&](const char* name, const char* speaker, const char* ifs) {
        EventDef e;
        e.name = name;
        e.dialogue = "greet";
        e.speaker = speaker;
        if (*ifs) CHECK(parseConditions(ifs, e.conditions, error));
        file.events.push_back(e);
    };
    line("any", "", "");
    line("guard", "guard", "");
    line("hurt", "guard", "health < 0.3");
    line("fight", "", "situation = combat");
    std::vector<Candidate> c = candidatesOf(file, "greet", "guard", {{"health", "0.2"}});
    CHECK(c.size() == 4 && c[2].best && !c[1].best && c[1].fits && !c[3].fits); // nobody gave the situation
    c = candidatesOf(file, "greet", "bandit", {{"situation", "combat"}});
    CHECK(c[3].best && !c[1].fits && c[0].fits && !c[0].best);
    c = candidatesOf(file, "greet", "", {}, [](const std::string& name) { return name == "health" ? std::optional<float>(0.1f) : std::nullopt; });
    CHECK(c[2].best);
}

void testVoices() {
    CHECK(languageName("en") && languageName("pt-BR") && !languageName("guard") && !languageName("en-") && !languageName("EN"));
    CHECK(withoutLanguage("voices/en/guard/a.wav") == "voices/guard/a.wav" && withoutLanguage("voices/guard/a.wav") == "voices/guard/a.wav" && withoutLanguage("sounds/en/a.wav") == "sounds/en/a.wav");
    const std::filesystem::path assets = std::filesystem::temp_directory_path() / "mkaudio_voices_test";
    std::error_code ec;
    std::filesystem::remove_all(assets, ec);
    CHECK(writeWhole(assets / "voices" / "en" / "a.wav", "one") && writeWhole(assets / "voices" / "ko" / "b.wav", "two"));
    CHECK((voiceLanguages(assets) == std::vector<std::string>{"en", "ko"}));
    CHECK(resolveVoice(assets, "voices/a.wav", "ko", "en").ends_with("en/a.wav") && resolveVoice(assets, "voices/b.wav", "en", "en").ends_with("ko/b.wav"));
    CHECK(resolveVoice(assets, "voices/c.wav", "ko", "en").empty());
    CHECK(spokenIn(assets, resolveVoice(assets, "voices/a.wav", "ko", "en")) == "en" && spokenIn(assets, utf8Text(assets / "voices" / "a.wav")).empty() && spokenIn(assets, utf8Text(assets / "a.wav")).empty());
    CHECK(writePlaceholders(assets, {{"en/a.wav", {hashOf("one")}}}));
    CHECK(recordingOf(assets, readPlaceholders(assets), "en/a.wav") == Recording::Placeholder);
    CHECK(writeWhole(assets / "voices" / "en" / "a.wav", "a real one")); // recorded over it
    CHECK(recordingOf(assets, readPlaceholders(assets), "en/a.wav") == Recording::Recorded && recordingOf(assets, {}, "en/b.wav") == Recording::Missing);
    std::filesystem::create_directories(assets / "voices" / "en" / "c.wav", ec); // there, but nothing that can be read or replaced
    CHECK(recordingOf(assets, {}, "en/c.wav") == Recording::Recorded);
    CHECK(writeWhole(assets / "voices" / "en" / "c.wav" / "x", "x"));
    const Placeholders before = readPlaceholders(assets);
    CHECK(!putPlaceholder(assets, "en/c.wav", "new") && readPlaceholders(assets) == before && !std::filesystem::exists(assets / "voices" / "en" / "c.wav.new", ec));
    CHECK(putPlaceholder(assets, "en/d.wav", "1") && putPlaceholder(assets, "en/d.wav", "2") && readPlaceholders(assets).at("en/d.wav") == std::set<std::string>{hashOf("2")});
    CHECK(recordingOf(assets, readPlaceholders(assets), "en/d.wav") == Recording::Placeholder);
    CHECK(!putPlaceholder(assets, "en/../../out.wav", "x") && !std::filesystem::exists(assets / "out.wav", ec));
    CHECK(voiceTarget(assets, "/a.wav").empty() && voiceTarget(assets, "en/C:/a.wav").empty() && !voiceTarget(assets, "en/a.wav").empty());
    EventFile file;
    EventDef e;
    e.name = "line.a";
    e.clips.push_back({"voices/../../a.wav", {}});
    e.clips.push_back({"voices/a.wav", {}});
    file.events.push_back(e);
    CHECK(voiceClips(file).size() == 1 && voiceClips(file)[0].clip == "voices/a.wav");
    std::filesystem::remove_all(assets, ec);
}

void testVoiceProgram() {
    VoiceProgram p;
    p.language = "en";
    p.program = "/usr/bin/speak";
    p.arguments = {"--text={text}", "{out}", "{other}", "{"};
    const std::vector<std::string> command = commandOf(p, {{"text", "say {out}; rm"}, {"out", "a b.wav"}});
    CHECK((command == std::vector<std::string>{"/usr/bin/speak", "--text=say {out}; rm", "a b.wav", "{other}", "{"}));
    const std::vector<VoiceProgram> again = readPrograms(writePrograms({p}));
    CHECK(again.size() == 1 && again[0].language == "en" && again[0].program == p.program && again[0].arguments == p.arguments);
    const std::filesystem::path folder = std::filesystem::absolute(std::filesystem::temp_directory_path() / "mkaudio_program_test");
    std::error_code ec;
    CHECK(writeWhole(folder / "speak", "x") && writeWhole(folder / "speak.BAT", "x"));
    CHECK(programProblem(utf8Text(folder / "speak")) == nullptr && programProblem("speak") == kProgramPath && programProblem("") == kProgramPath);
    CHECK(programProblem(utf8Text(folder / "speak.BAT")) == kProgramBatch && programProblem(utf8Text(folder / "speak.bat. ")) == kProgramBatch);
    CHECK(programProblem(utf8Text(folder / "other")) == kProgramFile && programProblem(utf8Text(folder)) == kProgramFile);
    std::filesystem::remove_all(folder, ec);
}

void testShipping() {
    ShippedAs s = shippedAs("name Game\n", "");
    CHECK(s.desktop == "vorbis 5" && s.android == "vorbis 5" && s.web == "adpcm");
    s = shippedAs("shippedSoundQuality 0\nsoundCodecAndroid opus 64\nsoundCodecWeb none\r\n", "auto");
    CHECK(s.desktop == "none" && s.android == "opus 64" && s.web == "none");
    s = shippedAs("soundCodecWeb adpcm\n", "opus 32");
    CHECK(s.desktop == "opus 32" && s.web == "opus 32");
    std::string bytes;
    CHECK(fromBase64("aGk=", bytes) && bytes == "hi");
    CHECK(fromBase64("", bytes) && bytes.empty());
    CHECK(fromBase64("AP8Q", bytes) && bytes == std::string("\x00\xFF\x10", 3));
    CHECK(!fromBase64("a*b=", bytes) && !fromBase64("a", bytes));
    CHECK(playedIn("push (src/Push.cpp:41)") == "push" && playedIn("push") == "push");
}

void testDataNames() {
    std::vector<PlayedName> out;
    feedbackNames("@format feedback 1\nreaction Push\n  sound push\n  soundParam speed\n", "assets/game.feedback", out);
    CHECK(out.size() == 1 && out[0].name == "push" && out[0].line == 3 && out[0].call);
    out.clear();
    std::set<std::string> found;
    dataNames("field sound \"door.open\" x\nfield other door.opened door.open\n", "a.scene", {"door.open", "push"}, found, out);
    CHECK(out.size() == 1 && out[0].name == "door.open" && !out[0].call);
}

void testSynths() {
    EventDef e;
    e.name = "car";
    const std::string id = addSynth(e, {}, defaultSynth(SynthKind::Engine), "engine");
    CHECK(e.loop && id == "engine" && synthCount(e) == 1 && firstSynth(e) == &e.nodes[0] && !holdsParts(e.nodes[0].kind));
    CHECK(addSynth(e, {}, defaultSynth(SynthKind::Ui), "engine") != id && holderOf(e, id).empty());
    CHECK(!canMove(e, e.nodes[1].id, id)); // nothing goes into one
    EventDef short1;
    addSynth(short1, {}, defaultSynth(SynthKind::Ui), "ui");
    CHECK(!short1.loop);

    connectKey(e, id, "rpm");
    connectKey(e, id, "rpm"); // once is enough
    connectKey(e, id, "cylinders"); // no curve can move it
    CHECK(e.params.size() == 1 && e.curves.size() == 1 && e.params[0].name == "rpm" && e.params[0].max == 7000.0f && e.params[0].initial == 1000.0f);
    connectKey(e, id, "rough", "rpm");
    const CurveDef* rough = curveTo(e, "engine.rough");
    CHECK(rough && rough->points.size() == 2 && rough->points[0].y == 0.2f && rough->points[1].y == 0.2f && rough->points[1].x == 7000.0f);
    connectPedal(e, id);
    CHECK(e.params.size() == 2 && curveTo(e, "engine.load") && curveTo(e, "engine.load")->from == "gas");
    e.curves.push_back({"rpm", "engine.volume", {{0.0f, 1.0f, CurveShape::Linear}}});
    synthToClip(e, id, "sounds/engine.wav");
    CHECK(e.nodes[0].kind == NodeKind::Clip && e.nodes[0].clip.name == "sounds/engine.wav" && e.curves.size() == 1 && e.curves[0].target == "engine.volume");

    SynthDef wind = defaultSynth(SynthKind::Wind);
    wind.seed = 7;
    setSynthKey(wind, "length", 3.0f);
    setSynthKey(wind, "strength", 9.0f);
    CHECK(synthValue(wind, "strength") == 1.0f);
    const SynthDef engine = withKind(wind, SynthKind::Engine);
    CHECK(engine.kind == SynthKind::Engine && engine.seed == 7 && synthValue(engine, "length") == 3.0f && synthValue(engine, "rpm") == 1000.0f);
    CHECK(synthLook(wind, 1) != synthLook(wind, 2) && synthLook(wind, 1) == synthLook(wind, 1));
    for (const SynthStart& s : synthStarts())
        for (const auto& [name, value] : s.values) CHECK(synthKeyNamed(s.kind, name) < kSynthValues && synthValue(synthOf(s), name) == value);

    float revs = 0.1f;
    for (int i = 0; i < 100; ++i) revs = revsAfter(revs, true, 0.1f, 0.1f);
    CHECK(revs > 0.95f && revs <= 1.0f && revsAfter(revs, false, 0.1f, 100.0f) < 0.11f);
    const std::vector<float> peaks = peaksOf({0.1f, -0.5f, 2.0f, 0.0f}, 2);
    CHECK(peaks.size() == 2 && peaks[0] == 0.5f && peaks[1] == 1.0f && peaksOf({}, 2).empty());
    const std::vector<float> round = seamless({5.0f, 1.0f, 2.0f, 3.0f, 4.0f, 9.0f}, 2, false);
    CHECK(round.size() == 4 && round[0] == 4.0f && round[3] == 3.0f); // after 3 comes 4
    CHECK(seamless({1.0f}, 2, false).size() == 1);
    const std::vector<float> flat = seamless(std::vector<float>(300, 0.5f), 100, true);
    CHECK((flat.size() == 200 && std::all_of(flat.begin(), flat.end(), [](float v) { return std::fabs(v - 0.5f) < 1e-5f; }))); // no swell
}

void testEngineLoop() {
    SynthDef def = defaultSynth(SynthKind::Engine);
    setSynthKey(def, "rpm", 1100.0f);
    const double cycle = 120.0 / 1100.0 * 48000.0;
    const size_t frames = loopFrames(def, 384000, 48000);
    const double cycles = static_cast<double>(frames) / cycle;
    CHECK(std::fabs(cycles - std::round(cycles)) < 1e-3 && std::fabs(static_cast<double>(frames) - 384000.0) <= cycle * 0.5 + 1.0);
    setSynthKey(def, "rpm", 0.0f);
    CHECK(loopFrames(def, 384000, 48000) == 384000);
    setSynthKey(def, "rpm", 1.0f); // a cycle takes two minutes
    CHECK(loopFrames(def, 384000, 48000) == 384000);
    CHECK(loopFrames(defaultSynth(SynthKind::Wind), 1000, 48000) == 1000);
}

void testPedal() {
    // The curve is moved by a parameter the event doesn't declare
    EventDef e;
    e.name = "car";
    const std::string id = addSynth(e, {}, defaultSynth(SynthKind::Engine), "motor");
    e.curves.push_back({"revs", "motor.rpm", {{500.0f, 500.0f, CurveShape::Linear}, {6000.0f, 6000.0f, CurveShape::Linear}}});
    connectPedal(e, id);
    const ParamDef* revs = findParam(e, "revs");
    CHECK(revs && revs->min == 500.0f && revs->max == 6000.0f && findParam(e, "gas") && e.params.size() == 2 && e.curves.size() == 2);
    connectPedal(e, id);
    CHECK(e.params.size() == 2 && e.curves.size() == 2);
    e.params[0].max = e.params[0].min; // nothing between its ends
    connectPedal(e, id);
    CHECK(e.params.size() == 2 && e.params[0].max == 6000.0f);

    // The event's own one, in the short form, and a curve that says no range
    EventDef own;
    addSynth(own, {}, defaultSynth(SynthKind::Engine), "motor");
    own.param = "speed";
    own.paramMin = 0.0f;
    own.paramMax = 90.0f;
    own.curves.push_back({"speed", "motor.rpm", {{0.0f, 900.0f, CurveShape::Linear}}});
    connectPedal(own, "motor");
    CHECK(findParam(own, "speed") && findParam(own, "speed")->max == 90.0f);

    // Moved by a wave: no pedal can
    EventDef wave;
    addSynth(wave, {}, defaultSynth(SynthKind::Engine), "motor");
    wave.modulators.push_back(ModulatorDef{});
    wave.modulators[0].name = "wobble";
    wave.curves.push_back({"wobble", "motor.rpm", {{0.0f, 900.0f, CurveShape::Linear}, {1.0f, 1000.0f, CurveShape::Linear}}});
    CHECK(!movedByParam(wave, wave.curves[0]) && movedByParam(own, own.curves[0]));
    connectPedal(wave, "motor");
    CHECK(!findParam(wave, "wobble"));

    // Another kind takes the curves that have nothing to move
    e.curves.push_back({"revs", "motor.volume", {{0.0f, 1.0f, CurveShape::Linear}}});
    dropDeadCurves(e, "motor", SynthKind::Wind);
    CHECK(e.curves.size() == 1 && e.curves[0].target == "motor.volume");
}

void testSoundNames() {
    CHECK(eventBehind("push") == "push" && eventBehind(std::string("push") + kCopyMark + "3") == "push");
    CHECK(eventBehind(std::string(1, kFileMark) + "a.wav").empty() && eventBehind("").empty());
    CHECK(heardFile("synth-123.wav") && heardFile("shipped-9.opus") && !heardFile("synth-wind.wav") && !heardFile("synth-.wav") && !heardFile("synth-12") && !heardFile("a.wav"));
    CHECK(namesSounds(".fx") && namesSounds(".bindings") && namesSounds(".c") && !namesSounds(".events") && !namesSounds(".wav"));
    // As checkEvents tells it: the kind of what has to be made, and its name
    EventFile file;
    CheckOptions options;
    options.code = true;
    options.played = playedNames("play(\"push\");\nplayMusic(\"calm\");\nsetSnapshot(\"night\", true);\n");
    for (PlayedName& n : options.played) n.file = "src/A.cpp";
    std::vector<std::pair<std::string, PlayedKind>> unknown;
    for (const Problem& p : checkEvents(file, options))
        if (p.issue == Issue::UnknownPlayed) unknown.emplace_back(playedIn(p.detail), playedKind(p.kind));
    CHECK((unknown == std::vector<std::pair<std::string, PlayedKind>>{{"push", PlayedKind::Event}, {"calm", PlayedKind::Music}, {"night", PlayedKind::Snapshot}}));
}

void testGameSession() {
    // Loading or at a breakpoint is not gone, for however long
    CHECK((!gameGone({true, true, false, 600.0}) && !gameGone({true, true, true, 600.0}) && !gameGone({false, false, true, 1.0})));
    CHECK((gameGone({false, true, false, 3.0}) && gameGone({true, false, true, 3.0}))); // left the list, crashed

    GameSwitches s;
    s.want(1, "record", "on=0");
    std::optional<GameSwitches::Ask> ask = s.due({1}, 0.0);
    CHECK(ask && ask->pid == 1 && ask->body == "on=0");
    if (!ask) return;
    s.answered(*ask, 0, 0.0); // no answer: again, a moment later
    CHECK(s.waits(1, "record") && !s.due({1}, 0.5) && s.due({1}, 1.5));
    s.answered(*ask, 200, 1.5);
    CHECK(!s.waits(1, "record") && !s.due({1}, 9.0));

    s.want(1, "profile", "on=1");
    ask = s.due({1}, 0.0);
    s.want(1, "profile", "on=0"); // changed while it was on its way
    if (ask) s.answered(*ask, 200, 0.0);
    ask = s.due({1}, 0.0);
    CHECK(ask && ask->body == "on=0");
    if (ask) s.answered(*ask, 404, 0.0); // an older engine: never again
    s.want(1, "profile", "on=1");
    CHECK(s.old(1, "profile") && !s.waits(1, "profile") && !s.old(2, "profile"));

    s.want(2, "record", "on=0");
    CHECK(!s.due({1}, 0.0) && !s.waits(2, "record")); // that game has ended
    s.want(2, "record", "on=0");
    CHECK(s.takeAll().size() == 1 && !s.waits(2, "record"));

    // Letting go of an answer doesn't wait for it
    std::promise<void> go;
    CHECK(inBackground([] { return 7; }).get() == 7);
    { const std::future<int> dropped = inBackground([may = go.get_future().share()] { return may.wait(), 1; }); }
    go.set_value();
}

} // namespace

// Called by main() of MixerTests.cpp
void toolStateTests() {
    testEngineLoop();
    testPedal();
    testSoundNames();
    testGameSession();
    testSelection();
    testRenames();
    testRunningGames();
    testUserStore();
    testStrips();
    testMoveEffects();
    testFreeOrder();
    testRecord();
    testDropBus();
    testDropOutput();
    testOutputs();
    testMarkers();
    testNameHeader();
    testMusicBars();
    testMusicSections();
    testMusicRenames();
    testMusicStems();
    testCone();
    testDistanceCurves();
    testWalls();
    testTimedText();
    testStringsFile();
    testDialogueTable();
    testDialogueKeys();
    testDialogueRoundTrip();
    testCandidates();
    testVoices();
    testVoiceProgram();
    testShipping();
    testDataNames();
    testSynths();
    testNameUses();
    testCodeFolders();
    testClipboard();
}
