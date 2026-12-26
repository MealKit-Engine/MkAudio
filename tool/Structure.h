#pragma once

// Editing the parts of an event (mkaudio/EventParts.h), without any drawing: move, group, copy, remove, put on a timeline.
// The clips of an event or group are one row: first its plain list, then the parts inside it in file order. A clip of a plain list has no id, so
// here a part is named by a key: the id of a node, or "<holder>/<index>" for a plain clip ("/2" = the third of the event itself).
#include "Shorthand.h"
#include "mkaudio/Check.h" // kMaxNesting

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace mkaudio::tool {

inline bool holdsParts(NodeKind k) { return k == NodeKind::Group || k == NodeKind::Track; }

inline const NodeDef* findNode(const EventDef& e, const std::string& id) {
    const auto at = std::find_if(e.nodes.begin(), e.nodes.end(), [&](const NodeDef& n) { return n.id == id; });
    return at == e.nodes.end() ? nullptr : &*at;
}
inline NodeDef* findNode(EventDef& e, const std::string& id) { return const_cast<NodeDef*>(findNode(std::as_const(e), id)); }

// Of the event (holder empty) or of a group; a track has none
inline std::vector<ClipRef>* plainClips(EventDef& e, const std::string& holder) {
    if (holder.empty()) return &e.clips;
    NodeDef* n = findNode(e, holder);
    return n && n->kind == NodeKind::Group ? &n->clips : nullptr;
}
inline std::vector<float>& plainWeights(EventDef& e, const std::string& holder) { return holder.empty() ? e.weights : findNode(e, holder)->weights; }
inline size_t plainCount(const EventDef& e, const std::string& holder) {
    const std::vector<ClipRef>* clips = plainClips(const_cast<EventDef&>(e), holder);
    return clips ? clips->size() : 0;
}
inline Container containerOf(const EventDef& e, const std::string& holder) {
    const NodeDef* n = holder.empty() ? nullptr : findNode(e, holder);
    return n && n->kind == NodeKind::Track ? Container::Layer : n ? n->container : e.container; // what is on a track plays side by side too
}
inline bool isTrack(const EventDef& e, const std::string& holder) {
    const NodeDef* n = findNode(e, holder);
    return n && n->kind == NodeKind::Track;
}

inline std::string plainKey(const std::string& holder, size_t index) { return holder + '/' + std::to_string(index); }
struct PartKey {
    std::string holder; // of a plain clip
    size_t index = 0;
    std::string id; // of a node, else empty
};
inline PartKey parseKey(const std::string& key) {
    const size_t slash = key.find('/');
    if (slash == std::string::npos) return {{}, 0, key};
    return {key.substr(0, slash), static_cast<size_t>(std::strtoul(key.c_str() + slash + 1, nullptr, 10)), {}};
}
inline bool hasPart(const EventDef& e, const std::string& key) {
    const PartKey k = parseKey(key);
    return k.id.empty() ? k.index < plainCount(e, k.holder) : findNode(e, k.id) != nullptr;
}

// The nodes right inside a holder, as indices. In the event itself also those whose holder is missing
inline std::vector<size_t> childNodes(const EventDef& e, const std::string& holder) {
    std::vector<size_t> out;
    for (size_t i = 0; i < e.nodes.size(); ++i) {
        const std::string& in = e.nodes[i].in;
        const NodeDef* parent = in.empty() ? nullptr : findNode(e, in);
        if (holder.empty() ? !parent || !holdsParts(parent->kind) : in == holder) out.push_back(i);
    }
    return out;
}

// What a part is in: the holder of a plain clip, or NodeDef::in when that is there
inline std::string holderOf(const EventDef& e, const std::string& key) {
    const PartKey k = parseKey(key);
    if (k.id.empty()) return k.holder;
    const NodeDef* n = findNode(e, k.id);
    const NodeDef* parent = n && !n->in.empty() ? findNode(e, n->in) : nullptr;
    return parent && holdsParts(parent->kind) ? parent->id : std::string();
}

// Its place in the row of its holder
inline size_t indexOf(const EventDef& e, const std::string& key) {
    const PartKey k = parseKey(key);
    if (k.id.empty()) return k.index;
    const std::string holder = holderOf(e, key);
    const std::vector<size_t> children = childNodes(e, holder);
    for (size_t i = 0; i < children.size(); ++i)
        if (e.nodes[children[i]].id == k.id) return plainCount(e, holder) + i;
    return 0;
}

inline bool isInside(const EventDef& e, std::string id, const std::string& ancestor) {
    for (size_t steps = 0; steps <= e.nodes.size() && !id.empty(); ++steps) {
        if (id == ancestor) return true;
        const NodeDef* n = findNode(e, id);
        id = n ? n->in : std::string();
    }
    return false;
}
inline uint32_t depthOf(const EventDef& e, std::string id) { // 1: right in the event
    uint32_t depth = 0;
    for (; !id.empty() && depth <= e.nodes.size(); ++depth) {
        const NodeDef* n = findNode(e, id);
        id = n ? n->in : std::string();
    }
    return depth;
}
inline uint32_t heightOf(const EventDef& e, const std::string& id) { // groups inside each other below it, itself included
    const NodeDef* n = findNode(e, id);
    if (!n || !holdsParts(n->kind)) return 0;
    uint32_t below = 0;
    for (const NodeDef& c : e.nodes)
        if (c.id != id && isInside(e, c.id, id) && holdsParts(c.kind)) below = std::max(below, depthOf(e, c.id) - depthOf(e, id));
    return below + 1;
}

// The keys someone holds (a selection), which change when a plain list becomes nodes
using Keys = std::vector<std::string*>;

// The node of a part. A plain clip becomes one, and with it the list it is in: the sound stays the same
inline std::string nodeOf(EventDef& e, const std::string& key, const Keys& keep = {}) {
    const PartKey k = parseKey(key);
    if (!k.id.empty()) return k.id;
    const size_t count = plainCount(e, k.holder);
    if (k.index >= count) return {};
    expandClips(e, k.holder);
    const std::vector<size_t> children = childNodes(e, k.holder);
    for (std::string* held : keep) {
        const PartKey h = parseKey(*held);
        if (h.id.empty() && !held->empty() && h.holder == k.holder && h.index < count) *held = e.nodes[children[h.index]].id;
    }
    return e.nodes[children[k.index]].id;
}

// Whether the part can be put there: tracks lie in the event itself, nothing goes into itself or too deep
inline bool canMove(const EventDef& e, const std::string& key, const std::string& holder) {
    const PartKey k = parseKey(key);
    const NodeDef* into = holder.empty() ? nullptr : findNode(e, holder);
    if (!hasPart(e, key) || (!holder.empty() && (!into || !holdsParts(into->kind)))) return false;
    if (k.id.empty()) return true;
    if (holder.empty()) return true;
    return findNode(e, k.id)->kind != NodeKind::Track && !isInside(e, holder, k.id) && depthOf(e, holder) + heightOf(e, k.id) <= kMaxNesting;
}

// Moves a part before the index-th of a holder (as counted now, with the part itself still in its old place). Returns its new key, or empty
inline std::string movePart(EventDef& e, const std::string& key, const std::string& holder, size_t index, Part part = Part::Body, const Keys& keep = {}) {
    if (!canMove(e, key, holder)) return {};
    const PartKey k = parseKey(key);
    const std::string from = holderOf(e, key);
    if (k.id.empty() && part == Part::Body && plainClips(e, holder) && index <= plainCount(e, holder) &&
        (plainCount(e, holder) > 0 || childNodes(e, holder).empty())) {
        // From list to list
        std::vector<ClipRef>& a = *plainClips(e, k.holder);
        std::vector<float>& wa = plainWeights(e, k.holder);
        const ClipRef clip = a[k.index];
        const float weight = k.index < wa.size() ? wa[k.index] : 1.0f;
        const auto even = [](std::vector<float>& w) {
            if (std::all_of(w.begin(), w.end(), [](float v) { return v == 1.0f; })) w.clear();
        };
        wa.resize(a.size(), 1.0f);
        a.erase(a.begin() + static_cast<std::ptrdiff_t>(k.index));
        wa.erase(wa.begin() + static_cast<std::ptrdiff_t>(k.index));
        if (k.holder == holder && k.index < index) --index;
        std::vector<ClipRef>& b = *plainClips(e, holder);
        std::vector<float>& wb = plainWeights(e, holder);
        wb.resize(b.size(), 1.0f);
        b.insert(b.begin() + static_cast<std::ptrdiff_t>(index), clip);
        wb.insert(wb.begin() + static_cast<std::ptrdiff_t>(index), weight);
        even(wb);
        if (k.holder != holder) even(plainWeights(e, k.holder));
        return plainKey(holder, index);
    }
    const std::string id = nodeOf(e, key, keep);
    if (index < plainCount(e, holder)) nodeOf(e, plainKey(holder, 0), keep); // it goes between plain clips: those become nodes too
    const std::vector<size_t> row = childNodes(e, holder);
    const size_t place = index - std::min(index, plainCount(e, holder));
    std::string before = place < row.size() ? e.nodes[row[place]].id : std::string();
    if (before == id) before = place + 1 < row.size() ? e.nodes[row[place + 1]].id : std::string();
    NodeDef n = *findNode(e, id);
    const std::string oldParam = whenParamOf(e, n);
    const auto picksBy = [&](const std::string& h) { return containerOf(e, h) == Container::Switch || containerOf(e, h) == Container::Blend; };
    std::erase_if(e.nodes, [&](const NodeDef& o) { return o.id == id; });
    n.in = holder;
    n.part = holder.empty() && n.kind != NodeKind::Track ? part : Part::Body;
    if (from != holder && (!picksBy(holder) || n.part != Part::Body || whenParamOf(e, n) != oldParam)) n.when.clear();
    if (!usesAt(e, n)) n.at = 0.0f;
    size_t at = e.nodes.size();
    for (size_t i = 0; i < e.nodes.size(); ++i)
        if (e.nodes[i].id == before) at = i;
    e.nodes.insert(e.nodes.begin() + static_cast<std::ptrdiff_t>(at), std::move(n));
    return id;
}

inline void removePart(EventDef& e, const std::string& key) {
    const PartKey k = parseKey(key);
    if (k.id.empty()) {
        std::vector<ClipRef>* clips = plainClips(e, k.holder);
        if (!clips || k.index >= clips->size()) return;
        std::vector<float>& weights = plainWeights(e, k.holder);
        if (k.index < weights.size()) weights.erase(weights.begin() + static_cast<std::ptrdiff_t>(k.index));
        clips->erase(clips->begin() + static_cast<std::ptrdiff_t>(k.index));
        return;
    }
    std::vector<std::string> gone;
    for (const NodeDef& n : e.nodes)
        if (isInside(e, n.id, k.id)) gone.push_back(n.id);
    std::erase_if(e.nodes, [&](const NodeDef& n) { return std::find(gone.begin(), gone.end(), n.id) != gone.end(); });
    std::erase_if(e.curves, [&](const CurveDef& c) {
        const size_t dot = c.target.rfind('.');
        return dot != std::string::npos && std::find(gone.begin(), gone.end(), c.target.substr(0, dot)) != gone.end();
    });
}

// The new id must be free (freeId)
inline void renamePart(EventDef& e, const std::string& from, const std::string& to) {
    for (NodeDef& n : e.nodes) {
        if (n.id == from) n.id = to;
        if (n.in == from) n.in = to;
    }
    for (CurveDef& c : e.curves)
        if (const size_t dot = c.target.rfind('.'); dot != std::string::npos && c.target.substr(0, dot) == from) c.target = to + c.target.substr(dot);
}

// A copy right after it, with all that is inside and the curves on it. Returns its key
inline std::string duplicatePart(EventDef& e, const std::string& key) {
    const PartKey k = parseKey(key);
    if (!hasPart(e, key)) return {};
    if (k.id.empty()) {
        std::vector<ClipRef>& clips = *plainClips(e, k.holder);
        std::vector<float>& weights = plainWeights(e, k.holder);
        const ClipRef clip = clips[k.index];
        if (k.index < weights.size()) {
            const float weight = weights[k.index];
            weights.insert(weights.begin() + static_cast<std::ptrdiff_t>(k.index), weight);
        }
        clips.insert(clips.begin() + static_cast<std::ptrdiff_t>(k.index), clip);
        return plainKey(k.holder, k.index + 1);
    }
    std::vector<NodeDef> copies;
    for (const NodeDef& n : e.nodes)
        if (isInside(e, n.id, k.id)) copies.push_back(n);
    std::vector<std::pair<std::string, std::string>> names;
    size_t at = 0;
    for (size_t i = 0; i < e.nodes.size(); ++i)
        if (isInside(e, e.nodes[i].id, k.id)) at = i + 1;
    for (NodeDef& n : copies) { // one at a time, so the next free id knows the ones before
        names.emplace_back(n.id, freeId(e, n.id));
        n.id = names.back().second;
        e.nodes.insert(e.nodes.begin() + static_cast<std::ptrdiff_t>(at++), n);
    }
    const auto renamed = [&](const std::string& id) {
        for (const auto& [old, now] : names)
            if (old == id) return now;
        return std::string();
    };
    for (const auto& [old, now] : names) {
        NodeDef& n = *findNode(e, now);
        if (old != k.id)
            if (const std::string in = renamed(n.in); !in.empty()) n.in = in;
    }
    const std::vector<CurveDef> curves = e.curves;
    for (CurveDef c : curves) {
        const size_t dot = c.target.rfind('.');
        const std::string now = dot == std::string::npos ? std::string() : renamed(c.target.substr(0, dot));
        if (now.empty()) continue;
        c.target = now + c.target.substr(dot);
        e.curves.push_back(std::move(c));
    }
    return renamed(k.id);
}

// One more clip at the end of a holder. at: seconds, where the holder has times
inline std::string addClip(EventDef& e, const std::string& holder, const std::string& file, float at = 0.0f) {
    std::vector<ClipRef>* clips = plainClips(e, holder);
    if (clips && at <= 0.0f && (childNodes(e, holder).empty() || !clips->empty())) {
        std::vector<float>& weights = plainWeights(e, holder);
        if (!weights.empty()) weights.resize(clips->size(), 1.0f), weights.push_back(1.0f);
        clips->push_back({file, {}});
        return plainKey(holder, clips->size() - 1);
    }
    NodeDef n;
    n.id = freeId(e, file);
    n.in = holder;
    n.clip.name = file;
    n.at = std::max(at, 0.0f);
    e.nodes.push_back(n);
    return n.id;
}

inline std::string addGroup(EventDef& e, const std::string& holder, NodeKind kind, const char* wish) {
    NodeDef n;
    n.id = freeId(e, wish);
    n.in = kind == NodeKind::Track ? std::string() : holder;
    n.kind = kind;
    e.nodes.push_back(n);
    return n.id;
}

// Puts parts of one holder into a new group in their place. What plays together goes on doing so (layer), else the group is a random one.
// Returns its id; empty: they are not all in one holder, or a track is among them
inline bool canGroup(const EventDef& e, const std::vector<std::string>& keys) {
    if (keys.empty()) return false;
    const std::string holder = holderOf(e, keys.front());
    return depthOf(e, holder) < kMaxNesting && std::all_of(keys.begin(), keys.end(), [&](const std::string& key) {
               return hasPart(e, key) && holderOf(e, key) == holder && !isTrack(e, key) && depthOf(e, holder) + 1 + (parseKey(key).id.empty() ? 0 : heightOf(e, key)) <= kMaxNesting;
           });
}
inline std::string groupParts(EventDef& e, std::vector<std::string> keys) {
    if (!canGroup(e, keys)) return {};
    std::sort(keys.begin(), keys.end(), [&](const std::string& a, const std::string& b) { return indexOf(e, a) < indexOf(e, b); });
    const std::string holder = holderOf(e, keys.front());
    const bool plain = parseKey(keys.front()).id.empty(), together = containerOf(e, holder) == Container::Layer;
    Keys keep;
    for (std::string& key : keys) keep.push_back(&key);
    for (std::string& key : keys) key = nodeOf(e, key, keep);
    NodeDef g;
    g.id = freeId(e, "group");
    g.kind = NodeKind::Group;
    g.in = holder;
    g.container = together ? Container::Layer : Container::Random;
    const NodeDef first = *findNode(e, keys.front());
    g.when = first.when;
    g.part = first.part;
    g.at = first.at;
    if (g.part != Part::Body) g.container = Container::Layer; // a start or end plays all of its parts
    for (const std::string& key : keys) g.at = std::min(g.at, findNode(e, key)->at);
    g.weight = 1.0f;
    size_t at = 0;
    for (size_t i = 0; i < e.nodes.size(); ++i)
        if (e.nodes[i].id == first.id) at = i;
    e.nodes.insert(e.nodes.begin() + static_cast<std::ptrdiff_t>(at), g);
    for (const std::string& key : keys) {
        NodeDef& n = *findNode(e, key);
        n.in = g.id;
        n.part = Part::Body;
        n.when.clear();
        n.at = together ? n.at - g.at : 0.0f;
    }
    if (plain) { // back to lists where nothing needs parts
        compactClips(e, g.id);
        compactClips(e, holder);
    }
    return g.id;
}

// Takes a group or track away and leaves what is in it in its place, as loud and as late as it was
inline void ungroupPart(EventDef& e, const std::string& id) {
    if (!findNode(e, id)) return;
    const bool plain = plainCount(e, id) > 0;
    if (plain) expandClips(e, id);
    const NodeDef g = *findNode(e, id);
    if (!holdsParts(g.kind)) return;
    std::vector<NodeDef> inside;
    for (const size_t i : childNodes(e, id)) inside.push_back(e.nodes[i]);
    std::erase_if(e.nodes, [&](const NodeDef& n) { return n.in == id; });
    size_t at = 0;
    for (size_t i = 0; i < e.nodes.size(); ++i)
        if (e.nodes[i].id == id) at = i;
    e.nodes.erase(e.nodes.begin() + static_cast<std::ptrdiff_t>(at));
    std::erase_if(e.curves, [&](const CurveDef& c) { return c.target.size() > id.size() && c.target.compare(0, id.size() + 1, id + '.') == 0; });
    for (NodeDef& n : inside) {
        n.in = g.in;
        n.when = g.when;
        n.part = g.part;
        n.volume *= g.volume;
        n.pitch *= g.pitch;
        n.chance *= g.chance;
        n.at += g.at;
        if (!usesAt(e, n)) n.at = 0.0f;
        e.nodes.insert(e.nodes.begin() + static_cast<std::ptrdiff_t>(at++), n);
    }
    if (plain) compactClips(e, g.in); // a list again where nothing needs parts
}

// Whether each round of a looping event of one clip would be as long and sound as the one before: nothing moves its pitch away from the one its
// length is counted with, and nothing is rolled again or faded each time
inline bool sameRounds(const EventDef& e) {
    if (e.pitchRandom != 0.0f || e.doppler != 0.0f || e.pitchAtMin != 1.0f || e.pitchAtMax != 1.0f) return false;
    const auto movesPitch = [](const CurveDef& c) { return c.target == "pitch" || (c.target.size() > 6 && c.target.compare(c.target.size() - 6, 6, ".pitch") == 0); };
    return std::none_of(e.curves.begin(), e.curves.end(), movesPitch) && std::none_of(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) {
               return n.pitchRandom != 0.0f || n.volumeRandom != 0.0f || n.chance != 1.0f || n.fadeIn > 0.0f || n.fadeOut > 0.0f || n.loop;
           });
}

// Without a timeline each clip of a looping event loops by itself, with one all of it comes round together (comesRound): a short clip then waits for
// the longest, and each round picks again. For an event that just began to come round: the clips loop by themselves instead, so it sounds the same.
// One clip alone may come round if its rounds are the same. True: they loop now
inline bool keepLoops(EventDef& e) {
    if (!comesRound(e)) return false;
    const auto body = [&](const std::string& id) {
        for (const NodeDef* n = findNode(e, id); n; n = n->in.empty() ? nullptr : findNode(e, n->in))
            if (n->part != Part::Body) return false;
        return true;
    };
    std::vector<std::string> lists;
    size_t count = e.clips.size();
    if (count > 0) lists.push_back({});
    for (const NodeDef& n : e.nodes) {
        if (!body(n.id)) continue;
        if (n.kind == NodeKind::Synth) return false; // it can't loop by itself
        count += n.kind == NodeKind::Clip ? 1 : n.clips.size();
        if (!n.clips.empty()) lists.push_back(n.id);
    }
    if (count == 0 || (count == 1 && sameRounds(e))) return false;
    for (const std::string& list : lists) expandClips(e, list);
    for (NodeDef& n : e.nodes)
        if (n.kind == NodeKind::Clip && body(n.id)) n.loop = true;
    e.loop = false;
    e.repeatMin = e.repeatMax = 0.0f; // the loop kept it from counting
    return true;
}

// What plays now goes onto a track: several clips to choose from as one group, a layer as it is, one below the other. It sounds the same
inline void useTimeline(EventDef& e) {
    std::vector<std::string> body;
    const bool layer = e.container == Container::Layer;
    const auto bodies = [&] {
        body.clear();
        for (const size_t i : childNodes(e, {}))
            if (e.nodes[i].kind != NodeKind::Track && e.nodes[i].part == Part::Body) body.push_back(e.nodes[i].id);
    };
    bodies();
    const size_t count = e.clips.size() + body.size();
    if (count == 1 || layer) expandClips(e);
    const std::string track = addGroup(e, {}, NodeKind::Track, "track");
    std::rotate(e.nodes.begin(), e.nodes.end() - 1, e.nodes.end()); // before what lies on it
    if (count > 1 && !layer) {
        NodeDef g;
        g.id = freeId(e, "group");
        g.kind = NodeKind::Group;
        g.in = track;
        g.container = e.container;
        g.avoid = e.avoid;
        g.clips = std::exchange(e.clips, {});
        g.weights = std::exchange(e.weights, {});
        for (const std::string& id : body) findNode(e, id)->in = g.id;
        e.nodes.insert(e.nodes.begin() + 1, std::move(g));
    } else if (count > 0) {
        bodies();
        for (const std::string& id : body) {
            NodeDef& n = *findNode(e, id);
            n.in = track;
            n.when.clear();
        }
    }
    e.container = Container::Random;
    e.avoid = EventDef{}.avoid;
}

// Without tracks: what was on them plays together, at the same times. Not when the event picks among other parts: those on the tracks would join them
inline bool canDropTimeline(const EventDef& e) {
    size_t tracks = 0, root = e.clips.size(), on = 0;
    for (const NodeDef& n : e.nodes) {
        if (n.kind == NodeKind::Track) ++tracks, on += childNodes(e, n.id).size();
        else if (n.in.empty() && n.part == Part::Body) ++root;
    }
    return tracks > 0 && (on == 0 || root == 0 || root + on == 1 || e.container == Container::Layer);
}
inline void dropTimeline(EventDef& e) {
    if (!canDropTimeline(e)) return;
    std::vector<std::string> tracks;
    size_t on = 0;
    for (const NodeDef& n : e.nodes)
        if (n.kind == NodeKind::Track) tracks.push_back(n.id), on += childNodes(e, n.id).size();
    if (on > 1) e.container = Container::Layer;
    for (const std::string& t : tracks) ungroupPart(e, t);
    if (e.container == Container::Layer) compactClips(e);
    // One group that is all of the event is the event itself again
    if (!e.clips.empty() || e.container != Container::Random) return;
    std::string only;
    for (const size_t i : childNodes(e, {}))
        if (e.nodes[i].part == Part::Body) {
            if (!only.empty()) return;
            only = e.nodes[i].id;
        }
    const NodeDef* g = only.empty() ? nullptr : findNode(e, only);
    if (!g) return;
    if (!holdsParts(g->kind)) {
        compactClips(e);
        return;
    }
    const bool curved = std::any_of(e.curves.begin(), e.curves.end(), [&](const CurveDef& c) { return c.target.compare(0, only.size() + 1, only + '.') == 0; });
    if (curved || g->at > 0.0f || g->chance != 1.0f || g->volume != 1.0f || g->volumeRandom != 0.0f || g->pitch != 1.0f || g->pitchRandom != 0.0f || (!g->param.empty() && g->param != e.param)) return;
    const NodeDef group = *g;
    e.container = group.container;
    e.avoid = group.avoid;
    e.clips = group.clips;
    e.weights = group.weights;
    std::erase_if(e.nodes, [&](const NodeDef& n) { return n.id == only; });
    for (NodeDef& n : e.nodes)
        if (n.in == only) n.in.clear();
    compactClips(e);
}

} // namespace mkaudio::tool
