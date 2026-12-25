// Editing the parts of an event as the tool does it (tool/Structure.h, which draws nothing)
#include "TestKit.h"

#include "../tool/Structure.h"

#include <random>
#include <string>
#include <vector>

using namespace mkaudio;
using namespace mkaudio::tool;

namespace {

std::string textOf(const EventDef& e) {
    EventFile f;
    f.events = {e};
    return writeEvents(f);
}

size_t clipsOf(const EventDef& e) {
    size_t n = 0;
    forEachClip(e, [&](const ClipRef&) { ++n; });
    return n;
}

std::vector<std::string> keysOf(const EventDef& e) {
    std::vector<std::string> keys;
    for (size_t i = 0; i < e.clips.size(); ++i) keys.push_back(plainKey({}, i));
    for (const NodeDef& n : e.nodes) {
        keys.push_back(n.id);
        for (size_t i = 0; i < plainCount(e, n.id); ++i) keys.push_back(plainKey(n.id, i));
    }
    return keys;
}

EventDef threeClips() {
    EventDef e;
    e.name = "x";
    e.clips = {{"a.wav", {}}, {"b.wav", {}}, {"c.wav", {}}};
    e.weights = {1.0f, 2.0f, 3.0f};
    return e;
}

// What is wrong with an event, empty: nothing
std::string flawOf(const EventDef& e) {
    for (size_t i = 0; i < e.nodes.size(); ++i) {
        const NodeDef& n = e.nodes[i];
        for (size_t k = 0; k < i; ++k)
            if (e.nodes[k].id == n.id) return "the same id twice";
        if (!n.in.empty()) {
            const NodeDef* parent = findNode(e, n.in);
            if (!parent || parent->kind == NodeKind::Clip) return "in nothing";
            if (n.kind == NodeKind::Track) return "a track in something";
            if (isInside(e, n.in, n.id)) return "in itself";
            if (n.part != Part::Body) return "a start or end part in something";
        }
        if (n.kind != NodeKind::Clip && depthOf(e, n.id) > kMaxNesting) return "too deep";
    }
    if (!e.weights.empty() && e.weights.size() != e.clips.size()) return "weights without clips";
    const std::string text = textOf(e);
    EventFile f;
    std::vector<ParseMessage> messages;
    parseEvents(text, f, &messages);
    if (!messages.empty()) return messages[0].text;
    return writeEvents(f) == text ? std::string() : "it reads back as another event";
}

// There and back is the same event
void testTimelineAndBack() {
    EventDef layer = threeClips(), one = threeClips();
    layer.container = Container::Layer;
    layer.weights.clear();
    one.clips.resize(1);
    one.weights.clear();
    for (const EventDef& e : {threeClips(), layer, one}) {
        EventDef x = e;
        useTimeline(x);
        CHECK(hasTimeline(x) && clipsOf(x) == e.clips.size() && canDropTimeline(x));
        dropTimeline(x);
        CHECK(textOf(x) == textOf(e));
    }
    EventDef x = threeClips();
    const std::string group = groupParts(x, {"/0", "/1"});
    CHECK(!group.empty() && plainCount(x, group) == 2);
    ungroupPart(x, group);
    CHECK(clipsOf(x) == 3 && flawOf(x).empty());
}

// An event that begins to come round as a whole: its clips loop by themselves instead, unless one clip's rounds are all the same
void testKeepLoops() {
    const auto rounds = [](EventDef e) {
        e.loop = true;
        useTimeline(e);
        return e;
    };
    EventDef one = threeClips();
    one.clips.resize(1);
    one.weights.clear();
    ParamDef rpm;
    rpm.name = "rpm";
    one.params = {rpm};
    EventDef e = rounds(one);
    CHECK(comesRound(e) && sameRounds(e) && !keepLoops(e) && e.loop);

    std::vector<EventDef> others(6, one);
    others[0].pitchRandom = 0.3f;
    others[1].doppler = 1.0f;
    others[2].curves = {{"rpm", "pitch", {{0.0f, 1.0f}, {1.0f, 2.0f}}}};
    others[3].pitchAtMax = 2.0f;
    others[4].nodes.emplace_back();
    others[4].clips.clear();
    others[4].nodes[0].id = "a";
    others[4].nodes[0].clip.name = "a.wav";
    others[4].nodes[0].fadeIn = 0.1f;
    others[5] = threeClips();
    for (const EventDef& other : others) {
        e = rounds(other);
        CHECK(comesRound(e) && keepLoops(e) && !e.loop && clipsOf(e) == clipsOf(other) && flawOf(e).empty());
        CHECK(std::all_of(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) { return n.loop == (n.kind == NodeKind::Clip); }));
    }
    // A start part alone doesn't make it come round, and never loops
    e = threeClips();
    e.loop = true;
    NodeDef start;
    start.id = "st";
    start.clip.name = "s.wav";
    start.part = Part::Start;
    e.nodes = {start};
    CHECK(!keepLoops(e) && e.loop);
    addGroup(e, {}, NodeKind::Track, "track");
    CHECK(keepLoops(e) && !e.loop && !findNode(e, "st")->loop);
}

// Any row of edits leaves an event that is whole, reads back the same and has lost no clip
void testRandomEdits() {
    std::mt19937 random(1);
    const auto below = [&](size_t n) { return n ? random() % n : size_t{0}; };
    for (int run = 0; run < 400; ++run) {
        EventDef e = threeClips();
        e.container = static_cast<Container>(below(6));
        for (int step = 0; step < 40; ++step) {
            const std::vector<std::string> keys = keysOf(e);
            const size_t before = clipsOf(e);
            const std::string was = textOf(e), part = keys.empty() ? std::string() : keys[below(keys.size())];
            std::string holder = below(3) ? std::string() : part;
            if (const NodeDef* n = findNode(e, holder); !n || n->kind == NodeKind::Clip) holder.clear();
            bool fine = true, same = true; // same: as many clips
            const size_t what = below(11);
            switch (what) {
            case 0:
            case 1:
            case 2: {
                if (part.empty()) break;
                const size_t row = plainCount(e, holder) + childNodes(e, holder).size();
                const bool can = canMove(e, part, holder);
                const std::string now = movePart(e, part, holder, below(row + 1), holder.empty() ? static_cast<Part>(below(3)) : Part::Body);
                fine = can == !now.empty() && (now.empty() || hasPart(e, now));
                break;
            }
            case 3:
                same = false;
                if (!part.empty() && below(3) == 0) removePart(e, part);
                break;
            case 4:
                same = false;
                if (!part.empty() && before < 30) fine = hasPart(e, duplicatePart(e, part));
                break;
            case 5:
                same = false;
                addClip(e, holder, "n.wav", below(2) ? 0.5f : 0.0f);
                fine = clipsOf(e) == before + 1;
                break;
            case 6:
                if (depthOf(e, holder) < kMaxNesting) addGroup(e, holder, NodeKind::Group, "group");
                break;
            case 7: addGroup(e, {}, NodeKind::Track, "track"); break;
            case 8: {
                std::vector<std::string> some;
                const std::string in = part.empty() ? std::string() : holderOf(e, part);
                for (const std::string& key : keys)
                    if (holderOf(e, key) == in && below(2)) some.push_back(key);
                const bool can = canGroup(e, some);
                fine = can == !groupParts(e, some).empty();
                break;
            }
            case 9:
                if (!part.empty() && part.find('/') == std::string::npos) ungroupPart(e, part);
                break;
            default:
                if (below(2)) useTimeline(e);
                else dropTimeline(e);
                if (below(4) == 0) {
                    e.loop = true;
                    keepLoops(e);
                }
            }
            const std::string flaw = flawOf(e);
            fine = fine && flaw.empty() && (!same || clipsOf(e) == before);
            CHECK(fine);
            if (fine) continue;
            std::printf("  edit %zu of %s in '%s': %s\n%s ->\n%s", what, part.c_str(), holder.c_str(), flaw.c_str(), was.c_str(), textOf(e).c_str());
            return;
        }
    }
}

} // namespace

void editTests() {
    testTimelineAndBack();
    testKeepLoops();
    testRandomEdits();
}
