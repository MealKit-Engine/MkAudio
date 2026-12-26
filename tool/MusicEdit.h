#pragma once

// Edits of a music track without any drawing: where its beats and bars are, its sections, and names that change together with everything that uses
// them. An `enter` line stands in the track that is entered, so renaming a track or a section also touches other tracks.
#include "mkaudio/Events.h"
#include "mkaudio/Mixer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <numeric>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio::tool {

inline constexpr uint32_t kStemsMost = kMusicStems; // kMaxStems of the runtime: plain stems and those with settings together

// ---------------------------------------------------------------- Names

// Words with a meaning of their own in `jump` and `enter` lines: no section or marker of music can be called so
inline bool reservedInMusic(std::string_view id) {
    constexpr std::string_view kWords[] = {"end", "bar", "beat", "immediate", "stop", "start", "same", "none"};
    return std::find(std::begin(kWords), std::end(kWords), id) != std::end(kWords);
}

// The wish, or one like it that `taken` doesn't have
template <class Taken>
std::string freeMusicName(std::string_view wish, const Taken& taken) {
    EventDef e; // freeId knows which letters a name can have
    std::string name = freeId(e, wish);
    const std::string base = name;
    for (int n = 2; reservedInMusic(name) || taken(name); ++n) name = base + "_" + std::to_string(n);
    return name;
}
template <class Item>
bool holds(const std::vector<Item>& items, std::string_view name) {
    return std::any_of(items.begin(), items.end(), [&](const Item& i) { return i.name == name; });
}
inline std::string freeSection(const MusicDef& d, std::string_view wish) {
    return freeMusicName(wish, [&](const std::string& n) { return holds(d.sections, n); });
}
// Parameters, stems and groups share one row of names: a curve and a line `x.volume` tell them by it
inline std::string freePart(const MusicDef& d, std::string_view wish) {
    return freeMusicName(wish, [&](const std::string& n) { return holds(d.params, n) || holds(d.stemItems, n) || holds(d.groups, n); });
}

// ---------------------------------------------------------------- Beats and bars

struct TempoPart {
    double at = 0.0, beat = 0.5; // seconds: its first beat, and how long one is
    uint32_t beats = 4;          // per bar
    uint32_t bar = 0;            // number of its first bar
};
// The first part, then every `tempo` line. Lines that go back in time or say no tempo are left out (the check reports them)
inline std::vector<TempoPart> tempoMap(const MusicDef& d) {
    std::vector<TempoPart> map;
    if (d.bpm > 0.0f) map.push_back({std::max(static_cast<double>(d.offset), 0.0), 60.0 / static_cast<double>(d.bpm), std::max(d.beatsPerBar, 1u), 0});
    for (const TempoDef& t : d.tempos) {
        const double at = static_cast<double>(t.at);
        if (t.bpm <= 0.0f || (!map.empty() && at <= map.back().at)) continue;
        TempoPart p{at, 60.0 / static_cast<double>(t.bpm), t.beats ? t.beats : map.empty() ? std::max(d.beatsPerBar, 1u) : map.back().beats, 0};
        if (!map.empty()) { // an incomplete bar ends here, and still counts
            const TempoPart& last = map.back();
            p.bar = last.bar + static_cast<uint32_t>(std::max(std::ceil((at - last.at) / (last.beat * last.beats) - 1e-6), 0.0));
        }
        map.push_back(p);
    }
    return map;
}
// The beat or bar line next to a time; also the end of a part, where the next one starts. Before the first beat (a pickup) that one, or the start of
// the file
inline double nearestLine(const MusicDef& d, double seconds, bool bars) {
    const std::vector<TempoPart> map = tempoMap(d);
    if (map.empty()) return seconds;
    if (seconds < map.front().at) return seconds < map.front().at * 0.5 ? 0.0 : map.front().at;
    size_t i = map.size() - 1;
    while (i > 0 && map[i].at > seconds) --i;
    const double step = map[i].beat * (bars ? map[i].beats : 1u), at = map[i].at + std::max(std::round((seconds - map[i].at) / step), 0.0) * step;
    if (i + 1 < map.size() && (at >= map[i + 1].at || map[i + 1].at - seconds < std::fabs(at - seconds))) return map[i + 1].at;
    return at;
}
inline double nearestBeat(const MusicDef& d, double seconds) { return nearestLine(d, seconds, false); }
inline double nearestBar(const MusicDef& d, double seconds) { return nearestLine(d, seconds, true); }

// ---------------------------------------------------------------- Sections

// Their places in the list, the earliest first
inline std::vector<int> sectionsByTime(const MusicDef& d) {
    std::vector<int> order(d.sections.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return d.sections[static_cast<size_t>(a)].from < d.sections[static_cast<size_t>(b)].from; });
    return order;
}
// Where a section ends: its own end, else the next one by time, else the end of the file. length 0: not known
inline double sectionEnd(const MusicDef& d, size_t index, double length) {
    const SectionDef& s = d.sections[index];
    if (s.to > 0.0f) return length > 0.0 ? std::min(static_cast<double>(s.to), length) : static_cast<double>(s.to);
    double end = std::max(length, static_cast<double>(s.from));
    bool found = false;
    for (const SectionDef& o : d.sections)
        if (o.from > s.from && (!found || static_cast<double>(o.from) < end)) end = static_cast<double>(o.from), found = true;
    return end;
}
// The one that plays at a time: the latest start wins. -1: none
inline int sectionAt(const MusicDef& d, double seconds, double length) {
    int found = -1;
    for (size_t i = 0; i < d.sections.size(); ++i)
        if (static_cast<double>(d.sections[i].from) <= seconds && seconds < sectionEnd(d, i, length) && (found < 0 || d.sections[i].from >= d.sections[static_cast<size_t>(found)].from))
            found = static_cast<int>(i);
    return found;
}

// A plain track as sections that sound the same: what is before the loop, then the loop
inline void useSections(MusicDef& d) {
    if (!d.sections.empty()) return;
    const bool intro = d.loop && d.loopStart > 0.0f;
    if (intro) d.sections.push_back({freeSection(d, "intro"), 0.0f, d.loopStart});
    const std::string main = freeSection(d, "main");
    d.sections.push_back({main, intro ? d.loopStart : 0.0f, d.loop ? d.loopEnd : 0.0f});
    if (!d.loop) return;
    JumpDef j;
    j.from = j.to = main;
    d.jumps.push_back(std::move(j));
}
// Cuts the section at a time in two. Its jumps at the end belong to the second half, where that is now; those at a bar, beat or marker go on working
// in both. Empty: there is nothing to cut
inline std::string splitSection(MusicDef& d, double seconds, double length) {
    const int at = sectionAt(d, seconds, length);
    SectionDef s;
    s.name = freeSection(d, "section");
    s.from = static_cast<float>(seconds);
    if (at >= 0) {
        SectionDef& was = d.sections[static_cast<size_t>(at)];
        if (seconds - static_cast<double>(was.from) < 0.01) return {};
        s.to = was.to;
        if (was.to > 0.0f) was.to = s.from;
        for (size_t i = 0; i < d.jumps.size(); ++i) {
            if (d.jumps[i].from != was.name) continue;
            if (d.jumps[i].at != "end") { // the copy goes behind it: their order counts
                JumpDef copy = d.jumps[i];
                d.jumps.insert(d.jumps.begin() + static_cast<std::ptrdiff_t>(i++), std::move(copy));
            }
            d.jumps[i].from = s.name;
        }
    }
    d.sections.push_back(s);
    return s.name;
}

// Dragging. Sections that touch keep touching: the end of one and the start of the next move together
inline constexpr double kLeastSection = 0.01;
inline bool touches(double a, double b) { return std::fabs(a - b) < 0.0005; }

inline void moveSectionStart(MusicDef& d, size_t index, double seconds, double length) {
    SectionDef& s = d.sections[index];
    const double was = static_cast<double>(s.from), end = sectionEnd(d, index, length);
    double least = 0.0;
    for (const SectionDef& o : d.sections)
        if (o.from < s.from) least = std::max(least, static_cast<double>(o.from) + kLeastSection);
    const float to = static_cast<float>(std::clamp(seconds, least, std::max(end - kLeastSection, least)));
    for (SectionDef& o : d.sections)
        if (&o != &s && o.to > 0.0f && touches(static_cast<double>(o.to), was)) o.to = to;
    s.from = to;
}
inline void moveSectionEnd(MusicDef& d, size_t index, double seconds, double length) {
    const double was = sectionEnd(d, index, length);
    SectionDef& s = d.sections[index];
    for (size_t i = 0; i < d.sections.size(); ++i)
        if (i != index && d.sections[i].from > s.from && touches(static_cast<double>(d.sections[i].from), was)) return moveSectionStart(d, i, seconds, length);
    const double least = static_cast<double>(s.from) + kLeastSection, to = std::clamp(seconds, least, std::max(length, least));
    s.to = to >= length - 1e-6 && std::none_of(d.sections.begin(), d.sections.end(), [&](const SectionDef& o) { return o.from > s.from; }) ? 0.0f : static_cast<float>(to);
}
// The whole of it. An open end stays open
inline void moveSection(MusicDef& d, size_t index, double seconds, double length) {
    SectionDef& s = d.sections[index];
    const double size = s.to > 0.0f ? static_cast<double>(s.to - s.from) : kLeastSection;
    s.from = static_cast<float>(std::clamp(seconds, 0.0, std::max(length - size, 0.0)));
    if (s.to > 0.0f) s.to = static_cast<float>(static_cast<double>(s.from) + size);
}

// The parts of an `enter` FROM: a track, and a section of it. The longest track name that exists wins, so "boss.phase2" can be a track
inline std::pair<std::string, std::string> enterFrom(const std::vector<MusicDef>& music, const std::string& from) {
    if (from == "*" || from == "none" || holds(music, from)) return {from, {}};
    for (size_t dot = from.rfind('.'); dot != std::string::npos && dot > 0; dot = from.rfind('.', dot - 1))
        if (holds(music, from.substr(0, dot))) return {from.substr(0, dot), from.substr(dot + 1)};
    return {from, {}};
}

// ---------------------------------------------------------------- Renaming. Called while the file still has the old name

inline void renameTrack(std::vector<MusicDef>& music, const std::string& from, const std::string& to) {
    for (MusicDef& d : music) {
        for (EnterDef& e : d.enters)
            if (const auto [track, section] = enterFrom(music, e.from); track == from) e.from = section.empty() ? to : to + "." + section;
        for (std::string& t : d.tracks)
            if (t == from) t = to;
    }
    for (MusicDef& d : music)
        if (d.name == from) d.name = to;
}
inline void renameSection(std::vector<MusicDef>& music, size_t track, const std::string& from, const std::string& to) {
    MusicDef& d = music[track];
    for (MusicDef& o : music)
        for (EnterDef& e : o.enters)
            if (const auto [name, section] = enterFrom(music, e.from); name == d.name && section == from) e.from = name + "." + to;
    for (JumpDef& j : d.jumps) {
        if (j.from == from) j.from = to;
        if (j.to == from) j.to = to;
    }
    for (EnterDef& e : d.enters)
        if (e.land == LandKind::Section && e.landName == from) e.landName = to;
    for (SectionDef& s : d.sections)
        if (s.name == from) s.name = to;
}
// `at` of an `enter` is a marker of the track that is left. One from any track stays: it means that name in each of them
inline void renameMarker(std::vector<MusicDef>& music, size_t track, const std::string& from, const std::string& to) {
    MusicDef& d = music[track];
    for (MusicDef& o : music)
        for (EnterDef& e : o.enters)
            if (e.at == from && enterFrom(music, e.from).first == d.name) e.at = to;
    for (JumpDef& j : d.jumps)
        if (j.at == from) j.at = to;
    for (EnterDef& e : d.enters)
        if (e.land == LandKind::Marker && e.landName == from) e.landName = to;
    for (MarkerDef& m : d.markers)
        if (m.name == from) m.name = to;
}
// A section goes, with the jumps from and to it and what enters from it. What landed on it starts at the beginning
inline void removeSection(std::vector<MusicDef>& music, size_t track, const std::string& name) {
    MusicDef& d = music[track];
    for (MusicDef& o : music) std::erase_if(o.enters, [&](const EnterDef& e) { return enterFrom(music, e.from) == std::pair(d.name, name); });
    std::erase_if(d.jumps, [&](const JumpDef& j) { return j.from == name || j.to == name; });
    for (EnterDef& e : d.enters)
        if (e.land == LandKind::Section && e.landName == name) e.land = LandKind::Start, e.landName.clear();
    std::erase_if(d.sections, [&](const SectionDef& s) { return s.name == name; });
    if (d.sections.empty()) d.jumps.clear(); // it is a plain track again
}

// to empty: it is gone, and its curves with it. Conditions stay: a jump that lost one would be taken where it wasn't before. The panel marks them
inline void renameMusicParam(MusicDef& d, const std::string& from, const std::string& to) {
    if (to.empty()) {
        std::erase_if(d.curves, [&](const CurveDef& c) { return c.from == from; });
        return;
    }
    for (CurveDef& c : d.curves)
        if (c.from == from) c.from = to;
    for (JumpDef& j : d.jumps)
        for (ConditionDef& c : j.conditions)
            if (c.param == from) c.param = to;
}
inline void renameMusicState(MusicDef& d, const std::string& param, const std::string& from, const std::string& to) {
    for (JumpDef& j : d.jumps)
        for (ConditionDef& c : j.conditions)
            if (c.param == param && c.value == from) c.value = to;
}
// to empty: it is gone, with its curves
inline void renameStem(MusicDef& d, const std::string& from, const std::string& to) {
    if (to.empty()) {
        std::erase_if(d.curves, [&](const CurveDef& c) { return c.target == from + ".volume"; });
        std::erase_if(d.stemItems, [&](const StemDef& s) { return s.name == from; });
        return;
    }
    for (CurveDef& c : d.curves)
        if (c.target == from + ".volume") c.target = to + ".volume";
    for (StemDef& s : d.stemItems)
        if (s.name == from) s.name = to;
}
// to empty: what was in it goes where the group was
inline void renameStemGroup(MusicDef& d, const std::string& from, const std::string& to) {
    const auto group = std::find_if(d.groups.begin(), d.groups.end(), [&](const StemGroupDef& g) { return g.name == from; });
    if (group == d.groups.end()) return;
    const std::string in = to.empty() ? group->in : to;
    for (StemDef& s : d.stemItems)
        if (s.in == from) s.in = in;
    for (StemGroupDef& g : d.groups)
        if (g.in == from) g.in = in;
    if (to.empty()) d.groups.erase(group);
    else group->name = to;
}
// Whether a group is `other` or somewhere inside of it: that one can't go into it
inline bool insideGroup(const MusicDef& d, std::string group, const std::string& other) {
    for (size_t depth = 0; !group.empty() && depth <= d.groups.size(); ++depth) {
        if (group == other) return true;
        const auto at = std::find_if(d.groups.begin(), d.groups.end(), [&](const StemGroupDef& g) { return g.name == group; });
        group = at == d.groups.end() ? std::string() : at->in;
    }
    return false;
}

// ---------------------------------------------------------------- Stems

inline size_t stemCount(const MusicDef& d) { return d.stems.size() + d.stemItems.size(); }
inline const ClipRef* firstStem(const MusicDef& d) { return !d.stems.empty() ? &d.stems.front() : !d.stemItems.empty() ? &d.stemItems.front().clip : nullptr; }

// Turns the plain stems into ones with settings that sound the same: where the stem parameter brought them in one by one, curves do. False: the
// parameter has a name that can't be declared
inline bool ownStems(MusicDef& d) {
    if (d.stems.empty()) return true;
    if (!d.stemParam.empty() && !validId(d.stemParam)) return false;
    const bool follows = !d.stemParam.empty() && d.stems.size() > 1;
    if (follows && !holds(d.params, d.stemParam)) {
        ParamDef p;
        p.name = d.stemParam;
        p.min = std::min(d.paramMin, d.paramMax), p.max = std::max(d.paramMin, d.paramMax);
        if (p.max <= p.min) p.max = p.min + 1.0f;
        if (d.paramMin > d.paramMax) p.hasInitial = true, p.initial = d.paramMin;
        d.params.push_back(std::move(p));
    }
    std::vector<StemDef> made;
    const float steps = static_cast<float>(std::max<size_t>(d.stems.size() - 1, 1)), range = d.paramMax != d.paramMin ? d.paramMax - d.paramMin : 1.0f;
    for (size_t i = 0; i < d.stems.size(); ++i) {
        StemDef s;
        std::string wish = d.stems[i].name.substr(d.stems[i].name.find_last_of("/\\") + 1);
        wish = wish.substr(0, wish.rfind('.'));
        s.name = freeMusicName(wish, [&](const std::string& n) { return freePart(d, n) != n || holds(made, n); });
        s.clip = d.stems[i];
        if (follows && i > 0) {
            CurvePoint a{d.paramMin + range * static_cast<float>(i - 1) / steps, 0.0f, CurveShape::Linear}, b{d.paramMin + range * static_cast<float>(i) / steps, 1.0f, CurveShape::Linear};
            if (a.x > b.x) std::swap(a, b);
            d.curves.push_back({d.stemParam, s.name + ".volume", {a, b}});
        }
        made.push_back(std::move(s));
    }
    d.stemItems.insert(d.stemItems.begin(), std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
    d.stems.clear();
    d.stemParam.clear();
    d.paramMin = 0.0f, d.paramMax = 1.0f;
    return true;
}

// ---------------------------------------------------------------- Lists

// Takes the item at `from` to the place of the one at `to`; what is between moves by one
template <class Item>
void moveItem(std::vector<Item>& items, size_t from, size_t to) {
    if (from >= items.size() || to >= items.size() || from == to) return;
    const auto at = [&](size_t i) { return items.begin() + static_cast<std::ptrdiff_t>(i); };
    if (from < to) std::rotate(at(from), at(from + 1), at(to + 1));
    else std::rotate(at(to), at(from), at(from + 1));
}

inline const char* compareText(Compare op) {
    switch (op) {
    case Compare::Equal: return "=";
    case Compare::NotEqual: return "!=";
    case Compare::Less: return "<";
    case Compare::LessEqual: return "<=";
    case Compare::Greater: return ">";
    case Compare::GreaterEqual: return ">=";
    }
    return "=";
}
// To begin with: the first of its named values, or at least its middle
inline ConditionDef newCondition(const ParamDef& p) {
    ConditionDef c;
    c.param = p.name;
    c.op = p.states.empty() ? Compare::GreaterEqual : Compare::Equal;
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", static_cast<double>((p.min + p.max) * 0.5f));
    c.value = p.states.empty() ? std::string(text) : p.states.front().name;
    return c;
}
inline std::string conditionText(const ConditionDef& c) { return c.param + " " + compareText(c.op) + " " + c.value; }

// Parameters the track listens to: its own, and the one of the plain stems
inline std::vector<ParamDef> musicParams(const MusicDef& d) {
    std::vector<ParamDef> out = d.params;
    if (!d.stemParam.empty() && !holds(out, d.stemParam)) {
        ParamDef p;
        p.name = d.stemParam;
        p.min = std::min(d.paramMin, d.paramMax), p.max = std::max(d.paramMin, d.paramMax);
        p.hasInitial = d.paramMin > d.paramMax, p.initial = p.hasInitial ? d.paramMin : 0.0f;
        out.push_back(std::move(p));
    }
    return out;
}

inline bool isPlaylist(const MusicDef& d) { return !d.tracks.empty(); }

} // namespace mkaudio::tool
