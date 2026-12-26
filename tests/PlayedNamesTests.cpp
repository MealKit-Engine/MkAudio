// Names of sounds in code (mkaudio/PlayedNames.h)
#include "TestKit.h"

#include "mkaudio/PlayedNames.h"

#include <algorithm>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

const PlayedName* found(const std::vector<PlayedName>& all, std::string_view name) {
    const auto at = std::find_if(all.begin(), all.end(), [&](const PlayedName& p) { return p.name == name; });
    return at == all.end() ? nullptr : &*at;
}

void testScan() {
    const std::string code = "#include \"mkaudio/Mixer.h\"\n"
                             "// play(\"in_comment\")\n"
                             "/* play(\"in_block\")\n */\n"
                             "audio.play(\"push\", at);\n"
                             "audio.playMusic(\n    // the calm one\n    \"calm\"\n);\n"
                             "const char* s = \"door.open\";\n"
                             "const char q = '\"'; int n = 1'000;\n"
                             "const char* raw = R\"x(play(\"in_raw\") )\" )x\";\n"
                             "audio.play2D(wet ? \"splash\" : \"st\" \"ep\");\n"
                             "audio.play(sounds::event::ui_click, at);\n"
                             "audio.play(\"step_\" + ground, at);\n"
                             "audio.play(std::string(\"voice.\") + who, at);\n"
                             "audio.play(names.at(\"key\"), at, {{\"strength\", 1.0f}});\n"
                             "if (kind == \"box\") display(\"text\");\n"
                             "// sounds: wind, bird_*\n"
                             "audio.say(\"last\");";
    const std::vector<PlayedName> all = playedNames(code);
    CHECK(!found(all, "mkaudio/Mixer.h") && !found(all, "in_comment") && !found(all, "in_block") && !found(all, "in_raw"));
    const PlayedName* p = found(all, "push");
    CHECK(p && p->call && !p->prefix && !p->constant && p->line == 5);
    p = found(all, "calm");
    CHECK(p && p->call && p->line == 8);
    p = found(all, "door.open");
    CHECK(p && !p->call && !p->prefix && p->line == 10);
    p = found(all, "splash");
    CHECK(p && p->call);
    p = found(all, "step");
    CHECK(p && p->call);
    p = found(all, "ui_click");
    CHECK(p && p->constant && !p->call);
    p = found(all, "step_");
    CHECK(p && p->prefix && !p->call);
    p = found(all, "voice.");
    CHECK(p && p->prefix && !p->call);
    for (const char* only : {"key", "strength", "box", "text"}) {
        p = found(all, only);
        CHECK(p && !p->call);
    }
    p = found(all, "wind");
    CHECK(p && !p->call && !p->prefix);
    p = found(all, "bird_");
    CHECK(p && p->prefix);
    const std::vector<PlayedName> kinds = playedNames("playMusic(\"m\"); playMusicFrom(wet ? \"n\" : \"o\", 1); stinger(\"s\"); setSnapshot(\"q\", on); say2D(\"d\"); playMusic(\"mood_\" + x); x = \"plain\"; "
                                                       "f(sounds::event::e1, sounds::music::m1, sounds::snapshot::q1);");
    const auto kind = [&](const char* name) { return found(kinds, name) ? static_cast<int>(found(kinds, name)->kind) : -1; };
    CHECK(kind("m") == static_cast<int>(PlayedKind::Music) && kind("n") == kind("m") && kind("o") == kind("m") && kind("mood_") == kind("m") && kind("m1") == kind("m"));
    CHECK(kind("s") == static_cast<int>(PlayedKind::Stinger) && kind("q") == static_cast<int>(PlayedKind::Snapshot) && kind("q1") == kind("q"));
    CHECK(kind("d") == static_cast<int>(PlayedKind::Event) && kind("plain") == kind("d") && kind("e1") == kind("d"));
    const std::vector<PlayedName> more = playedNames("anim.play(\"run\"); // sounds: none\naudio.play(\"step\" + n);\nx = \"door\" + n;\naudio.play(\"jump\"); // sounds: none of these\n");
    p = found(more, "run");
    CHECK(p && !p->call);
    p = found(more, "step");
    CHECK(p && p->prefix && !p->call);
    p = found(more, "door");
    CHECK(p && !p->prefix && !p->call);
    p = found(more, "jump");
    CHECK(p && p->call && found(more, "these"));
    p = found(all, "last");
    CHECK(p && p->call && p->line == static_cast<uint32_t>(1 + std::count(code.begin(), code.end(), '\n')));
}

void testCutOff() { // code that somebody is writing just now
    const std::string code = "/* a */ play(R\"x(raw)x\", 'c', \"a\\x41\\\"b\", 1.5e-3f); // sounds: a*\n play(\"end\")";
    for (size_t size = 0; size <= code.size(); ++size) (void)playedNames(std::string_view(code).substr(0, size));
    CHECK(found(playedNames(code), "aA\"b") && found(playedNames(code), "end"));
    CHECK(playedNames("play(\"").empty() && playedNames("R\"").empty() && playedNames("'").empty() && playedNames("/*").empty() && playedNames("\"a\\").size() <= 1);
}

void testCheck() {
    EventFile file;
    for (const char* name : {"push", "ui.click", "step_grass", "step_mud", "drum_roll", "lonely", "hello_1"}) {
        EventDef e;
        e.name = name;
        file.events.push_back(e);
    }
    file.events.back().dialogue = "hello";
    MusicDef m;
    m.name = "calm";
    JumpDef j;
    j.fill.event = "drum_roll";
    m.jumps.push_back(j);
    file.music.push_back(m);
    const std::vector<PlayedName> played = playedNames("play(\"push\"); play(\"psuh\"); play(\"psuh\"); play(sounds::event::ui_click); play(\"step_\" + g); say(\"hello\"); playMusic(\"calm\"); print(\"nothing\");");
    const PlayedCheck check = checkPlayed(file, played);
    CHECK(check.unknown.size() == 1 && check.unknown[0]->name == "psuh");
    CHECK(check.never.size() == 1 && check.never[0] == "lonely");
    const std::vector<PlayedName> mixed = playedNames("playMusic(\"push\"); play(\"calm\"); stinger(\"push\"); setSnapshot(\"calm\", true);"); // names of another kind
    const PlayedCheck kinds = checkPlayed(file, mixed);
    CHECK(kinds.unknown.size() == 3 && kinds.unknown[0]->kind == PlayedKind::Music && kinds.unknown[1]->name == "calm" && kinds.unknown[2]->kind == PlayedKind::Snapshot);
}

} // namespace

// Called by main() of MixerTests.cpp
void playedNamesTests() {
    testScan();
    testCutOff();
    testCheck();
}
