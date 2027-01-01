#include "mkaudio/Check.h"
#include "mkaudio/Names.h"

#include "CheckDialogue.h"
#include "CheckMusic.h"
#include "EffectDefs.h"
#include "EventItems.h"
#include "EventText.h"
#include "MiniaudioConfig.h"
#include "MusicGraph.h"
#include "Program.h"
#include "SynthDefs.h"
#include "Vorbis.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <span>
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

bool readClipInfo(const std::string& file, ClipInfo& out, const Decoders* decoders) {
    out = {};
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    useDecoders(config, decoders);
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
    case Issue::SendLoop: return "a send leads back to its own bus and is left out: %s";
    case Issue::UnknownEffect: return "there is no such effect, value or send: %s";
    case Issue::EffectRange: return "outside of what the effect takes, the nearest value plays: %s";
    case Issue::EffectCount: return "too many effects or sends, only the first %s play";
    case Issue::HeavyEffect: return "every sound of this event has its own convolution, better send it to a bus that has one: %s";
    case Issue::LongImpulse: return "the recording of a convolution is cut at 10 seconds: %s";
    case Issue::HdrUnused: return "HDR does nothing useful here, no bus above the event has it or its window is under 6 dB: %s";
    case Issue::MarkerOutside: return "the marker is outside of the sound, so it is never reached: %s";
    case Issue::NameClash: return "another name makes the same constant, so both are left out of the header: %s";
    case Issue::SectionRange: return "the section doesn't end after its start, or starts outside of the music: %s";
    case Issue::SectionOverlap: return "two sections cover the same time, the one that starts later wins: %s";
    case Issue::SectionBars: return "the section is jumped to or repeated, but isn't whole bars: %s";
    case Issue::UnknownSection: return "there is no such section or marker: %s";
    case Issue::UnknownTrack: return "there is no such music track: %s";
    case Issue::UnknownFill: return "the fill isn't an event: %s";
    case Issue::FillLength: return "the fill is shorter than its beats, so there is a hole: %s";
    case Issue::JumpHidden: return "a line before it always wins, so it is never used: %s";
    case Issue::NeverReached: return "no way leads to this section: %s";
    case Issue::TempoOrder: return "tempo changes go back in time, or have no tempo or beats: %s";
    case Issue::PlaylistLoop: return "a playlist can't play a playlist, it is skipped: %s";
    case Issue::NeverEnds: return "its sections never end, so the playlist stays on it: %s";
    case Issue::ConeOrder: return "the outer angle of the cone is smaller than the inner one: %s";
    case Issue::SpatialUnused: return "only a 3D event uses this: %s";
    case Issue::MaterialTwice: return "this material is there twice, the first one counts: %s";
    case Issue::MaterialUnknown: return "a scene uses this surface, but it has no material and there is no default: %s";
    case Issue::MissingRecording: return "a voice isn't recorded in a language: %s";
    case Issue::PlaceholderVoice: return "a voice from a text-to-speech program: %s";
    case Issue::DialogueClash: return "a dialogue has the name of an event, say plays the event: %s";
    case Issue::NeverSaid: return "this line is never said: %s";
    case Issue::CueOrder: return "later subtitles are out of order, or past the end of the clip: %s";
    case Issue::MissingText: return "no text for a subtitle in a language: %s";
    case Issue::UnknownPlayed: return "something plays a name nobody defined: %s";
    case Issue::NeverPlayed: return "nothing plays this event: %s";
    case Issue::CompressClash: return "events want different compression for one clip: %s";
    case Issue::UnknownSynth: return "no such kind of sound without a file: %s";
    case Issue::SynthRange: return "a value out of range plays as the nearest one: %s";
    case Issue::SynthEndless: return "it never ends, so what comes after it is never heard: %s";
    case Issue::SynthRounds: return "it plays for its length and stops, as the event comes round: %s";
    case Issue::SynthTwoCurves: return "two curves turn the same value, the last one counts: %s";
    case Issue::UnknownAction: return "an action names something that isn't there: %s";
    case Issue::ActionLoop: return "its actions start it again at once, for ever: %s";
    case Issue::UnknownVca: return "no vca line makes this one: %s";
    case Issue::Memory: return "clips in memory are over the budget: %s";
    }
    return "%s";
}

namespace {
// The events its "event:" clips name
std::vector<std::string> eventClips(const EventDef& e) {
    std::vector<std::string> out;
    const auto take = [&](const ClipRef& c) {
        if (isEventClip(c)) out.push_back(c.name.substr(kEventClip.size()));
    };
    for (const ClipRef& c : e.clips) take(c);
    for (const NodeDef& n : e.nodes) {
        if (n.kind == NodeKind::Clip) take(n.clip);
        for (const ClipRef& c : n.clips) take(c);
    }
    return out;
}
} // namespace

std::vector<Problem> checkEvents(const EventFile& file, const CheckOptions& options) {
    std::vector<Problem> out;
    const auto add = [&](Issue issue, bool error, const char* kind, const std::string& name, std::string detail = {}) {
        out.push_back({issue, error, kind, name, std::move(detail)});
    };
    std::map<std::string, ClipInfo> infos; // by file, read once; seconds 0 = unreadable
    const auto info = [&](const std::string& path) -> const ClipInfo& {
        const auto [it, fresh] = infos.try_emplace(path);
        if (fresh && !readClipInfo(path, it->second, options.decoders)) it->second.seconds = 0.0;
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
            else if (info(c.file).seconds <= 0.0 || (std::string_view(kind) == "music" && c.name.ends_with(".opus"))) add(Issue::UnreadableClip, true, kind, name, c.name);
        }
    };

    std::set<std::string> materials;
    for (const MaterialDef& m : file.materials)
        if (!materials.insert(m.name).second) add(Issue::MaterialTwice, false, "", "", m.name);
    if (!materials.empty() && !materials.contains("default"))
        for (const std::string& s : std::set<std::string>(options.surfaces.begin(), options.surfaces.end()))
            if (!s.empty() && !materials.contains(s)) add(Issue::MaterialUnknown, false, "", "", s);

    for (const BusDef& b : file.buses) {
        if (b.name != "master") bus("mixbus", b.name, b.parent);
        if (!b.vca.empty() && std::none_of(file.vcas.begin(), file.vcas.end(), [&](const VcaDef& v) { return v.name == b.vca; })) add(Issue::UnknownVca, false, "mixbus", b.name, b.vca);
        for (const std::string* key : {&b.duckBy, &b.sidechain}) {
            if (key->empty() || (key == &b.sidechain && !b.compressor)) continue;
            bus("mixbus", b.name, *key);
            std::string at = *key;
            for (size_t i = 0; i <= parents.size() && at != b.name && at != "master" && parents.count(at); ++i) at = parents[at];
            if (at == b.name) add(Issue::DucksItself, false, "mixbus", b.name, *key);
        }
    }
    // Effects and sends of a bus or an event
    const auto outside = [](const EffectKey& key, float value) { return !(value >= key.min && value <= key.max); };
    const auto mixing = [&](const char* kind, const std::string& name, const std::vector<EffectDef>& effects, const std::vector<SendDef>& sends, uint32_t most,
                            uint32_t mostSends) {
        for (const EffectDef& e : effects) {
            const std::span<const EffectKey> keys = effectKeys(e.kind);
            if (keys.empty()) add(Issue::UnknownEffect, true, kind, name, e.id);
            for (size_t i = 0; i < keys.size(); ++i)
                if (outside(keys[i], e.values[i])) add(Issue::EffectRange, false, kind, name, e.id + '.' + keys[i].name + text(" %g", static_cast<double>(e.values[i])));
            if (e.kind == EffectKind::Compressor) bus(kind, name, e.sidechain);
            if (e.kind != EffectKind::Convolution) continue;
            clips(kind, name, {e.ir});
            if (const double seconds = e.ir.file.empty() ? 0.0 : info(e.ir.file).seconds; seconds > static_cast<double>(kMaxImpulse))
                add(Issue::LongImpulse, false, kind, name, e.ir.name + text(" (%.1f s)", seconds));
        }
        for (const SendDef& s : sends) {
            bus(kind, name, s.bus);
            if (!(s.amount >= 0.0f && s.amount <= kMaxSend)) add(Issue::EffectRange, false, kind, name, "send." + s.bus + text(" %g", static_cast<double>(s.amount)));
        }
        if (effects.size() > most) add(Issue::EffectCount, false, kind, name, std::to_string(most));
        if (sends.size() > mostSends) add(Issue::EffectCount, false, kind, name, std::to_string(mostSends));
    };
    {
        std::map<std::string, uint32_t> number{{"master", 0}};
        for (const auto& [name, parent] : parents) number.emplace(name, static_cast<uint32_t>(number.size()));
        std::vector<uint32_t> above(number.size(), 0);
        for (const auto& [name, parent] : parents)
            if (const auto at = number.find(parent); at != number.end()) above[number[name]] = at->second;
        std::vector<std::pair<uint32_t, uint32_t>> sends;
        std::vector<std::string> names;
        for (const BusDef& b : file.buses)
            for (size_t i = 0; i < b.sends.size() && i < kMaxBusSends; ++i)
                if (const auto at = number.find(b.sends[i].bus); at != number.end()) {
                    sends.push_back({number[b.name], at->second});
                    names.push_back(b.name);
                }
        const std::vector<bool> plays = sendsThatPlay(above, sends);
        size_t at = 0;
        for (const BusDef& b : file.buses) {
            mixing("mixbus", b.name, b.effects, b.sends, kMaxBusEffects, kMaxBusSends);
            for (; at < sends.size() && names[at] == b.name; ++at)
                if (!plays[at])
                    for (const auto& [name, i] : number)
                        if (i == sends[at].second) add(Issue::SendLoop, true, "mixbus", b.name, name);
            if (b.hdrWindow > 0.0f && b.hdrWindow < 6.0f) add(Issue::HdrUnused, false, "mixbus", b.name, text("%g dB", static_cast<double>(b.hdrWindow)));
        }
    }
    const auto busDef = [&](const std::string& name) -> const BusDef* {
        for (const BusDef& b : file.buses)
            if (b.name == name) return &b;
        return nullptr;
    };
    // "<effect>.<key>", "<effect>.on" or "send.<bus>" of a list of effects and sends. key: null for the ones without a range of their own
    const auto named = [](const std::vector<EffectDef>& effects, const std::vector<SendDef>& sends, const std::string& what, const EffectKey*& key) {
        const auto [part, value] = splitTarget(what);
        key = nullptr;
        if (value.starts_with("send.")) return std::any_of(sends.begin(), sends.end(), [bus = value.substr(5)](const SendDef& s) { return s.bus == bus; });
        for (const EffectDef& e : effects) {
            if (e.id != part) continue;
            const uint32_t i = effectKeyNamed(e.kind, value);
            if (i != kNoKey) key = &effectKeys(e.kind)[i];
            return key || value == "on";
        }
        return false;
    };
    for (const SnapshotDef& s : file.snapshots) {
        for (const SnapshotBus& b : s.buses) bus("snapshot", s.name, b.bus);
        for (const SnapshotSet& set : s.sets) {
            bus("snapshot", s.name, set.bus);
            const std::string what = set.bus + ' ' + set.what;
            const EffectKey* key = nullptr;
            if (const BusKey* own = busKeyNamed(set.what)) key = &own->key;
            else if (const BusDef* b = busDef(set.bus); !b || !named(b->effects, b->sends, set.what, key)) {
                add(Issue::UnknownEffect, true, "snapshot", s.name, what);
                continue;
            }
            const bool send = set.what.starts_with("send."); // the rest without a key is "on"
            if (key ? outside(*key, set.value) : !(set.value >= 0.0f && set.value <= (send ? kMaxSend : 1.0f)))
                add(Issue::EffectRange, false, "snapshot", s.name, what + text(" %g", static_cast<double>(set.value)));
        }
    }

    // Curves of a bus or a snapshot: from one of its parameters, to something that is there
    const auto values = [&](const char* kind, const std::string& name, const std::vector<ParamDef>& params, const std::vector<CurveDef>& curves,
                            const std::function<bool(const CurveDef&)>& there) {
        for (const ParamDef& p : params) {
            const auto inside = [&](float v) { return v >= p.min && v <= p.max; };
            if (!(p.max > p.min) || (p.hasInitial && !inside(p.initial)) || std::any_of(p.states.begin(), p.states.end(), [&](const ParamState& s) { return !inside(s.value); }))
                add(Issue::ParamRange, false, kind, name, p.name);
        }
        for (const CurveDef& c : curves) {
            const std::string what = c.from + ' ' + c.target;
            if (std::none_of(params.begin(), params.end(), [&](const ParamDef& p) { return p.name == c.from; })) add(Issue::UnknownSource, true, kind, name, what);
            if (!there(c)) add(Issue::UnknownTarget, true, kind, name, what);
            if (!std::is_sorted(c.points.begin(), c.points.end(), [](const CurvePoint& a, const CurvePoint& b) { return a.x < b.x; })) add(Issue::CurveOrder, false, kind, name, what);
        }
    };
    for (const BusDef& b : file.buses)
        values("mixbus", b.name, b.params, b.curves, [&](const CurveDef& c) {
            const EffectKey* key = nullptr;
            return c.target == "volume" || c.target == "lowpass" || busKeyNamed(c.target) || named(b.effects, b.sends, c.target, key);
        });
    for (const SnapshotDef& s : file.snapshots) {
        values("snapshot", s.name, s.params, s.curves, [&](const CurveDef& c) { return c.target == "intensity" && !s.output; });
        for (const CurveDef& c : s.curves)
            if (c.target == "intensity" && std::any_of(c.points.begin(), c.points.end(), [](const CurvePoint& p) { return !(p.y >= 0.0f && p.y <= 1.0f); }))
                add(Issue::EffectRange, false, "snapshot", s.name, c.from + " intensity");
    }

    for (const MusicDef& m : file.music) {
        std::vector<ClipRef> stems = m.stems;
        for (const StemDef& s : m.stemItems) stems.push_back(s.clip);
        if (!stems.empty() || m.tracks.empty()) clips("music", m.name, stems);
        bus("music", m.name, m.bus);
        if (stems.size() > kMusicStems) add(Issue::TooManyClips, false, "music", m.name, std::to_string(kMusicStems));
        double shortest = 0.0, longest = 0.0;
        for (const ClipRef& c : stems) {
            const double seconds = c.file.empty() ? 0.0 : info(c.file).seconds;
            if (seconds <= 0.0) continue;
            shortest = shortest > 0.0 ? std::min(shortest, seconds) : seconds;
            longest = std::max(longest, seconds);
        }
        if (m.loop && longest - shortest > 0.005) add(Issue::StemLength, false, "music", m.name, text("%.2f s, %.2f s", shortest, longest));
        if (!m.loop || !m.sections.empty() || shortest <= 0.0 || (m.loopStart == 0.0f && m.loopEnd == 0.0f)) continue;
        const double from = static_cast<double>(m.loopStart), to = m.loopEnd > 0.0f ? static_cast<double>(m.loopEnd) : shortest;
        if (from < 0.0 || from >= to || to > shortest + 0.005) {
            add(Issue::LoopRegion, false, "music", m.name, text("%.2f s to %.2f s", from, to));
            continue;
        }
        if (!m.tempos.empty()) {
            const TempoMap tempo(m, 48000.0);
            const TempoMap::Place first = tempo.place(std::llround(from * 48000.0)), last = tempo.place(std::llround(to * 48000.0));
            const double off = std::fabs(first.beat * first.frames - last.beat * last.frames);
            if (std::min(off, std::fabs(last.frames * last.beats - off)) > 480.0) add(Issue::LoopBars, false, "music", m.name, text("%.2f", last.bar - first.bar + (last.beat - first.beat) / last.beats));
            continue;
        }
        const double bars = (to - from) * static_cast<double>(m.bpm) / 60.0 / std::max(m.beatsPerBar, 1u);
        if (std::fabs(bars - std::round(bars)) * 60.0 / static_cast<double>(m.bpm) * m.beatsPerBar > 0.01) add(Issue::LoopBars, false, "music", m.name, text("%.2f", bars));
    }

    // Markers below 0 or past `end` seconds (0: not known)
    const auto markers = [&](const char* kind, const std::string& name, const std::vector<MarkerDef>& list, double end) {
        for (const MarkerDef& m : list)
            if (const double at = static_cast<double>(m.at); at < 0.0 || (end > 0.0 && at >= end)) add(Issue::MarkerOutside, false, kind, name, m.name + text(" at %.2f s", at));
    };
    for (const MusicDef& m : file.music) {
        double longest = 0.0;
        for (const ClipRef& c : m.stems)
            if (!c.file.empty()) longest = std::max(longest, info(c.file).seconds);
        for (const StemDef& s : m.stemItems)
            if (!s.clip.file.empty()) longest = std::max(longest, info(s.clip.file).seconds);
        const double loopEnd = static_cast<double>(m.loopEnd);
        if (m.loop && m.sections.empty() && m.loopEnd > std::max(m.loopStart, 0.0f)) longest = longest > 0.0 ? std::min(longest, loopEnd) : loopEnd; // what is after it never plays
        markers("music", m.name, m.markers, longest);
    }
    checkMusic(file, [&](const std::string& clip) { return info(clip).seconds; },
               [&](Issue issue, bool error, const std::string& track, const std::string& detail) { add(issue, error, "music", track, detail); });

    const PresetGraph presets(file.presets);
    const auto base = [&](const char* kind, const EventDef& e) {
        if (!e.base.empty() && presets.find(e.base) < 0) add(Issue::UnknownPreset, false, kind, e.name, e.base);
    };
    for (size_t i = 0; i < file.presets.size(); ++i) {
        base("preset", file.presets[i]);
        markers("preset", file.presets[i].name, file.presets[i].markers, 0.0); // which clips play is up to its events
        if (presets.loops[i]) add(Issue::PresetLoop, false, "preset", file.presets[i].name, file.presets[i].base);
    }

    const auto endOf = [&](const EventDef& e) { // seconds of its timeline, or of what plays of a clip
        const auto seconds = [&](const ClipRef& c) { return c.file.empty() ? 0.0 : info(c.file).seconds; };
        if (hasTimeline(e)) return lengthOf(e, seconds);
        double end = 0.0;
        for (const ClipRef& c : e.clips) end = std::max(end, seconds(c));
        for (const NodeDef& n : e.nodes) {
            for (const ClipRef& c : n.clips) end = std::max(end, seconds(c));
            if (n.kind == NodeKind::Synth && n.synth.other.empty()) end = std::max(end, synthSeconds(n.synth));
            if (n.kind != NodeKind::Clip) continue;
            const double whole = seconds(n.clip), to = n.to > 0.0f ? std::min(static_cast<double>(n.to), whole) : whole;
            end = std::max(end, to - static_cast<double>(std::max(n.from, 0.0f)));
        }
        return end;
    };

    const auto leaf = [](const NodeDef& n) { return n.kind == NodeKind::Clip || n.kind == NodeKind::Synth; };
    std::set<std::string> inMemory;
    uint64_t bytes = 0;
    for (const EventDef& e : file.events) {
        std::vector<ClipRef> all;
        forEachClip(e, [&](const ClipRef& c) { all.push_back(c); });
        if (!all.empty() || (eventClips(e).empty() && std::none_of(e.nodes.begin(), e.nodes.end(), [](const NodeDef& n) { return n.kind == NodeKind::Synth; }))) clips("event", e.name, all);
        bus("event", e.name, e.bus);
        base("event", e);
        mixing("event", e.name, e.effects, e.sends, kMaxEventEffects, kMaxEventSends);
        for (const EffectDef& effect : e.effects)
            if (effect.kind == EffectKind::Convolution) add(Issue::HeavyEffect, false, "event", e.name, effect.id);
        if (e.loudness != 0.0f) {
            bool hdr = false;
            std::string at = e.bus.empty() ? "sfx" : e.bus;
            for (size_t i = 0; i <= parents.size() + 1; ++i) {
                if (const BusDef* b = busDef(at)) hdr = hdr || b->hdrWindow > 0.0f;
                const auto up = parents.find(at);
                if (at == "master") break;
                at = up == parents.end() ? "master" : up->second;
            }
            if (!hdr) add(Issue::HdrUnused, false, "event", e.name, "loudness");
        }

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
                return at == ids.end() || leaf(e.nodes[at->second - 1]) ? size_t{0} : at->second;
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
            if (kind == NodeKind::Clip || kind == NodeKind::Synth) continue;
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
            if (n.kind == NodeKind::Synth) {
                if (!n.synth.other.empty()) add(Issue::UnknownSynth, true, "event", e.name, n.id + ' ' + n.synth.other);
                for (const std::string& s : synthOutOfRange(n.synth)) add(Issue::SynthRange, false, "event", e.name, n.id + '.' + s);
                for (const std::string& s : synthTwoCurves(e.curves, n.id, n.synth)) add(Issue::SynthTwoCurves, false, "event", e.name, s);
                if (picked && container == Container::Sequence && holders[in ? at->second : 0].children > 1 && e.loop && !comesRound(e) && n.synth.other.empty() && synthEndless(n.synth.kind))
                    add(Issue::SynthEndless, false, "event", e.name, n.id);
                const NodeDef* top = &n;
                for (uint32_t depth = 0; !top->in.empty() && depth <= kMaxNesting && ids.count(top->in); ++depth) top = &e.nodes[ids[top->in] - 1];
                if (top->part == Part::Body && comesRound(e) && n.synth.other.empty() && synthEndless(n.synth.kind)) add(Issue::SynthRounds, false, "event", e.name, n.id);
            }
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
        std::vector<std::string> flat; // what only a 3D event uses
        if (!e.spatial && e.size > 0.0f) flat.push_back("size");
        if (!e.spatial && e.coneInner < 360.0f) flat.push_back("cone");
        for (const CurveDef& c : e.curves) {
            const std::string name = c.from + " -> " + c.target;
            const bool modulator = std::any_of(e.modulators.begin(), e.modulators.end(), [&](const ModulatorDef& m) { return m.name == c.from; });
            if (!modulator && paramNamed(e, c.from) == kMissing) add(Issue::UnknownSource, false, "event", e.name, c.from);
            const auto [part, value] = splitTarget(c.target);
            const bool effect = part.data() && std::any_of(e.effects.begin(), e.effects.end(), [p = part](const EffectDef& d) { return d.id == p; });
            if (const EffectKey* key = nullptr; effect || value.starts_with("send.")) {
                if (!named(e.effects, e.sends, c.target, key)) add(Issue::UnknownEffect, true, "event", e.name, c.target);
            } else if (!part.data() && (value == "flat" || value == "spread")) {
                if (!e.spatial) flat.push_back(c.target);
            } else if (part.data() && ids.count(std::string(part)) && e.nodes[ids[std::string(part)] - 1].kind == NodeKind::Synth && synthCurves(e.nodes[ids[std::string(part)] - 1].synth, value)) {
                // a value of a sound without a file
            } else if ((value != "volume" && value != "pitch" && value != "lowpass") || (part.data() && !ids.count(std::string(part))))
                add(Issue::UnknownTarget, false, "event", e.name, c.target);
            for (size_t i = 1; i < c.points.size(); ++i)
                if (c.points[i].x < c.points[i - 1].x) {
                    add(Issue::CurveOrder, false, "event", e.name, name);
                    break;
                }
        }
        if (!flat.empty()) {
            std::string all;
            for (const std::string& f : flat)
                if (all.find(f) == std::string::npos) all += (all.empty() ? "" : ", ") + f;
            add(Issue::SpatialUnused, false, "event", e.name, all);
        }
        if (e.coneOuter < e.coneInner) add(Issue::ConeOrder, false, "event", e.name, text("%g, %g", static_cast<double>(e.coneOuter), static_cast<double>(e.coneInner)));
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
        if (!e.markers.empty()) markers("event", e.name, e.markers, endOf(e));
        if (e.stream) continue;
        for (const ClipRef& c : all) {
            if (c.file.empty()) continue;
            const ClipInfo& i = info(c.file);
            if (i.seconds > options.longSeconds)
                add(Issue::LongInMemory, false, "event", e.name, c.name + text(" (%.0f s, %.1f MB)", i.seconds, static_cast<double>(i.bytes) / 1048576.0));
            if (inMemory.insert(c.file).second) bytes += i.bytes;
        }
    }
    // "do" lines: of events and of presets
    std::map<std::string, const EventDef*> byName;
    for (const EventDef& e : file.events) byName.emplace(e.name, &e);
    const auto among = [](const auto& list, const std::string& name) { return std::any_of(list.begin(), list.end(), [&](const auto& item) { return item.name == name; }); };
    const auto actions = [&](const char* kind, const EventDef& e) {
        for (const ActionDef& a : e.actions) {
            const bool missing = a.kind == ActionKind::Play || a.kind == ActionKind::Stop ? !byName.count(a.target)
                                 : a.kind == ActionKind::Snapshot ? !among(file.snapshots, a.target)
                                 : a.kind == ActionKind::Music    ? a.target != "none" && !among(file.music, a.target)
                                                                  : false; // a parameter may be the game's
            if (missing) add(Issue::UnknownAction, false, kind, e.name, a.target);
        }
    };
    for (const EventDef& p : file.presets) actions("preset", p);
    for (const EventDef& e : file.events)
        for (const std::string& name : eventClips(e))
            if (!byName.count(name)) add(Issue::UnknownAction, false, "event", e.name, std::string(kEventClip) + name);
    for (const EventDef& e : file.events) {
        actions("event", e);
        // Does a chain of starts without a wait lead back here?
        std::set<const EventDef*> seen;
        std::vector<const EventDef*> todo{&e};
        bool loops = false;
        const auto follow = [&](const std::string& name) {
            const auto next = byName.find(name);
            if (next == byName.end()) return;
            if (next->second == &e) loops = true;
            else if (seen.insert(next->second).second) todo.push_back(next->second);
        };
        while (!todo.empty() && !loops) {
            const EventDef* const at = todo.back();
            todo.pop_back();
            for (const std::string& name : eventClips(*at)) follow(name);
            for (const ActionDef& a : at->actions) {
                if (a.kind != ActionKind::Play || a.when != ActionWhen::Start || a.after > 0.0f) continue;
                follow(a.target);
            }
        }
        if (loops) add(Issue::ActionLoop, false, "event", e.name, e.name);
    }
    for (const NameClashInfo& c : nameClashes(file)) {
        std::string all, kind = c.space == "bus" ? "mixbus" : c.space, name = c.names.back();
        for (const std::string& n : c.names) all += (all.empty() ? "" : ", ") + n;
        if (c.space == "param" || c.space == "marker") { // told where the last of them is
            const auto has = [&](const auto& list) { return std::any_of(list.begin(), list.end(), [&](const auto& item) { return item.name == c.names.back(); }); };
            const bool param = c.space == "param";
            kind.clear();
            for (const EventDef& e : file.events) {
                const bool here = param ? e.param == c.names.back() || has(e.params) || std::any_of(e.nodes.begin(), e.nodes.end(), [&](const NodeDef& n) { return n.param == c.names.back(); })
                                        : has(e.markers);
                if (!here || !kind.empty()) continue;
                kind = "event";
                name = e.name;
            }
            for (const MusicDef& m : file.music) {
                if (!kind.empty() || !(param ? m.stemParam == c.names.back() || has(m.params) : has(m.markers))) continue;
                kind = "music";
                name = m.name;
            }
        }
        out.push_back({Issue::NameClash, false, kind, name, all});
    }
    checkDialogue(file, options, endOf, [&](Issue issue, const char* kind, const std::string& name, const std::string& detail) { add(issue, false, kind, name, detail); });
    if (options.code) {
        const PlayedCheck played = checkPlayed(file, options.played);
        for (const PlayedName* n : played.unknown) {
            const char* const kind = n->kind == PlayedKind::Music ? "music" : n->kind == PlayedKind::Snapshot ? "snapshot" : "event";
            add(Issue::UnknownPlayed, false, kind, "", n->name + " (" + n->file + ':' + std::to_string(n->line) + ')');
        }
        for (const std::string& name : played.never) add(Issue::NeverPlayed, false, "event", name, name);
    }
    struct Wish {
        std::string event, compress;
        bool told = false;
    };
    std::map<std::string, Wish> wishes; // by file
    for (const EventDef& e : file.events) {
        if (e.compress.empty()) continue;
        forEachClip(e, [&](const ClipRef& c) {
            if (c.file.empty()) return;
            Wish& w = wishes.try_emplace(c.file, Wish{e.name, e.compress}).first->second;
            if (w.compress == e.compress || w.told) return;
            w.told = true;
            add(Issue::CompressClash, false, "event", e.name, c.name + " (" + w.event + ": " + w.compress + ", " + e.name + ": " + e.compress + ')');
        });
    }
    if (options.maxClipBytes > 0 && bytes > options.maxClipBytes)
        add(Issue::Memory, true, "", "", text("%.1f MB of %.1f MB", static_cast<double>(bytes) / 1048576.0, static_cast<double>(options.maxClipBytes) / 1048576.0));

    std::set<std::string> used;
    forEachFile(file, [&](const ClipRef& c) { used.insert(c.name); }); // a clip only a preset names is used too: without the file the preset breaks
    for (const std::string& f : options.audioFiles)
        if (!used.count(f)) add(Issue::UnusedClip, false, "clip", f);
    return out;
}

} // namespace mkaudio
