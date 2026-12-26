// The header of names (mkaudio/Names.h). golden/names_sounds.h is compiled right here, as in a game
#include "Format2Golden.h"
#include "TestKit.h"

#include "golden/names_sounds.h"
#include "mkaudio/Check.h"
#include "mkaudio/Names.h"

#include <algorithm>

using namespace mkaudio;

namespace {

const std::string kNames = std::string(MKAUDIO_TESTS_DIR) + "/golden/names";

void testConstants() {
    const auto is = [](const char* name, const char* constant) {
        CHECK(constantName(name) == constant);
        if (constantName(name) != constant) std::printf("  %s: %s, not %s\n", name, constantName(name).c_str(), constant);
    };
    is("arena", "arena");
    is("ui.click", "ui_click");
    is("gun-fire", "gun_fire");
    is("Gun.Fire2", "Gun_Fire2"); // the case stays
    is("a.-_b", "a_b");
    is("a__b", "a_b");
    is("a.", "a_");
    is("2nd", "_2nd");
    is("-2nd", "_2nd");
    is("_Alarm", "Alarm");
    is("..Alarm", "Alarm");
    is("_alarm", "_alarm");
    is("-", "_");
    is("", "_");
    is("_ERROR", "ERROR_"); // first the one, then the other
    for (const char* taken : {"int", "class", "co_await", "min", "max", "near", "far", "small", "interface", "ERROR", "DELETE", "NULL"}) is(taken, (std::string(taken) + "_").c_str());
    is("event", "event");
    is("int_", "int_");
}

void testHeader() {
    EventFile file;
    std::vector<ParseMessage> messages;
    CHECK(parseEvents(readText(kNames + ".events"), file, &messages) && messages.empty());
    const std::string header = namesHeader(file), want = readText(kNames + "_sounds.h");
    CHECK(header == want);
    if (header != want) std::printf("%s", header.c_str());
    CHECK(std::string(sounds::event::weapon_gun_fire) == "weapon..gun--fire" && std::string(sounds::event::near_) == "near" && std::string(sounds::bus::delete_) == "delete");
    CHECK(std::string(sounds::snapshot::_2nd_half) == "2nd-half" && std::string(sounds::marker::hit) == "hit" && std::string(sounds::param::tension) == "tension");
    // The order of the file is no matter
    std::reverse(file.events.begin(), file.events.end());
    std::reverse(file.buses.begin(), file.buses.end());
    CHECK(namesHeader(file) == header);
    file.events[0].volume = 0.1f; // nor is anything but names
    CHECK(namesHeader(file) == header);

    const std::vector<NameClashInfo> clashes = nameClashes(file);
    CHECK(clashes.size() == 1 && clashes[0].space == "event" && clashes[0].constant == "ui_click" && clashes[0].names == std::vector<std::string>({"ui.click", "ui_click"}));
}

void testOddNames() {
    const std::string empty = namesHeader({});
    for (const char* space : {"event", "music", "snapshot", "bus", "param", "marker"})
        CHECK(empty.find(std::string("namespace ") + space + " {\n} // namespace " + space + "\n") != std::string::npos);
    EventFile file;
    file.events.emplace_back().name = "e";
    file.events[0].param = "wei\"rd\\ \xC3\xA9" "1"; // a parameter's name isn't checked
    CHECK(namesHeader(file).find("wei_rd_1 = \"wei\\\"rd\\\\ \\303\\2511\";") != std::string::npos);
}

void testClashProblems() {
    EventFile file;
    CHECK(parseEvents("event a\nclips x.wav\nparam wind.speed\nmarker go 0\n\nevent b\nclips x.wav\nparam wind_speed\n\nmixbus x.y\n\nmixbus x-y\n\nmixbus x_y\n\nmusic m\nstems x.wav\nmarker g-o 0\nmarker g_o 0\n", file));
    std::vector<Problem> found;
    for (const Problem& p : checkEvents(file))
        if (p.issue == Issue::NameClash) found.push_back(p);
    CHECK(found.size() == 3);
    if (found.size() != 3) return;
    CHECK(found[0].kind == "mixbus" && found[0].detail == "x-y, x.y, x_y" && !found[0].error);
    CHECK(found[1].kind == "event" && found[1].name == "b" && found[1].detail == "wind.speed, wind_speed");
    CHECK(found[2].kind == "music" && found[2].name == "m" && found[2].detail == "g-o, g_o");
}

} // namespace

int updateNamesGolden() {
    EventFile file;
    if (!parseEvents(readText(kNames + ".events"), file)) return 1;
    std::ofstream(kNames + "_sounds.h", std::ios::binary) << namesHeader(file);
    std::printf("written: %s_sounds.h\n", kNames.c_str());
    return 0;
}

void namesTests() {
    testConstants();
    testHeader();
    testOddNames();
    testClashProblems();
}
