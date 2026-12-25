#include "CheckMusic.h"

#include "EventItems.h"
#include "EventText.h"
#include "MusicGraph.h"
#include "Program.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace mkaudio {
namespace {

constexpr double kRate = 48000.0;
constexpr int64_t kUnknown = 1ll << 40; // frames of a track whose files can't be read

template <class T>
const T* named(const std::vector<T>& items, std::string_view name) {
    const auto at = std::find_if(items.begin(), items.end(), [&](const T& i) { return i.name == name; });
    return at == items.end() ? nullptr : &*at;
}

bool isWord(const std::string& at) { return at.empty() || at == "end" || at == "bar" || at == "beat" || at == "immediate"; }
bool always(const JumpDef& j) { return j.conditions.empty() && j.chance >= 1.0f; }

// Frames after the bar line before it
double intoBar(const TempoMap& tempo, int64_t at) {
    const TempoMap::Place p = tempo.place(at);
    return p.beat * p.frames;
}
bool wholeBars(const TempoMap& tempo, int64_t from, int64_t to) {
    const TempoMap::Place p = tempo.place(from);
    const double off = std::fabs(intoBar(tempo, from) - intoBar(tempo, to)), bar = p.frames * p.beats;
    return std::min(off, std::fabs(bar - off)) <= 0.01 * kRate;
}

// The sections there is a way to. ends: one of them can be the last
std::vector<bool> reached(const MusicDef& d, const MusicProgram& p, std::vector<uint32_t> open, bool& ends) {
    std::vector<bool> seen(p.sections.size(), false);
    ends = false;
    const auto go = [&](const MusicWay& way) {
        if (way.kind == MusicWay::Kind::Stop) ends = true;
        else open.push_back(way.section);
    };
    while (!open.empty()) {
        const uint32_t i = open.back();
        open.pop_back();
        if (seen[i]) continue;
        seen[i] = true;
        const MusicProgram::Section& s = p.sections[i];
        go(s.way);
        for (const uint32_t k : s.jumps)
            if (d.jumps[k].chance > 0.0f) go(p.wayOf(s.way, d.jumps[k].to));
    }
    return seen;
}

struct MusicCheck {
    const EventFile& file;
    const std::function<double(const std::string&)>& seconds;
    const AddProblem& add;

    double lengthOfFill(const EventDef& e) const { // 0: not known, or it goes on
        if (e.loop) return 0.0;
        const auto of = [&](const ClipRef& c) { return c.file.empty() ? 0.0 : seconds(c.file); };
        if (hasTimeline(e)) return lengthOf(e, of);
        double longest = 0.0;
        forEachClip(e, [&](const ClipRef& c) { longest = std::max(longest, of(c)); });
        return longest;
    }
    void fill(const MusicDef& m, const FillDef& f, float bpm, const std::string& where) const {
        if (f.event.empty()) return;
        const EventDef* e = named(file.events, f.event);
        if (!e) {
            add(Issue::UnknownFill, true, m.name, where + f.event);
            return;
        }
        const double length = lengthOfFill(*e), wanted = static_cast<double>(f.beats) * 60.0 / static_cast<double>(std::max(bpm, 1.0f));
        if (length > 0.0 && length < wanted - 0.01) add(Issue::FillLength, false, m.name, where + f.event);
    }

    void track(const MusicDef& m) const {
        double longest = 0.0;
        for (const ClipRef& c : m.stems) longest = std::max(longest, c.file.empty() ? 0.0 : seconds(c.file));
        for (const StemDef& s : m.stemItems) longest = std::max(longest, s.clip.file.empty() ? 0.0 : seconds(s.clip.file));
        const int64_t length = longest > 0.0 ? std::llround(longest * kRate) : kUnknown;
        const MusicProgram program = compileMusic(m, kRate, length, m.loop);

        float last = m.offset;
        for (const TempoDef& t : m.tempos) {
            if (!(t.bpm > 0.0f) || t.at <= last) add(Issue::TempoOrder, true, m.name, exactNumber(t.at));
            last = std::max(last, t.at);
        }
        sections(m, program, longest);
        jumps(m, program);
        enters(m);
        stems(m);
        for (const std::string& name : m.tracks) {
            const MusicDef* child = named(file.music, name);
            if (!child) {
                add(Issue::UnknownTrack, true, m.name, name);
            } else if (!child->tracks.empty()) {
                add(Issue::PlaylistLoop, true, m.name, name);
            } else if (!child->sections.empty()) {
                bool ends = false;
                reached(*child, compileMusic(*child, kRate, kUnknown, false), {0}, ends);
                if (!ends) add(Issue::NeverEnds, false, m.name, name);
            }
        }
    }

    void sections(const MusicDef& m, const MusicProgram& program, double longest) const {
        for (size_t i = 0; i < m.sections.size(); ++i) {
            const SectionDef& s = m.sections[i];
            if (s.from < 0.0f || (s.to != 0.0f && s.to <= s.from) || (longest > 0.0 && static_cast<double>(s.from) >= longest)) {
                add(Issue::SectionRange, true, m.name, s.name);
                continue;
            }
            for (size_t k = 0; k < m.sections.size(); ++k) {
                const SectionDef& other = m.sections[k];
                const bool later = other.from > s.from || (other.from == s.from && k > i);
                if (k != i && later && (other.from == s.from || (s.to != 0.0f && other.from < s.to))) {
                    add(Issue::SectionOverlap, false, m.name, s.name + ", " + other.name);
                    break;
                }
            }
            const uint32_t at = program.find(s.name);
            if (at != kNoSection && std::any_of(m.jumps.begin(), m.jumps.end(), [&](const JumpDef& j) { return j.to == s.name; }) &&
                !wholeBars(program.tempo, program.sections[at].from, program.sections[at].to))
                add(Issue::SectionBars, false, m.name, s.name);
        }
        if (m.sections.empty()) return;
        // Other tracks don't matter: they land here by the rows of this one
        std::vector<uint32_t> open{0};
        bool all = false;
        for (const EnterDef& e : m.enters) {
            all = all || e.land == LandKind::Same;
            if (const uint32_t at = program.find(e.landName); e.land == LandKind::Section && at != kNoSection) open.push_back(at);
            if (const MarkerDef* marker = named(m.markers, e.landName); e.land == LandKind::Marker && marker)
                open.push_back(program.at(std::llround(static_cast<double>(marker->at) * kRate)));
        }
        if (all) return;
        bool ends = false;
        const std::vector<bool> seen = reached(m, program, open, ends);
        for (size_t i = 0; i < seen.size(); ++i)
            if (!seen[i] && !program.sections[i].name.empty()) add(Issue::NeverReached, false, m.name, program.sections[i].name);
    }

    void jumps(const MusicDef& m, const MusicProgram& program) const {
        for (size_t i = 0; i < m.jumps.size(); ++i) {
            const JumpDef& j = m.jumps[i];
            const std::string where = j.from + " -> " + j.to;
            if (j.from != "*" && !named(m.sections, j.from)) add(Issue::UnknownSection, true, m.name, j.from);
            if (j.to != "stop" && !named(m.sections, j.to)) add(Issue::UnknownSection, true, m.name, j.to);
            if (!isWord(j.at) && !named(m.markers, j.at)) add(Issue::UnknownSection, true, m.name, j.at);
            for (const ConditionDef& c : j.conditions) {
                const ParamDef* p = named(m.params, c.param);
                float value = 0.0f;
                if (!p) add(Issue::UnknownSource, false, m.name, c.param);
                else if (!parseFinite(c.value, value) && !stateValue(*p, c.value, value)) add(Issue::UnknownState, false, m.name, c.param + ' ' + c.value);
            }
            const uint32_t from = program.find(j.from);
            fill(m, j.fill, program.tempo.place(from == kNoSection ? 0 : program.sections[from].to - 1).bpm, where + ": ");
            for (size_t k = 0; k < i; ++k)
                if (always(m.jumps[k]) && m.jumps[k].at == j.at && (m.jumps[k].from == "*" || m.jumps[k].from == j.from)) {
                    add(Issue::JumpHidden, false, m.name, where);
                    break;
                }
        }
    }

    void enters(const MusicDef& m) const {
        for (size_t i = 0; i < m.enters.size(); ++i) {
            const EnterDef& e = m.enters[i];
            const auto [name, section] = enterSource(file.music, e.from);
            const MusicDef* left = e.from == "*" || e.from == "none" ? nullptr : named(file.music, name);
            if (!left && e.from != "*" && e.from != "none") add(Issue::UnknownTrack, true, m.name, e.from);
            if (left && !section.empty() && !named(left->sections, section)) add(Issue::UnknownSection, true, m.name, e.from);
            if (!isWord(e.at) && (left ? !named(left->markers, e.at) : std::none_of(file.music.begin(), file.music.end(), [&](const MusicDef& d) { return named(d.markers, e.at) != nullptr; })))
                add(Issue::UnknownSection, true, m.name, e.at);
            if ((e.land == LandKind::Section && !named(m.sections, e.landName)) || (e.land == LandKind::Marker && !named(m.markers, e.landName)))
                add(Issue::UnknownSection, true, m.name, e.landName);
            fill(m, e.fill, left ? left->bpm : m.bpm, e.from + ": ");
            for (size_t k = 0; k < i; ++k)
                if (m.enters[k].from == e.from) {
                    add(Issue::JumpHidden, false, m.name, e.from);
                    break;
                }
        }
    }

    void stems(const MusicDef& m) const {
        const auto parent = [&](const std::string& id, const std::string& in) {
            std::string at = in;
            size_t depth = 0;
            for (; !at.empty() && depth <= m.groups.size(); ++depth) {
                const StemGroupDef* g = named(m.groups, at);
                if (!g) break;
                at = g->in;
            }
            if (!at.empty()) add(Issue::UnknownParent, true, m.name, id); // no such group, or groups in a circle
        };
        for (const StemDef& s : m.stemItems) parent(s.name, s.in);
        for (const StemGroupDef& g : m.groups) {
            parent(g.name, g.in);
            const auto inside = [&](const auto& item) { return item.in == g.name; };
            if (std::none_of(m.stemItems.begin(), m.stemItems.end(), inside) && std::none_of(m.groups.begin(), m.groups.end(), inside)) add(Issue::EmptyGroup, false, m.name, g.name);
        }
        for (const ParamDef& p : m.params) {
            const auto outside = [&](float v) { return v < p.min || v > p.max; };
            if (!(p.max > p.min) || (p.hasInitial && outside(p.initial)) || std::any_of(p.states.begin(), p.states.end(), [&](const ParamState& s) { return outside(s.value); }))
                add(Issue::ParamRange, false, m.name, p.name);
        }
        for (const CurveDef& c : m.curves) {
            if (!named(m.params, c.from)) add(Issue::UnknownSource, false, m.name, c.from);
            if (std::none_of(m.stemItems.begin(), m.stemItems.end(), [&](const StemDef& s) { return c.target == s.name + ".volume"; }))
                add(Issue::UnknownTarget, false, m.name, c.target);
            if (!std::is_sorted(c.points.begin(), c.points.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; }))
                add(Issue::CurveOrder, false, m.name, c.from + " -> " + c.target);
        }
    }
};

} // namespace

void checkMusic(const EventFile& file, const std::function<double(const std::string&)>& seconds, const AddProblem& add) {
    const MusicCheck check{file, seconds, add};
    for (const MusicDef& m : file.music) check.track(m);
}

} // namespace mkaudio
