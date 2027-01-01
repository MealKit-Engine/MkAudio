#pragma once

// Editing effects, sends and snapshots (mkaudio/EventParts.h, BusDef, SnapshotDef) without any drawing: the order of the mixer's strips, moving
// effects between buses with the snapshots that name them, and turning an edit into "set" lines of a snapshot.
#include "mkaudio/Events.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio::tool {

inline constexpr const char* kStandardBuses[] = {"master", "music", "sfx", "ui", "voice"}; // the runtime creates them from the start
inline bool knownBus(const EventFile& f, const std::string& name) {
    return std::any_of(std::begin(kStandardBuses), std::end(kStandardBuses), [&](const char* b) { return name == b; }) ||
           std::any_of(f.buses.begin(), f.buses.end(), [&](const BusDef& b) { return b.name == name; });
}

// ---------------------------------------------------------------- Numbers

inline constexpr float kFaderLow = -60.0f, kFaderHigh = 12.0f; // dB; the bottom is silent
inline float toDb(float gain) { return gain > 0.0f ? 20.0f * std::log10(gain) : -INFINITY; }
inline float toGain(float db) { return db <= kFaderLow ? 0.0f : std::pow(10.0f, db / 20.0f); }
// What a fader writes: 0 dB is exactly 1, and the rest short numbers
inline float faderGain(float db) { return db <= kFaderLow ? 0.0f : std::round(std::pow(10.0f, std::min(db, kFaderHigh) / 20.0f) * 10000.0f) / 10000.0f; }

inline int keyIndex(EffectKind kind, std::string_view name) {
    const auto keys = effectKeys(kind);
    for (size_t i = 0; i < keys.size(); ++i)
        if (name == keys[i].name) return static_cast<int>(i);
    return -1;
}
inline float valueOf(const EffectDef& d, std::string_view key) {
    const int i = keyIndex(d.kind, key);
    return i < 0 ? 0.0f : d.values[i];
}
inline void setValue(EffectDef& d, std::string_view key, float v) {
    if (const int i = keyIndex(d.kind, key); i >= 0) d.values[i] = v;
}

template <class T>
auto effectIn(T& effects, const std::string& id) -> decltype(effects.data()) {
    const auto at = std::find_if(effects.begin(), effects.end(), [&](const EffectDef& d) { return d.id == id; });
    return at == effects.end() ? nullptr : &*at;
}
template <class T>
auto sendIn(T& sends, const std::string& bus) -> decltype(sends.data()) {
    const auto at = std::find_if(sends.begin(), sends.end(), [&](const SendDef& s) { return s.bus == bus; });
    return at == sends.end() ? nullptr : &*at;
}
inline BusDef* busIn(EventFile& file, const std::string& name) {
    const auto at = std::find_if(file.buses.begin(), file.buses.end(), [&](const BusDef& b) { return b.name == name; });
    return at == file.buses.end() ? nullptr : &*at;
}
inline const BusDef* busIn(const EventFile& file, const std::string& name) { return busIn(const_cast<EventFile&>(file), name); }
// The bus as the game has it: a standard one the file doesn't mention has the defaults
inline BusDef busOf(const EventFile& file, const std::string& name) {
    if (const BusDef* b = busIn(file, name)) return *b;
    BusDef b;
    b.name = name;
    return b;
}
inline BusDef& makeBus(EventFile& file, const std::string& name) {
    if (BusDef* b = busIn(file, name)) return *b;
    file.buses.push_back(busOf(file, name));
    return file.buses.back();
}
inline std::string busText(const BusDef& bus) { // the same text, the same bus
    EventFile one;
    one.buses.push_back(bus);
    return writeEvents(one);
}
inline std::string snapshotText(const SnapshotDef& s) {
    EventFile one;
    one.snapshots.push_back(s);
    return writeEvents(one);
}

// An id no effect of the bus has yet
inline std::string freeEffectId(const std::vector<EffectDef>& effects, const std::string& wish) {
    EventDef e;
    e.effects = effects;
    return freeId(e, wish);
}

// ---------------------------------------------------------------- The strips

struct Strip {
    std::string name;
    int depth = 0;       // below master
    bool back = false;   // a return: buses or events send to it, and nothing plays on it
};

inline std::vector<std::string> busNames(const EventFile& file) { // the standard ones first
    std::vector<std::string> out(std::begin(kStandardBuses), std::end(kStandardBuses));
    for (const BusDef& b : file.buses)
        if (std::find(out.begin(), out.end(), b.name) == out.end()) out.push_back(b.name);
    return out;
}

inline bool isReturn(const EventFile& file, const std::string& bus) {
    const auto sends = [&](const auto& d) { return sendIn(d.sends, bus) != nullptr; };
    if (std::find(std::begin(kStandardBuses), std::end(kStandardBuses), bus) != std::end(kStandardBuses)) return false;
    if (std::none_of(file.buses.begin(), file.buses.end(), sends) && std::none_of(file.events.begin(), file.events.end(), sends)) return false;
    return std::none_of(file.events.begin(), file.events.end(), [&](const EventDef& e) { return e.bus == bus; }) &&
           std::none_of(file.music.begin(), file.music.end(), [&](const MusicDef& m) { return m.bus == bus; });
}

// A bus stands after the one it goes into, returns at the right, master last. Buses in a circle go under master, as the mixer has them
inline std::vector<Strip> strips(const EventFile& file) {
    const std::vector<std::string> names = busNames(file);
    std::vector<Strip> out, returns;
    std::vector<std::string> done{"master"};
    const std::function<void(const std::string&, int, bool)> add = [&](const std::string& name, int depth, bool inReturn) {
        if (std::find(done.begin(), done.end(), name) != done.end()) return;
        done.push_back(name);
        const bool back = inReturn || isReturn(file, name);
        (back ? returns : out).push_back({name, depth, back});
        for (const std::string& n : names)
            if (busOf(file, n).parent == name) add(n, depth + 1, back);
    };
    for (const std::string& n : names) {
        const std::string parent = busOf(file, n).parent;
        if (n != "master" && (parent == "master" || std::find(names.begin(), names.end(), parent) == names.end())) add(n, 0, false);
    }
    for (const std::string& n : names) add(n, 0, false);
    out.insert(out.end(), returns.begin(), returns.end());
    out.push_back({"master", 0, false});
    return out;
}

// Whether the sound of `from` gets to `to`, through parents and sends
inline bool reaches(const EventFile& file, const std::string& from, const std::string& to) {
    std::vector<std::string> next{from}, seen;
    while (!next.empty()) {
        const std::string at = std::move(next.back());
        next.pop_back();
        if (at == to) return true;
        if (std::find(seen.begin(), seen.end(), at) != seen.end()) continue;
        seen.push_back(at);
        if (at == "master") continue;
        const BusDef b = busOf(file, at);
        next.push_back(b.parent);
        for (const SendDef& s : b.sends) next.push_back(s.bus);
    }
    return false;
}
// The mixer leaves out a send that would come round, and those of master
inline bool canSend(const EventFile& file, const std::string& from, const std::string& to) { return from != "master" && from != to && !reaches(file, to, from); }

// ---------------------------------------------------------------- Effects and those who name them

// "drive" of the effect "grit": "grit.drive"
inline bool isOf(const std::string& what, const std::string& effect) { return what.size() > effect.size() && what[effect.size()] == '.' && what.compare(0, effect.size(), effect) == 0; }

// Curves of a bus (BusDef::curves) about an effect go where it goes, with their parameters; `to` empty: they are gone
inline void moveCurves(EventFile& file, const std::string& bus, const std::string& id, const std::string& toBus, const std::string& to) {
    BusDef* from = busIn(file, bus);
    if (!from) return;
    if (to.empty()) std::erase_if(from->curves, [&](const CurveDef& c) { return isOf(c.target, id); });
    std::vector<CurveDef> moved;
    std::vector<ParamDef> theirs;
    for (CurveDef& c : from->curves) {
        if (!isOf(c.target, id)) continue;
        c.target = to + c.target.substr(id.size());
        if (bus == toBus) continue;
        moved.push_back(c);
        for (const ParamDef& p : from->params)
            if (p.name == c.from) theirs.push_back(p);
    }
    if (moved.empty()) return;
    std::erase_if(from->curves, [&](const CurveDef& c) { return isOf(c.target, to) && std::any_of(moved.begin(), moved.end(), [&](const CurveDef& m) { return m.target == c.target; }); });
    BusDef& target = makeBus(file, toBus); // `from` may move
    for (const ParamDef& p : theirs)
        if (std::none_of(target.params.begin(), target.params.end(), [&](const ParamDef& o) { return o.name == p.name; })) target.params.push_back(p);
    target.curves.insert(target.curves.end(), moved.begin(), moved.end());
}

// The sets of all snapshots about this effect of the bus go on with another bus and id; `to` empty: they are gone
inline void moveSets(EventFile& file, const std::string& bus, const std::string& id, const std::string& toBus, const std::string& to) {
    moveCurves(file, bus, id, toBus, to);
    for (SnapshotDef& s : file.snapshots) {
        if (to.empty()) std::erase_if(s.sets, [&](const SnapshotSet& x) { return x.bus == bus && isOf(x.what, id); });
        for (SnapshotSet& x : s.sets)
            if (x.bus == bus && isOf(x.what, id)) x.what = to + x.what.substr(id.size()), x.bus = toBus;
    }
}
inline void removeEffect(EventFile& file, const std::string& bus, const std::string& id) {
    if (BusDef* b = busIn(file, bus)) std::erase_if(b->effects, [&](const EffectDef& d) { return d.id == id; });
    moveSets(file, bus, id, bus, {});
}
inline void renameEffect(EventFile& file, const std::string& bus, const std::string& id, const std::string& to) {
    BusDef* b = busIn(file, bus);
    EffectDef* d = b ? effectIn(b->effects, id) : nullptr;
    if (!d) return;
    d->id = to;
    moveSets(file, bus, id, bus, to);
}
// To the place before `at` (a count: the end) of a bus, also of the same one. false: that bus has no room. id: what it is called there
inline bool moveEffect(EventFile& file, const std::string& from, std::string& id, const std::string& to, size_t at, bool copy) {
    const BusDef source = busOf(file, from);
    const EffectDef* found = effectIn(source.effects, id);
    if (!found) return false;
    EffectDef moved = *found;
    const size_t was = static_cast<size_t>(found - source.effects.data());
    const bool same = from == to;
    if ((copy || !same) && busOf(file, to).effects.size() >= kMaxBusEffects) return false;
    BusDef& target = makeBus(file, to);
    if (same && !copy) {
        target.effects.erase(target.effects.begin() + static_cast<std::ptrdiff_t>(was));
        if (at > was) --at;
    } else {
        moved.id = freeEffectId(target.effects, moved.id);
    }
    if (moved.sidechain == to) moved.sidechain.clear();
    target.effects.insert(target.effects.begin() + static_cast<std::ptrdiff_t>(std::min(at, target.effects.size())), moved);
    if (!copy && !same) {
        std::vector<EffectDef>& left = busIn(file, from)->effects;
        std::erase_if(left, [&](const EffectDef& d) { return d.id == id; });
        moveSets(file, from, id, to, moved.id);
    }
    id = moved.id;
    return true;
}

// The same in an event, whose curves name its effects and sends
inline void renameTarget(EventDef& e, const std::string& from, const std::string& to) { // of an effect; `to` empty: the curves are gone
    if (to.empty()) std::erase_if(e.curves, [&](const CurveDef& c) { return isOf(c.target, from); });
    for (CurveDef& c : e.curves)
        if (isOf(c.target, from)) c.target = to + c.target.substr(from.size());
}

// ---------------------------------------------------------------- The fixed effects as free ones

inline bool hasEq(const BusDef& b) { return b.highpass > 0.0f || b.eqLow != 0.0f || b.eqMid != 0.0f || b.eqHigh != 0.0f; }
inline int fixedToFree(const BusDef& b) { return hasEq(b) + b.compressor + (b.echoTime > 0.0f); } // how many freeOrder makes

// EQ, compressor and echo of the bus become effects in front of the others, and what snapshots set of them goes along. The reverb stays, since the
// zones of a level set it: it played after these and is before them now, so the compressor works on the room too. The limiter is last either way
inline bool freeOrder(EventFile& file, const std::string& bus) {
    BusDef* b = busIn(file, bus);
    const int count = b ? fixedToFree(*b) : 0;
    if (!count || b->effects.size() + static_cast<size_t>(count) > kMaxBusEffects) return false;
    struct Same {
        const char *key, *name;
    };
    static constexpr Same kComp[] = {{"compThreshold", "threshold"}, {"compRatio", "ratio"}, {"compAttack", "attack"}, {"compRelease", "release"}, {"compMakeup", "makeup"}};
    static constexpr Same kEcho[] = {{"echoTime", "time"}, {"echoFeedback", "feedback"}, {"echoMix", "mix"}};
    static constexpr Same kEq[] = {{"highpass", "highpass"}, {"eqLow", "eqLow"}, {"eqLowHz", "eqLowHz"}, {"eqMid", "eqMid"}, {"eqMidHz", "eqMidHz"}, {"eqHigh", "eqHigh"}, {"eqHighHz", "eqHighHz"}};
    const BusDef plain;
    std::vector<EffectDef> made;
    const auto make = [&](EffectKind kind, const char* wish, const Same* same, size_t keys) {
        EffectDef d = defaultEffect(kind);
        std::vector<EffectDef> all = b->effects;
        all.insert(all.end(), made.begin(), made.end());
        d.id = freeEffectId(all, wish);
        for (size_t i = 0; i < keys; ++i) {
            for (const BusKey& k : busKeys())
                if (std::string_view(k.key.name) == same[i].key) {
                    setValue(d, same[i].name, b->*k.value);
                    b->*k.value = plain.*k.value;
                }
            for (SnapshotDef& s : file.snapshots)
                for (SnapshotSet& x : s.sets)
                    if (x.bus == bus && x.what == same[i].key) {
                        const bool off = x.what == "echoTime" && x.value <= 0.0f; // the effect has no 0: that is off
                        x.what = d.id + (off ? ".on" : std::string(".") + same[i].name);
                        if (off) x.value = 0.0f;
                    }
        }
        for (size_t i = 0; i < keys; ++i)
            for (CurveDef& c : b->curves)
                if (c.target == same[i].key) c.target = d.id + "." + same[i].name;
        made.push_back(std::move(d));
    };
    if (hasEq(*b)) make(EffectKind::Eq, "eq", kEq, std::size(kEq));
    if (b->compressor) {
        make(EffectKind::Compressor, "comp", kComp, std::size(kComp));
        made.back().sidechain = std::exchange(b->sidechain, {});
        b->compressor = false;
    }
    if (b->echoTime > 0.0f) make(EffectKind::Echo, "echo", kEcho, std::size(kEcho));
    b->effects.insert(b->effects.begin(), made.begin(), made.end());
    return true;
}

// ---------------------------------------------------------------- Snapshots

inline SnapshotSet* setIn(SnapshotDef& s, const std::string& bus, const std::string& what) {
    const auto at = std::find_if(s.sets.begin(), s.sets.end(), [&](const SnapshotSet& x) { return x.bus == bus && x.what == what; });
    return at == s.sets.end() ? nullptr : &*at;
}
inline void putSet(SnapshotDef& s, const std::string& bus, const std::string& what, float value) {
    if (SnapshotSet* x = setIn(s, bus, what)) x->value = value;
    else s.sets.push_back({bus, what, value});
}

// What a set is about: its range, and its place in a bus. value null: the bus has no such thing
struct SetTarget {
    EffectKey key{};
    float* value = nullptr;
    bool* on = nullptr; // "<effect>.on"
    const EffectDef* effect = nullptr;
    bool send = false;
    bool known() const { return value || on; }
    float now() const { return on ? (*on ? 1.0f : 0.0f) : value ? *value : 0.0f; }
    void put(float v) const {
        if (on) *on = v >= 0.5f;
        else if (value) *value = v;
    }
};
inline SetTarget setTarget(BusDef& bus, const std::string& what) {
    SetTarget t;
    if (what.rfind("send.", 0) == 0) { // by its beginning: a bus name can have dots
        t.send = true;
        t.key = {"send", 0.0f, kMaxSend, 0.0f, false, ""};
        if (SendDef* s = sendIn(bus.sends, what.substr(5))) t.value = &s->amount;
        return t;
    }
    const size_t dot = what.rfind('.');
    if (dot == std::string::npos) {
        for (const BusKey& k : busKeys())
            if (what == k.key.name) t.key = k.key, t.value = &(bus.*k.value);
        return t;
    }
    EffectDef* d = effectIn(bus.effects, what.substr(0, dot));
    if (!d) return t;
    t.effect = d;
    const std::string key = what.substr(dot + 1);
    if (key == "on") {
        t.key = {"on", 0.0f, 1.0f, 1.0f, false, ""};
        t.on = &d->on;
    } else if (const int i = keyIndex(d->kind, key); i >= 0) {
        t.key = effectKeys(d->kind)[static_cast<size_t>(i)];
        t.value = &d->values[i];
    }
    return t;
}

// The bus as it is with this snapshot alone at full. A snapshot can't turn on the fixed echo of a bus that has none, as in the mixer
inline BusDef withSnapshot(BusDef bus, const SnapshotDef& s) {
    for (const SnapshotBus& b : s.buses)
        if (b.bus == bus.name) bus.volume *= b.volume;
    for (const SnapshotSet& x : s.sets)
        if (x.bus == bus.name && (x.what != "echoTime" || bus.echoTime > 0.0f)) setTarget(bus, x.what).put(x.value);
    return bus;
}

// `edited` is what the user made of `shown`, which was withSnapshot(base, s). The values that changed go into the snapshot, everything else (a new
// effect, another order, a parent) into the bus
inline void recordEdit(BusDef& base, SnapshotDef& s, const BusDef& shown, BusDef edited) {
    if (edited.volume != shown.volume) {
        if (std::none_of(s.buses.begin(), s.buses.end(), [&](const SnapshotBus& b) { return b.bus == base.name; })) s.buses.push_back({base.name, 1.0f, 0.0f});
        float factor = 1.0f;
        if (base.volume > 0.0f) factor = std::round(edited.volume / base.volume * 10000.0f) / 10000.0f;
        else base.volume = edited.volume; // times nothing stays nothing
        for (SnapshotBus& b : s.buses)
            if (b.bus == base.name) b.volume = std::exchange(factor, 1.0f); // several of one bus multiply: the first has it all
    }
    edited.volume = base.volume;
    BusDef was = shown;
    const auto value = [&](const std::string& what) {
        const SetTarget now = setTarget(edited, what), before = setTarget(was, what), file = setTarget(base, what);
        if (!now.known() || !before.known() || !file.known()) return; // new
        if (now.now() != before.now()) putSet(s, base.name, what, now.now());
        now.put(file.now());
    };
    for (const BusKey& k : busKeys()) value(k.key.name);
    for (const SendDef& d : std::vector<SendDef>(edited.sends)) value("send." + d.bus);
    const std::vector<EffectDef> all = edited.effects;
    for (const EffectDef& d : all) {
        const EffectDef* before = effectIn(was.effects, d.id);
        if (const size_t i = static_cast<size_t>(&d - all.data()); !before && i < was.effects.size() && was.effects[i].kind == d.kind && !effectIn(edited.effects, was.effects[i].id)) {
            if (const EffectDef* file = effectIn(base.effects, was.effects[i].id)) { // a new name only
                edited.effects[i] = *file;
                edited.effects[i].id = d.id;
            }
            continue;
        }
        if (!before || before->kind != d.kind) continue;
        value(d.id + ".on");
        for (const EffectKey& k : effectKeys(d.kind)) value(d.id + "." + k.name);
    }
    base = std::move(edited);
}

// Without the bus (a standard one is left as it comes) and what snapshots set of it that isn't there anymore. An output preset that sets nothing
// after that goes too. Sends and parents that name the bus stay: Problems lists them
inline void dropBus(EventFile& file, const std::string& name) {
    std::erase_if(file.buses, [&](const BusDef& b) { return b.name == name; });
    const bool stays = knownBus(file, name);
    BusDef left = busOf(file, name);
    for (size_t i = 0; i < file.snapshots.size();) {
        SnapshotDef& s = file.snapshots[i];
        size_t gone = std::erase_if(s.sets, [&](const SnapshotSet& x) { return x.bus == name && (!stays || !setTarget(left, x.what).known()); });
        if (!stays) gone += std::erase_if(s.buses, [&](const SnapshotBus& b) { return b.bus == name; });
        if (gone && s.output && s.sets.empty() && s.buses.empty()) file.snapshots.erase(file.snapshots.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
}

// Of an output preset, also the effects on master that are off and that no other snapshot names: nothing would turn them on
inline void dropSnapshot(EventFile& file, const std::string& name) {
    const auto at = std::find_if(file.snapshots.begin(), file.snapshots.end(), [&](const SnapshotDef& s) { return s.name == name; });
    if (at == file.snapshots.end()) return;
    const SnapshotDef gone = *at;
    file.snapshots.erase(at);
    if (!gone.output) return;
    for (const SnapshotSet& x : gone.sets) {
        if (x.bus != "master" || !x.what.ends_with(".on")) continue;
        const std::string id = x.what.substr(0, x.what.size() - 3);
        const BusDef* master = busIn(std::as_const(file), "master");
        const EffectDef* d = master ? effectIn(master->effects, id) : nullptr;
        const bool named = std::any_of(file.snapshots.begin(), file.snapshots.end(), [&](const SnapshotDef& s) {
            return std::any_of(s.sets.begin(), s.sets.end(), [&](const SnapshotSet& o) { return o.bus == "master" && isOf(o.what, id); });
        });
        if (d && !d->on && !named) removeEffect(file, "master", id);
    }
}

// ---------------------------------------------------------------- Output presets

enum class OutputTemplate : uint8_t { Headphones, Tv, Night };
inline constexpr const char* kOutputNames[] = {"headphones", "tv", "night"};

// Effects on master that are off, and a snapshot that turns them on. The new snapshot's name, empty: master has no room for them
inline std::string addOutput(EventFile& file, OutputTemplate which, bool& limiterTurnedOn) {
    std::vector<std::pair<std::string, EffectDef>> parts;
    const auto part = [&](const char* id, EffectKind kind, std::initializer_list<std::pair<const char*, float>> values) {
        EffectDef d = defaultEffect(kind);
        d.on = false;
        for (const auto& [key, v] : values) setValue(d, key, v);
        parts.emplace_back(id, std::move(d));
    };
    switch (which) {
    case OutputTemplate::Headphones: part("phones", EffectKind::Stereo, {{"width", 0.85f}, {"cross", 0.3f}}); break;
    case OutputTemplate::Tv:
        part("tv", EffectKind::Compressor, {{"threshold", -24.0f}, {"ratio", 2.5f}, {"makeup", 4.0f}});
        part("tveq", EffectKind::Eq, {{"highpass", 70.0f}, {"eqMid", 2.0f}, {"eqMidHz", 2500.0f}});
        break;
    case OutputTemplate::Night:
        part("night", EffectKind::Compressor, {{"threshold", -30.0f}, {"ratio", 4.0f}, {"attack", 0.005f}, {"release", 0.3f}, {"makeup", 8.0f}});
        part("nighteq", EffectKind::Eq, {{"eqLow", -4.0f}});
        break;
    }
    if (busOf(file, "master").effects.size() + parts.size() > kMaxBusEffects) return {};
    BusDef& master = makeBus(file, "master");
    limiterTurnedOn = !master.limiter && std::none_of(master.effects.begin(), master.effects.end(), [](const EffectDef& d) { return d.kind == EffectKind::Limiter && d.on; });
    if (limiterTurnedOn) master.limiter = true;
    SnapshotDef s;
    s.output = true;
    const std::string wish = kOutputNames[static_cast<size_t>(which)];
    s.name = wish;
    for (int n = 2; std::any_of(file.snapshots.begin(), file.snapshots.end(), [&](const SnapshotDef& o) { return o.name == s.name; }); ++n) s.name = wish + "_" + std::to_string(n);
    for (auto& [id, d] : parts) {
        d.id = freeEffectId(master.effects, id);
        s.sets.push_back({"master", d.id + ".on", 1.0f});
        master.effects.push_back(std::move(d));
    }
    file.snapshots.push_back(s);
    return s.name;
}

// The nearest bus with HDR on the way of a sound on this bus, empty: none
inline std::string hdrBus(const EventFile& file, std::string bus) {
    for (int i = 0; i < 64; ++i) {
        const BusDef b = busOf(file, bus);
        if (b.hdrWindow > 0.0f) return bus;
        if (bus == "master") break;
        bus = b.parent;
    }
    return {};
}

} // namespace mkaudio::tool
