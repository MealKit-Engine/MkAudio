#include "MusicGraph.h"

#include "EventText.h"
#include "mkaudio/Events.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace mkaudio {
namespace {

constexpr float kUsualFade = 0.005f; // JumpDef::fade: as good as none

int64_t framesOf(float seconds, double rate) { return std::llround(std::clamp(static_cast<double>(seconds), 0.0, 1e7) * rate); }

} // namespace

bool needsGraph(const MusicDef& d) {
    return !d.sections.empty() || !d.jumps.empty() || !d.tempos.empty() || !d.stemItems.empty() || !d.groups.empty() || !d.tracks.empty();
}

// ---------------------------------------------------------------- Bars and beats
TempoMap::TempoMap(const MusicDef& d, double rate) {
    parts.clear();
    const auto beatOf = [&](float bpm) { return 60.0 / std::clamp(static_cast<double>(bpm), 0.1, 1e4) * rate; }; // a beat has frames, whatever the file says
    const float bpm = d.bpm > 0.0f ? d.bpm : 120.0f;
    parts.push_back({framesOf(d.offset, rate), beatOf(bpm), std::max(d.beatsPerBar, 1u), 0, bpm});
    for (const TempoDef& t : d.tempos) {
        const Part& last = parts.back();
        const int64_t at = framesOf(t.at, rate);
        if (!(t.bpm > 0.0f) || at <= last.at) continue; // Issue::TempoOrder
        const uint32_t beats = t.beats ? t.beats : last.beats;
        // A bar that isn't full ends here, and counts
        const double bars = static_cast<double>(at - last.at) / (last.beat * last.beats);
        parts.push_back({at, beatOf(t.bpm), beats, last.bar + std::max(static_cast<uint32_t>(std::ceil(bars - 1e-4)), 1u), t.bpm});
    }
}

const TempoMap::Part& TempoMap::partAt(int64_t at) const {
    size_t i = parts.size() - 1;
    while (i > 0 && parts[i].at > at) --i;
    return parts[i];
}

TempoMap::Place TempoMap::place(int64_t at) const {
    const Part& p = partAt(at);
    // A beat is rounded to a frame, which may be the one before
    const double beats = std::max((static_cast<double>(at - p.at) + 0.5) / p.beat, 0.0), whole = std::floor(beats), into = beats - whole;
    const auto count = static_cast<uint64_t>(whole);
    Place out;
    out.bar = p.bar + static_cast<uint32_t>(count / p.beats);
    out.beat = static_cast<double>(count % p.beats) + (into * p.beat <= 1.001 ? 0.0 : into - 0.5 / p.beat);
    out.beats = p.beats;
    out.bpm = p.bpm;
    out.frames = p.beat;
    return out;
}

int64_t TempoMap::line(int64_t at, bool bar) const {
    const Part& p = partAt(at);
    if (at <= p.at) return p.at;
    const double step = p.beat * (bar ? p.beats : 1u);
    double k = std::max(std::floor(static_cast<double>(at - p.at) / step) - 1.0, 0.0);
    while (p.at + std::llround(k * step) < at) k += 1.0;
    const int64_t found = p.at + std::llround(k * step);
    const size_t next = static_cast<size_t>(&p - parts.data()) + 1;
    return next < parts.size() ? std::min(found, parts[next].at) : found;
}

int64_t TempoMap::frame(uint32_t bar, double beat) const {
    size_t i = parts.size() - 1;
    while (i > 0 && parts[i].bar > bar) --i;
    const Part& p = parts[i];
    if (beat >= static_cast<double>(p.beats)) beat = static_cast<double>(p.beats - 1);
    const int64_t at = p.at + std::llround((static_cast<double>(bar - p.bar) * p.beats + beat) * p.beat);
    return i + 1 < parts.size() ? std::min(at, parts[i + 1].at) : at;
}

// ---------------------------------------------------------------- Sections
MusicProgram compileMusic(const MusicDef& d, double rate, int64_t length, bool loop) {
    MusicProgram p;
    p.tempo = TempoMap(d, rate);
    p.length = std::max<int64_t>(length, 1);
    p.loop = loop;
    p.loopStart = std::min(framesOf(d.loopStart, rate), p.length - 1);
    std::vector<const SectionDef*> order;
    for (const SectionDef& s : d.sections) order.push_back(&s);
    std::stable_sort(order.begin(), order.end(), [](const SectionDef* a, const SectionDef* b) { return a->from < b->from; });
    for (size_t i = 0; i < order.size(); ++i) {
        MusicProgram::Section s;
        s.name = order[i]->name;
        s.from = framesOf(order[i]->from, rate);
        s.to = order[i]->to > 0.0f ? std::min(framesOf(order[i]->to, rate), p.length) : p.length;
        for (size_t k = i + 1; k < order.size(); ++k) // the later start wins
            if (order[k]->from > order[i]->from) {
                s.to = std::min(s.to, framesOf(order[k]->from, rate));
                break;
            }
        if (s.to > s.from) p.sections.push_back(std::move(s)); // Issue::SectionRange
    }
    if (p.sections.empty()) {
        MusicProgram::Section all;
        all.to = loop && d.loopEnd > std::max(d.loopStart, 0.0f) ? std::min(framesOf(d.loopEnd, rate), p.length) : p.length;
        p.sections.push_back(std::move(all));
    }
    for (uint32_t i = 0; i < p.sections.size(); ++i) {
        MusicProgram::Section& s = p.sections[i];
        for (uint32_t k = 0; k < d.jumps.size(); ++k) {
            const JumpDef& j = d.jumps[k];
            if (s.name.empty() || (j.from != "*" && j.from != s.name) || (j.to != "stop" && p.find(j.to) == kNoSection)) continue;
            // "* boss if threat = boss" brings the others there, it doesn't start boss anew at every bar. At its end it may. At once nothing goes to itself
            if (j.to == s.name && j.at != "end" && (j.from == "*" || j.at == "immediate")) continue;
            s.jumps.push_back(k);
        }
        if (i + 1 < p.sections.size()) {
            const MusicProgram::Section& next = p.sections[i + 1];
            s.way = {next.from == s.to ? MusicWay::Kind::Flow : MusicWay::Kind::Jump, i + 1, next.from};
        } else if (loop && p.loopStart < s.to) { // back to loopStart
            s.way = {MusicWay::Kind::Loop, p.at(p.loopStart), p.loopStart};
        }
        for (const uint32_t k : s.jumps) {
            const JumpDef& j = d.jumps[k];
            if (j.at != "end" || !j.conditions.empty() || j.chance < 1.0f) continue;
            s.line = static_cast<int>(k);
            const MusicWay usual = s.way;
            s.way = p.wayOf(usual, j.to);
            const bool plain = j.fill.event.empty() && !j.keep && (j.fade == kUsualFade || j.fade == 0.0f);
            if (!plain || s.way.kind == MusicWay::Kind::Stop) break;
            if (s.way.section == i) s.way.kind = MusicWay::Kind::Loop;
            else if (s.way.land == s.to) s.way.kind = MusicWay::Kind::Flow;
            break;
        }
    }
    return p;
}

uint32_t MusicProgram::find(std::string_view name) const {
    for (uint32_t i = 0; i < sections.size(); ++i)
        if (!name.empty() && sections[i].name == name) return i;
    return kNoSection;
}

uint32_t MusicProgram::at(int64_t pos) const {
    uint32_t found = 0;
    for (uint32_t i = 0; i < sections.size(); ++i)
        if (sections[i].from <= pos) found = i;
    return found;
}

bool MusicProgram::follow(uint32_t& section, int64_t& pos) const {
    while (pos >= sections[section].to) {
        const Section& s = sections[section];
        if (s.way.kind == MusicWay::Kind::Flow) {
            section = s.way.section; // a later one: pos stays
        } else if (s.way.kind == MusicWay::Kind::Loop) {
            const int64_t span = s.to - s.way.land; // a whole round at once: it may be long ago
            pos = s.way.land + (pos - s.to) % span;
            section = s.way.section;
        } else {
            pos = s.to;
            return false;
        }
    }
    return true;
}

bool MusicProgram::region(uint32_t section, int64_t& from, int64_t& to) const {
    while (sections[section].way.kind == MusicWay::Kind::Flow) section = sections[section].way.section;
    const Section& s = sections[section];
    if (s.way.kind != MusicWay::Kind::Loop) return false;
    from = s.way.land;
    to = s.to;
    return true;
}

MusicWay MusicProgram::wayOf(const MusicWay& usual, const std::string& to) const {
    if (to == "stop") return {};
    const uint32_t section = find(to);
    return section == kNoSection ? usual : MusicWay{MusicWay::Kind::Jump, section, sections[section].from};
}

int64_t MusicProgram::keep(uint32_t from, int64_t pos, uint32_t to) const {
    const Section &a = sections[from], &b = sections[to];
    const auto bar = [&](int64_t at) { return tempo.place(tempo.line(at, true)).bar; }; // the first that begins from here on
    const TempoMap::Place now = tempo.place(pos);
    const uint32_t first = bar(b.from), bars = std::max(bar(b.to), first + 1) - first, begun = bar(a.from);
    if (now.bar < begun) return b.from; // in a pickup
    const int64_t land = tempo.frame(first + (now.bar - begun) % bars, now.beat);
    return land >= b.from && land < b.to ? land : b.from;
}

int64_t MusicProgram::same(const TempoMap::Place& place) const {
    const int64_t pos = tempo.frame(place.bar, place.beat), end = sections.back().to;
    if (pos < end) return pos;
    const int64_t begin = loop && loopStart < end ? loopStart : 0;
    return begin + (pos - begin) % (end - begin);
}

// ---------------------------------------------------------------- Jumps
float startValue(const ParamDef& p) { return p.hasInitial ? p.initial : p.min; }

bool holds(const MusicDef& d, const JumpDef& jump, const MusicValue& value) {
    for (const ConditionDef& c : jump.conditions) {
        float wanted = 0.0f;
        if (!parseFinite(c.value, wanted)) {
            const auto param = std::find_if(d.params.begin(), d.params.end(), [&](const ParamDef& p) { return p.name == c.param; });
            if (param == d.params.end()) return false;
            const auto state = std::find_if(param->states.begin(), param->states.end(), [&](const ParamState& s) { return s.name == c.value; });
            if (state == param->states.end()) return false; // Issue::UnknownState
            wanted = state->value;
        }
        const float now = value(c.param);
        const bool equal = std::fabs(now - wanted) <= 1e-4f * std::max(std::fabs(wanted), 1.0f);
        const bool fits = c.op == Compare::Equal       ? equal
                          : c.op == Compare::NotEqual  ? !equal
                          : c.op == Compare::Less      ? now < wanted && !equal
                          : c.op == Compare::LessEqual ? now < wanted || equal
                          : c.op == Compare::Greater   ? now > wanted && !equal
                                                       : now > wanted || equal;
        if (!fits) return false;
    }
    return true;
}

namespace {

// Where a line is decided next. false: not in this section any more
bool pointOf(const MusicProgram& p, const MusicDef& d, const MusicProgram::Section& s, const JumpDef& j, int64_t after, int64_t& at) {
    if (j.at == "end") {
        at = s.to;
        return after < s.to;
    }
    if (j.at == "immediate") return false;
    if (j.at == "bar" || j.at == "beat") {
        at = p.tempo.line(after + 1, j.at == "bar");
        return at <= s.to;
    }
    for (const MarkerDef& m : d.markers) {
        if (m.name != j.at) continue;
        // On the scale of the program: its length is that of the file, whose rate is in the tempo
        at = std::llround(static_cast<double>(m.at) * p.tempo.parts[0].beat * static_cast<double>(p.tempo.parts[0].bpm) / 60.0);
        return at > after && at <= s.to;
    }
    return false;
}

} // namespace

MusicPoint nextPoint(const MusicProgram& p, const MusicDef& d, uint32_t section, int64_t after) {
    const MusicProgram::Section& s = p.sections[section];
    MusicPoint out;
    out.at = s.to;
    for (const uint32_t k : s.jumps) {
        int64_t at = 0;
        if (!pointOf(p, d, s, d.jumps[k], after, at) || at > out.at) continue;
        if (at < out.at) out.lines.clear();
        out.at = at;
        out.lines.push_back(k);
    }
    return out;
}

MusicNext predict(const MusicProgram& p, const MusicDef& d, uint32_t section, int64_t pos, const MusicValue& value) {
    const MusicProgram::Section& s = p.sections[section];
    const auto to = [&](const MusicWay& way) { return way.kind == MusicWay::Kind::Stop ? kNoSection : way.section; };
    MusicNext out{s.to, to(s.way)};
    bool found = false;
    for (const uint32_t k : s.jumps) {
        const JumpDef& j = d.jumps[k];
        int64_t at = pos;
        if (j.chance < 1.0f || (j.at != "immediate" && !pointOf(p, d, s, j, pos, at)) || (found ? at >= out.at : at > out.at) || !holds(d, j, value)) continue;
        out = {at, to(p.wayOf(s.way, j.to))};
        found = true;
    }
    return out;
}

// ---------------------------------------------------------------- The table
const EnterDef* enterFor(const std::vector<MusicDef>& music, const MusicDef& to, std::string_view track, std::string_view section) {
    const EnterDef* best = nullptr;
    int exact = 0; // 1: any, 2: the track, 3: and its section
    for (const EnterDef& e : to.enters) {
        int fits = 0;
        if (track.empty() || e.from == "none") {
            fits = track.empty() && e.from == "none" ? 3 : 0;
        } else if (e.from == "*") {
            fits = 1;
        } else if (const auto [name, part] = enterSource(music, e.from); name == track) {
            fits = part.empty() ? 2 : part == section ? 3 : 0;
        }
        if (fits <= exact) continue; // of the same one the first
        exact = fits;
        best = &e;
    }
    return best;
}

// ---------------------------------------------------------------- Groups of stems
namespace {

struct Child {
    bool group = false;
    uint32_t index = 0; // of the stem or group
    float weight = 1.0f, chance = 1.0f;
};
std::vector<Child> childrenOf(const MusicDef& d, const std::string& group) {
    std::vector<Child> out;
    for (uint32_t i = 0; i < d.stemItems.size(); ++i)
        if (d.stemItems[i].in == group) out.push_back({false, i, d.stemItems[i].weight, d.stemItems[i].chance});
    for (uint32_t i = 0; i < d.groups.size(); ++i)
        if (d.groups[i].in == group) out.push_back({true, i, d.groups[i].weight, d.groups[i].chance});
    return out;
}
bool isGroup(const MusicDef& d, const std::string& name) {
    return std::any_of(d.groups.begin(), d.groups.end(), [&](const StemGroupDef& g) { return g.name == name; });
}

uint32_t weighted(const std::vector<Child>& children, const std::vector<uint32_t>& from, Random& rng) { // its place in `from`
    float total = 0.0f;
    for (const uint32_t c : from) total += std::max(children[c].weight, 0.0f);
    if (!(total > 0.0f)) return kNoSection;
    float at = rng.range(0.0f, total);
    uint32_t found = kNoSection;
    for (uint32_t i = 0; i < from.size(); ++i) {
        const float w = std::max(children[from[i]].weight, 0.0f);
        if (w <= 0.0f) continue;
        found = i;
        if (at < w) break;
        at -= w;
    }
    return found;
}

std::vector<uint32_t> choose(const StemGroupDef& g, const std::vector<Child>& children, PickMemory::Group& memory, Random& rng) {
    const auto n = static_cast<uint32_t>(children.size()), count = std::min(std::max(g.count, 1u), n);
    std::vector<uint32_t> out;
    if (n == 0) return out;
    if (g.order == Container::Sequence) {
        for (uint32_t i = 0; i < count; ++i) out.push_back(memory.next++ % n);
        memory.next %= n;
        return out;
    }
    if (g.order == Container::Shuffle) {
        std::erase_if(memory.deck, [&](uint32_t c) { return c >= n; });
        while (out.size() < count) {
            size_t skip = memory.deck.size(); // a new round doesn't begin with the one that was last
            if (memory.deck.empty()) {
                for (uint32_t c = 0; c < n; ++c)
                    if (std::find(out.begin(), out.end(), c) == out.end()) memory.deck.push_back(c);
                skip = memory.deck.size();
                if (skip > 1 && !memory.last.empty()) skip = static_cast<size_t>(std::find(memory.deck.begin(), memory.deck.end(), memory.last.back()) - memory.deck.begin());
            }
            uint32_t at = rng.below(static_cast<uint32_t>(memory.deck.size() - (skip < memory.deck.size() ? 1 : 0)));
            if (at >= skip) ++at;
            out.push_back(memory.deck[at]);
            memory.deck.erase(memory.deck.begin() + at);
        }
        memory.last = out;
        return out;
    }
    std::vector<uint32_t> pool;
    const size_t most = std::min<size_t>({g.avoid, n - count, memory.last.size()}); // enough have to be left
    for (uint32_t c = 0; c < n; ++c)
        if (std::find(memory.last.end() - static_cast<std::ptrdiff_t>(most), memory.last.end(), c) == memory.last.end()) pool.push_back(c);
    while (out.size() < count) {
        const uint32_t at = weighted(children, pool, rng);
        if (at == kNoSection) break; // the rest has no weight
        out.push_back(pool[at]);
        pool.erase(pool.begin() + at);
    }
    memory.last.insert(memory.last.end(), out.begin(), out.end());
    if (memory.last.size() > 64) memory.last.erase(memory.last.begin(), memory.last.end() - 64);
    return out;
}

void pickGroup(const MusicDef& d, uint32_t index, PickMemory& memory, Random& rng, bool start, uint32_t depth, uint32_t& stems) {
    if (depth > d.groups.size()) return; // groups in a circle
    const StemGroupDef& g = d.groups[index];
    const std::vector<Child> children = childrenOf(d, g.name);
    PickMemory::Group& now = memory.groups[index];
    if (start || !g.everyPlay || now.now.empty()) {
        now.now = choose(g, children, now, rng);
        now.plays.clear();
        for (const uint32_t c : now.now) now.plays.push_back(children[c].chance >= 1.0f || rng.range(0.0f, 1.0f) < children[c].chance);
    }
    for (size_t i = 0; i < now.now.size(); ++i) {
        if (!now.plays[i] || now.now[i] >= children.size()) continue;
        const Child& c = children[now.now[i]];
        if (c.group) pickGroup(d, c.index, memory, rng, start, depth + 1, stems);
        else if (const size_t bit = d.stems.size() + c.index; bit < 32) stems |= 1u << bit;
    }
}

} // namespace

uint32_t pickStems(const MusicDef& d, PickMemory& memory, Random& rng, bool start) {
    uint32_t stems = 0;
    for (size_t i = 0; i < d.stems.size() && i < 32; ++i) stems |= 1u << i;
    for (size_t i = 0; i < d.stemItems.size() && d.stems.size() + i < 32; ++i)
        if (d.stemItems[i].in.empty() || !isGroup(d, d.stemItems[i].in)) stems |= 1u << (d.stems.size() + i);
    memory.groups.resize(d.groups.size());
    for (uint32_t i = 0; i < d.groups.size(); ++i)
        if (d.groups[i].in.empty() || !isGroup(d, d.groups[i].in)) pickGroup(d, i, memory, rng, start, 0, stems);
    return stems;
}

// ---------------------------------------------------------------- Playlists
bool nextOfList(const MusicDef& list, ListOrder& order, Random& rng, uint32_t& track) {
    const auto n = static_cast<uint32_t>(list.tracks.size());
    if (n == 0) return false;
    std::erase_if(order.deck, [&](uint32_t t) { return t >= n; });
    if (order.deck.empty()) {
        if (list.repeats > 0 && order.rounds >= list.repeats) return false;
        ++order.rounds;
        order.deck.resize(n); // a round is this many tracks. Random picks each when it comes
        std::iota(order.deck.begin(), order.deck.end(), 0u);
        if (list.order == Container::Shuffle) {
            for (uint32_t i = n; i > 1; --i) std::swap(order.deck[i - 1], order.deck[rng.below(i)]);
            if (n > 1 && order.deck.front() == order.last) std::swap(order.deck.front(), order.deck[1 + rng.below(n - 1)]);
        }
    }
    track = order.deck.front();
    order.deck.erase(order.deck.begin());
    if (list.order == Container::Random) {
        const bool other = n > 1 && order.last < n;
        track = rng.below(other ? n - 1 : n);
        if (other && track >= order.last) ++track;
    }
    order.last = track;
    return true;
}

} // namespace mkaudio
