#include "mkaudio/Check.h"

#include "EventItems.h"
#include "EventText.h"
#include "MiniaudioConfig.h"
#include "Program.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <unordered_map>

namespace mkaudio {
namespace {

const char* const kStandard[] = {"master", "music", "sfx", "ui", "voice"};

std::string text(const char* format, double a, double b = 0.0) {
    char buffer[96];
    std::snprintf(buffer, sizeof(buffer), format, a, b);
    return buffer;
}

// Something that picks from what is in it: the event or a group
struct Holder {
    Container container;
    bool param;
    size_t children;
    bool weighted;
};

} // namespace

bool readClipInfo(const std::string& file, ClipInfo& out) {
    out = {};
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
    if (file.empty() || ma_decoder_init_file(file.c_str(), &config, &decoder) != MA_SUCCESS) return false;
    ma_uint64 frames = 0;
    const bool ok = ma_decoder_get_length_in_pcm_frames(&decoder, &frames) == MA_SUCCESS && frames > 0;
    out.sampleRate = decoder.outputSampleRate;
    out.channels = decoder.outputChannels;
    if (ok) {
        out.seconds = static_cast<double>(frames) / out.sampleRate;
        out.bytes = static_cast<uint64_t>(out.seconds * 48000.0) * out.channels * sizeof(float);
    }
    ma_decoder_uninit(&decoder);
    return ok;
}

const char* issueText(Issue issue) {
    switch (issue) {
    case Issue::NoClips: return "nothing to play%s";
    case Issue::MissingClip: return "the file %s is missing";
    case Issue::UnreadableClip: return "the file %s can't be read";
    case Issue::NoParam: return "a %s container needs a parameter";
    case Issue::UnknownBus: return "bus %s isn't defined";
    case Issue::DucksItself: return "it listens to %s, which is this bus or inside it";
    case Issue::TooManyClips: return "only the first %s play";
    case Issue::WeightsIgnored: return "clip weights do nothing in a %s container";
    case Issue::RepeatIgnored: return "a looping sound never repeats%s";
    case Issue::Distances: return "the silent distance isn't past the full one (%s)";
    case Issue::LongInMemory: return "a long clip is kept in memory, stream it: %s";
    case Issue::StemLength: return "stems have different lengths and drift apart: %s";
    case Issue::LoopRegion: return "the loop region is outside the track: %s";
    case Issue::LoopBars: return "the loop isn't whole bars, so switches come off the beat: %s bars";
    case Issue::UnusedClip: return "no event or track uses it%s";
    case Issue::UnknownPreset: return "there is no preset %s";
    case Issue::PresetLoop: return "it is made from itself, through %s";
    case Issue::UnknownParent: return "never plays, it isn't inside a group or track of this event (at most 8 deep): %s";
    case Issue::EmptyGroup: return "nothing is in %s";
    case Issue::UnknownSource: return "a curve starts at %s, which this event doesn't have";
    case Issue::UnknownTarget: return "a curve goes to %s, which doesn't exist here";
    case Issue::CurveOrder: return "the points of a curve go back: %s";
    case Issue::ParamRange: return "a parameter's range, default or state doesn't fit: %s";
    case Issue::UnknownState: return "never picked, it is no number or state of the parameter: %s";
    case Issue::UnusedModulator: return "no curve uses the modulator %s";
    case Issue::LfoFast: return "the wave is too fast to follow (at most 20 a second): %s";
    case Issue::NeverPlays: return "never plays, its chance or weight is 0: %s";
    case Issue::TrimOutside: return "nothing is left of the clip, or it is cut past its end: %s";
    case Issue::PastEnd: return "starts after the end of the event: %s";
    case Issue::ScatterFlat: return "a 2D sound has no place to scatter around%s";
    case Issue::TimelineIgnored: return "its start time does nothing, it isn't on a track or in a layer: %s";
    case Issue::ClipLoopRegion: return "all of the clip loops, its loop points are the wrong way round or outside of what plays: %s";
    case Issue::ClipLoopIgnored: return "loop points do nothing here, the clip doesn't loop or is streamed: %s";
    case Issue::BadColor: return "the color isn't RRGGBB: %s";
    case Issue::Memory: return "clips in memory are over the budget: %s";
    }
    return "%s";
}

std::vector<Problem> checkEvents(const EventFile& file, const CheckOptions& options) {
    std::vector<Problem> out;
    const auto add = [&](Issue issue, bool error, const char* kind, const std::string& name, std::string detail = {}) {
        out.push_back({issue, error, kind, name, std::move(detail)});
    };
    std::map<std::string, ClipInfo> infos; // by file, read once; seconds 0 = unreadable
    const auto info = [&](const std::string& path) -> const ClipInfo& {
        const auto [it, fresh] = infos.try_emplace(path);
        if (fresh && !readClipInfo(path, it->second)) it->second.seconds = 0.0;
        return it->second;
    };
    std::map<std::string, std::string> parents;
    for (const char* b : kStandard) parents[b] = "master";
    for (const BusDef& b : file.buses) parents[b.name] = b.parent.empty() ? "master" : b.parent;
    const auto bus = [&](const char* kind, const std::string& name, const std::string& used) {
        if (!used.empty() && !parents.count(used)) add(Issue::UnknownBus, false, kind, name, used);
    };
    const auto clips = [&](const char* kind, const std::string& name, const std::vector<ClipRef>& list) {
        if (list.empty()) add(Issue::NoClips, true, kind, name);
        for (const ClipRef& c : list) {
            if (c.file.empty()) add(Issue::MissingClip, true, kind, name, c.name.empty() ? "-" : c.name);
            else if (info(c.file).seconds <= 0.0) add(Issue::UnreadableClip, true, kind, name, c.name);
        }
    };

    for (const BusDef& b : file.buses) {
        if (b.name != "master") bus("mixbus", b.name, b.parent);
        for (const std::string* key : {&b.duckBy, &b.sidechain}) {
            if (key->empty() || (key == &b.sidechain && !b.compressor)) continue;
            bus("mixbus", b.name, *key);
            std::string at = *key;
            for (size_t i = 0; i <= parents.size() && at != b.name && at != "master" && parents.count(at); ++i) at = parents[at];
            if (at == b.name) add(Issue::DucksItself, false, "mixbus", b.name, *key);
        }
    }
    for (const SnapshotDef& s : file.snapshots)
        for (const SnapshotBus& b : s.buses) bus("snapshot", s.name, b.bus);

    for (const MusicDef& m : file.music) {
        clips("music", m.name, m.stems);
        bus("music", m.name, m.bus);
        if (m.stems.size() > 8) add(Issue::TooManyClips, false, "music", m.name, "8");
        double shortest = 0.0, longest = 0.0;
        for (const ClipRef& c : m.stems) {
            const double seconds = c.file.empty() ? 0.0 : info(c.file).seconds;
            if (seconds <= 0.0) continue;
            shortest = shortest > 0.0 ? std::min(shortest, seconds) : seconds;
            longest = std::max(longest, seconds);
        }
        if (m.loop && longest - shortest > 0.005) add(Issue::StemLength, false, "music", m.name, text("%.2f s, %.2f s", shortest, longest));
        if (!m.loop || shortest <= 0.0 || (m.loopStart == 0.0f && m.loopEnd == 0.0f)) continue;
        const double from = static_cast<double>(m.loopStart), to = m.loopEnd > 0.0f ? static_cast<double>(m.loopEnd) : shortest;
        if (from < 0.0 || from >= to || to > shortest + 0.005) {
            add(Issue::LoopRegion, false, "music", m.name, text("%.2f s to %.2f s", from, to));
            continue;
        }
        const double bars = (to - from) * static_cast<double>(m.bpm) / 60.0 / std::max(m.beatsPerBar, 1u);
        if (std::fabs(bars - std::round(bars)) * 60.0 / static_cast<double>(m.bpm) * m.beatsPerBar > 0.01) add(Issue::LoopBars, false, "music", m.name, text("%.2f", bars));
    }

    const PresetGraph presets(file.presets);
    const auto base = [&](const char* kind, const EventDef& e) {
        if (!e.base.empty() && presets.find(e.base) < 0) add(Issue::UnknownPreset, false, kind, e.name, e.base);
    };
    for (size_t i = 0; i < file.presets.size(); ++i) {
        base("preset", file.presets[i]);
        if (presets.loops[i]) add(Issue::PresetLoop, false, "preset", file.presets[i].name, file.presets[i].base);
    }

    std::set<std::string> inMemory;
    uint64_t bytes = 0;
    for (const EventDef& e : file.events) {
        std::vector<ClipRef> all;
        forEachClip(e, [&](const ClipRef& c) { all.push_back(c); });
        clips("event", e.name, all);
        bus("event", e.name, e.bus);
        base("event", e);

        const auto weighted = [](const std::vector<float>& weights) { return std::any_of(weights.begin(), weights.end(), [](float w) { return w != 1.0f; }); };
        std::unordered_map<std::string, size_t> ids; // parts by name
        std::vector<Holder> holders{{e.container, !e.param.empty(), e.clips.size(), weighted(e.weights)}}; // the event, then each part
        for (const NodeDef& n : e.nodes) {
            ids.emplace(n.id, holders.size());
            holders.push_back({n.container, !paramOf(e, &n).empty(), n.kind == NodeKind::Group ? n.clips.size() : 0, n.kind == NodeKind::Group && weighted(n.weights)});
        }
        for (const NodeDef& n : e.nodes) {
            const auto parentOf = [&](const NodeDef& node) { // 0: not a group or track
                const auto at = ids.find(node.in);
                return at == ids.end() || e.nodes[at->second - 1].kind == NodeKind::Clip ? size_t{0} : at->second;
            };
            size_t parent = n.in.empty() ? 0 : parentOf(n);
            uint32_t depth = 0;
            for (size_t at = parent; at && depth <= kMaxNesting; ++depth) at = e.nodes[at - 1].in.empty() ? 0 : parentOf(e.nodes[at - 1]);
            if ((!n.in.empty() && !parent) || depth > kMaxNesting) add(Issue::UnknownParent, true, "event", e.name, n.id);
            if (!n.in.empty() && !parent) continue;
            if (parent == 0 && (n.kind == NodeKind::Track || n.part != Part::Body)) continue; // these play by themselves
            ++holders[parent].children;
            holders[parent].weighted = holders[parent].weighted || n.weight != 1.0f;
        }
        for (size_t i = 0; i < holders.size(); ++i) {
            const Holder& h = holders[i];
            const NodeKind kind = i ? e.nodes[i - 1].kind : NodeKind::Group;
            if (kind == NodeKind::Clip) continue;
            if (i && h.children == 0) add(Issue::EmptyGroup, false, "event", e.name, e.nodes[i - 1].id);
            if (kind == NodeKind::Track) continue;
            if ((h.container == Container::Switch || h.container == Container::Blend) && h.children > 1 && !h.param)
                add(Issue::NoParam, false, "event", e.name, containerName(h.container));
            if (h.container != Container::Random && h.weighted) add(Issue::WeightsIgnored, false, "event", e.name, containerName(h.container));
        }
        for (const NodeDef& n : e.nodes) {
            float value = 0.0f;
            if (n.when.empty() || parseFinite(n.when, value)) continue;
            const auto in = n.in.empty() ? ids.end() : ids.find(n.in);
            const uint32_t param = paramNamed(e, paramOf(e, in == ids.end() ? nullptr : &e.nodes[in->second - 1]));
            if (param == kMissing || !stateValue(e.params[param], n.when, value)) add(Issue::UnknownState, false, "event", e.name, n.id + ".when " + n.when);
        }
        if (e.chance <= 0.0f) add(Issue::NeverPlays, false, "event", e.name, "chance");
        if (e.hasColor && e.color > 0xFFFFFFu) add(Issue::BadColor, false, "event", e.name, std::to_string(e.color));
        if (!e.spatial && (e.scatterMin > 0.0f || e.scatterMax > 0.0f || e.scatterHeight > 0.0f)) add(Issue::ScatterFlat, false, "event", e.name);
        if (e.loop && e.length > 0.0f && e.loopStart >= e.length)
            add(Issue::LoopRegion, false, "event", e.name, text("%.2f s to %.2f s", static_cast<double>(e.loopStart), static_cast<double>(e.length)));
        for (const NodeDef& n : e.nodes) {
            const auto at = n.in.empty() ? ids.end() : ids.find(n.in);
            const NodeDef* in = at == ids.end() ? nullptr : &e.nodes[at->second - 1];
            const Container container = in ? in->container : e.container;
            const bool picked = in ? in->kind == NodeKind::Group : n.kind != NodeKind::Track && n.part == Part::Body;
            if (n.chance <= 0.0f || (n.weight <= 0.0f && picked && container == Container::Random)) add(Issue::NeverPlays, false, "event", e.name, n.id);
            if (n.at > 0.0f && !usesAt(e, n)) add(Issue::TimelineIgnored, false, "event", e.name, n.id);
            const auto past = [&](const NodeDef& part) { return e.length > 0.0f && startOf(e, part) >= static_cast<double>(e.length); };
            if (usesAt(e, n) && past(n) && !(in && past(*in))) add(Issue::PastEnd, false, "event", e.name, n.id);
            if (n.kind == NodeKind::Clip && (n.loopFrom > 0.0f || n.loopTo > 0.0f)) { // as loopRegion does it
                const double from = n.loopFrom > 0.0f ? static_cast<double>(n.loopFrom) : static_cast<double>(std::max(n.from, 0.0f)), to = static_cast<double>(n.loopTo);
                const double seconds = n.clip.file.empty() ? 0.0 : info(n.clip.file).seconds, trim = static_cast<double>(n.to);
                const double end = trim > 0.0 && seconds > 0.0 ? std::min(trim, seconds) : std::max(trim, seconds); // 0: not known
                const NodeDef* top = &n;
                for (uint32_t depth = 0; !top->in.empty() && depth <= kMaxNesting && ids.count(top->in); ++depth) top = &e.nodes[ids[top->in] - 1];
                if (top->part != Part::Body || (!n.loop && !(e.loop && !comesRound(e))) || e.stream)
                    add(Issue::ClipLoopIgnored, false, "event", e.name, n.id);
                else if (from < static_cast<double>(n.from) || (to > 0.0 && to <= from) || (end > 0.0 && (from >= end || to > end + 0.005)))
                    add(Issue::ClipLoopRegion, true, "event", e.name, n.id + (to > 0.0 ? text(" %.2f s to %.2f s", from, to) : text(" from %.2f s", from)));
            }
            if (n.kind != NodeKind::Clip || n.clip.file.empty() || (n.from <= 0.0f && n.to <= 0.0f)) continue;
            const double seconds = info(n.clip.file).seconds, from = static_cast<double>(n.from), to = static_cast<double>(n.to);
            if (seconds <= 0.0) continue;
            const bool nothing = from >= seconds || (to > 0.0 && to <= from);
            if (nothing || to > seconds + 0.005)
                add(Issue::TrimOutside, nothing, "event", e.name, n.id + (to > 0.0 ? text(" %.2f s to %.2f s", from, to) : text(" from %.2f s", from)) + text(" of %.2f s", seconds));
        }
        for (const ParamDef& p : e.params) {
            const auto outside = [&](float v) { return v < p.min || v > p.max; };
            if (!(p.max > p.min) || (p.hasInitial && outside(p.initial)) || std::any_of(p.states.begin(), p.states.end(), [&](const ParamState& s) { return outside(s.value); }))
                add(Issue::ParamRange, false, "event", e.name, p.name);
        }
        for (const CurveDef& c : e.curves) {
            const std::string name = c.from + " -> " + c.target;
            const bool modulator = std::any_of(e.modulators.begin(), e.modulators.end(), [&](const ModulatorDef& m) { return m.name == c.from; });
            if (!modulator && paramNamed(e, c.from) == kMissing) add(Issue::UnknownSource, false, "event", e.name, c.from);
            const auto [part, value] = splitTarget(c.target);
            if ((value != "volume" && value != "pitch" && value != "lowpass") || (part.data() && !ids.count(std::string(part))))
                add(Issue::UnknownTarget, false, "event", e.name, c.target);
            for (size_t i = 1; i < c.points.size(); ++i)
                if (c.points[i].x < c.points[i - 1].x) {
                    add(Issue::CurveOrder, false, "event", e.name, name);
                    break;
                }
        }
        for (const ModulatorDef& m : e.modulators) {
            if (m.kind == ModulatorKind::Follower) bus("event", e.name, m.bus);
            if (std::none_of(e.curves.begin(), e.curves.end(), [&](const CurveDef& c) { return c.from == m.name; }))
                add(Issue::UnusedModulator, false, "event", e.name, m.name);
            else if (m.kind == ModulatorKind::Lfo && m.rate > kLfoLimit) add(Issue::LfoFast, false, "event", e.name, m.name + text(" (%g Hz)", static_cast<double>(m.rate)));
        }
        if (!needsProgram(e)) {
            if ((e.container == Container::Blend || e.container == Container::Layer) && e.clips.size() > 4) add(Issue::TooManyClips, false, "event", e.name, "4");
        } else if (!hasTimeline(e) && std::any_of(holders.begin(), holders.end(), [](const Holder& h) {
                       return (h.container == Container::Blend || h.container == Container::Layer) && h.children > kMaxParts;
                   })) {
            add(Issue::TooManyClips, false, "event", e.name, std::to_string(kMaxParts));
        }
        if (e.loop && (e.repeatMin > 0.0f || e.repeatMax > 0.0f)) add(Issue::RepeatIgnored, false, "event", e.name);
        if (e.spatial && e.maxDistance <= e.minDistance)
            add(Issue::Distances, false, "event", e.name, text("%g m, %g m", static_cast<double>(e.minDistance), static_cast<double>(e.maxDistance)));
        if (e.stream) continue;
        for (const ClipRef& c : all) {
            if (c.file.empty()) continue;
            const ClipInfo& i = info(c.file);
            if (i.seconds > options.longSeconds)
                add(Issue::LongInMemory, false, "event", e.name, c.name + text(" (%.0f s, %.1f MB)", i.seconds, static_cast<double>(i.bytes) / 1048576.0));
            if (inMemory.insert(c.file).second) bytes += i.bytes;
        }
    }
    if (options.maxClipBytes > 0 && bytes > options.maxClipBytes)
        add(Issue::Memory, true, "", "", text("%.1f MB of %.1f MB", static_cast<double>(bytes) / 1048576.0, static_cast<double>(options.maxClipBytes) / 1048576.0));

    std::set<std::string> used;
    for (const std::vector<EventDef>* defs : {&file.presets, &file.events}) // a clip only a preset names is used too: without the file the preset breaks
        for (const EventDef& e : *defs) forEachClip(e, [&](const ClipRef& c) { used.insert(c.name); });
    for (const MusicDef& m : file.music)
        for (const ClipRef& c : m.stems) used.insert(c.name);
    for (const std::string& f : options.audioFiles)
        if (!used.count(f)) add(Issue::UnusedClip, false, "clip", f);
    return out;
}

} // namespace mkaudio
