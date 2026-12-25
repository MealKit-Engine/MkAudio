// What the tool keeps by the name of an event, through undo, redo and a reload (tool/ToolState.h), and its files in the user's folder (tool/UserStore.h)
#include "TestKit.h"

#include "../tool/ToolState.h"
#include "../tool/UserStore.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace mkaudio;
using namespace mkaudio::tool;

namespace {

std::vector<EventDef> events(const std::vector<std::string>& names) {
    std::vector<EventDef> out(names.size());
    for (size_t i = 0; i < names.size(); ++i) out[i].name = names[i];
    return out;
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

} // namespace

// Called by main() of MixerTests.cpp
void toolStateTests() {
    testSelection();
    testRenames();
    testRunningGames();
    testUserStore();
}
