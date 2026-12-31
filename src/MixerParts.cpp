// Sounds of events with a Program: their parameters and modulators, which clips and groups play, and what becomes of them when the events change.
// When they play is in Timeline.cpp
#include "MixerImpl.h"
#include "mkaudio/Events.h"
#include "SynthDefs.h"

namespace mkaudio {
namespace {

// The holders a pick is in, from its own part up to the event (0)
template <class Each>
void eachHolder(const Program& p, uint32_t holder, uint32_t child, Each&& each) {
    if (const uint32_t own = p.holders[holder].children[child].holder) each(own);
    for (; holder != 0; holder = p.holders[holder].parent) each(holder);
    each(0u);
}

} // namespace

bool Mixer::Impl::loops(const Voice& v) const {
    const EventDef& d = events[v.event].def;
    if (d.loop) return true;
    if (v.live && v.live->timeline && v.live->timeline->bodyLater) // nobody knows yet: it may
        return std::any_of(d.nodes.begin(), d.nodes.end(), [](const NodeDef& n) { return n.loop && n.part == Part::Body; });
    return v.live && std::any_of(v.live->picks.begin(), v.live->picks.end(), [](const Instance::Pick& p) { return p.loop; });
}

float Mixer::Impl::paramTarget(const Voice& v, const ParamDef& p) const {
    const auto inRange = [&](float value) { return std::clamp(value, std::min(p.min, p.max), std::max(p.min, p.max)); };
    const auto given = [&](const std::vector<GivenParam>& params, float& out) {
        for (const GivenParam& g : params) {
            if (g.name != p.name) continue;
            out = g.value;
            return (g.state.empty() || stateValue(p, g.state, out)) && std::isfinite(out);
        }
        return false;
    };
    float value = 0.0f;
    if (given(v.params, value)) return inRange(value);
    switch (p.source) {
    case ParamSource::Game: break;
    case ParamSource::Distance: return inRange(v.spatial ? heardDistance(v) : 0.0f);
    case ParamSource::Angle: {
        const Vec3 at = placeOf(v);
        const Head& h = heads[v.head];
        return inRange(v.spatial ? angleTo(h.forward, {at.x - h.position.x, at.y - h.position.y, at.z - h.position.z}) : 0.0f);
    }
    case ParamSource::Speed: return inRange(v.spatial ? lengthOf(v.velocity) : 0.0f);
    }
    if (given(globals, value)) return inRange(value);
    return inRange(p.hasInitial ? p.initial : p.min);
}

float Mixer::Impl::holderValue(const Voice& v, const Program::Holder& h, float fallback) const {
    return h.param.empty() ? fallback : param(v, h.param, fallback);
}

void Mixer::Impl::begin(Voice& v) {
    const EventInfo& e = events[v.event];
    v.live = std::make_unique<Instance>();
    Instance& live = *v.live;
    live.motion.params.reserve(e.def.params.size());
    for (const ParamDef& p : e.def.params) live.motion.params.push_back(paramTarget(v, p));
    live.motion.modulators.resize(e.def.modulators.size());
    live.motion.gains.resize(e.program->holders.size());
}

void Mixer::Impl::pickParts(Voice& v, bool keep) {
    EventInfo& e = events[v.event];
    Instance& live = *v.live;
    live.picks.clear();
    live.timeline.reset();
    live.nested.clear();
    live.unmatched = live.missed = live.missing = false;
    e.groups.resize(e.program->holders.size());
    if (!keep) v.clip = 0;
    if (e.program->timeline) {
        live.timeline = std::make_unique<Timeline>();
        pickRound(v, 0, keep);
    } else {
        Path path;
        path.keep = keep;
        choose(v, 0, path);
    }
    if (!keep) scatter(v);
    for (size_t i = 0; i < live.motion.modulators.size(); ++i) {
        const ModulatorDef& m = e.def.modulators[i];
        if (m.kind == ModulatorKind::Lfo && (m.shape == LfoShape::Random || m.shape == LfoShape::Noise) && live.motion.modulators[i].seed == 0) live.motion.modulators[i].seed = rng.next() | 1u;
    }
}

void Mixer::Impl::choose(Voice& v, uint32_t holder, const Path& path) {
    EventInfo& e = events[v.event];
    const Program& program = *e.program;
    const Program::Holder& h = program.holders[holder];
    Instance& live = *v.live;
    const auto take = [&](uint32_t child) {
        const Program::Child& c = h.children[child];
        if (holder == 0 && c.holder == 0 && path.round == 0) v.clip = c.ref;
        Path inside = path;
        inside.keep = false;
        if (c.holder) { // its chance, random volume, then pitch, then what is inside
            const NodeDef& n = e.def.nodes[c.holder - 1];
            if (!lucky(n.chance)) {
                live.unmatched = live.missed = true;
                return;
            }
            inside.volume *= 1.0f + (n.volumeRandom > 0.0f ? rng.range(-n.volumeRandom, n.volumeRandom) : 0.0f);
            inside.pitch *= 1.0f + (n.pitchRandom > 0.0f ? rng.range(-n.pitchRandom, n.pitchRandom) : 0.0f);
            inside.at += program.holders[c.holder].at;
            if (n.kind == NodeKind::Track) inside.track = c.holder;
            if (c.group) {
                choose(v, c.holder, inside);
                return;
            }
        }
        if (c.event) {
            if (path.round == 0 && inside.at >= path.from && (path.until <= 0.0 || inside.at < path.until) && live.nested.size() < kMaxParts)
                live.nested.push_back({c.event->name.substr(kEventClip.size()), inside.at, inside.volume, inside.pitch});
            return;
        }
        // The game's clip takes the place of the part called "slot", or without one of every clip that plays
        const bool given = v.given != kMissing && !c.synth && (partNamed(e.def, "slot") == kMissing || (c.holder && e.def.nodes[c.holder - 1].id == "slot"));
        if (c.clip == kMissing && !c.synth && !given) {
            live.missing = true;
            return;
        }
        const bool loop = path.part == Part::Body && ((e.def.loop && !program.rounds) || program.holders[c.holder].loop); // start and end parts have an end
        // What began before the point a timeline comes back to: a loop is there again, as far as it had come; a clip that plays once isn't
        const double into = loop ? std::max(path.from - inside.at, 0.0) : 0.0;
        inside.at += into;
        if (inside.at < path.from || (path.until > 0.0 && inside.at >= path.until) || live.picks.size() >= (program.timeline ? kMaxPicks : kMaxParts)) return;
        Instance::Pick p;
        p.holder = holder;
        p.child = child;
        if (given) p.given = v.given;
        p.loop = loop;
        p.into = into;
        p.again = into > 0.0;
        p.cursor = program.timeline ? into : v.from;
        p.volumeRandom = inside.volume;
        p.pitchRandom = inside.pitch;
        p.part = path.part;
        p.track = inside.track;
        p.round = path.round;
        p.at = inside.at;
        if (c.synth) p.seed = c.synth->seed ? c.synth->seed : rng.next() | 1u;
        live.picks.push_back(p);
    };
    const auto n = static_cast<uint32_t>(h.children.size());
    if (n == 0) return;
    History& history = holder ? e.groups[holder] : e.history;
    uint32_t child = 0;
    bool keep = path.keep;
    if (keep)
        for (uint32_t i = 0; i < n; ++i)
            if (h.children[i].holder == 0 && h.children[i].ref == v.clip) child = i;
    keep = keep && h.children[child].holder == 0 && h.children[child].ref == v.clip;
    switch (h.container) {
    case Container::Blend:
    case Container::Layer:
        for (uint32_t i = 0; i < n; ++i) take(i);
        return;
    case Container::Switch:
        child = switchChild(h, holderValue(v, h, 0.0f));
        if (child == kMissing) {
            live.unmatched = true;
            return;
        }
        break;
    case Container::Sequence:
        if (!keep) child = history.last < n ? (history.last + 1) % n : 0;
        break;
    case Container::Random:
    case Container::Shuffle:
        if (!keep && n > 1) child = next(h.container, h.avoid, h.weights, n, history);
        break;
    }
    history.last = child;
    take(child);
}

void Mixer::Impl::advance(Voice& v, double dt) {
    const EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    const Program& program = *e.program;
    Instance& live = *v.live;
    Motion& m = live.motion;
    for (size_t i = 0; i < d.params.size(); ++i) {
        const float to = paramTarget(v, d.params[i]), step = d.params[i].speed * static_cast<float>(dt);
        m.params[i] = m.fresh || !(d.params[i].speed > 0.0f) ? to : m.params[i] + std::clamp(to - m.params[i], -step, step);
    }
    if (live.timeline) count(v, static_cast<int64_t>(engineFrame())); // at the speeds until now
    const bool begun = v.startAt <= engineFrame(); // the attack doesn't run out during a delay
    moveModulators(m, d, program, [&](uint32_t bus) { return buses[bus]->heard; }, begun ? dt : 0.0);
    applyCurves(m, program);
    weigh(v);
    if (live.timeline) {
        runTimeline(v);
    } else if (!v.real && loops(v) && (!m.fresh || d.loop)) { // silent: only the position moves on, as Voice::virtualCursor does
        const float pitch = pitchOf(v, d);
        for (Instance::Pick& p : live.picks) p.cursor += dt * static_cast<double>(m.fresh ? d.pitch : pitch * p.pitch);
    }
    m.fresh = false;
}

void Mixer::Impl::weigh(Voice& v) {
    const EventDef& d = events[v.event].def;
    const Program& program = *events[v.event].program;
    Instance& live = *v.live;
    const Motion& m = live.motion;
    const auto nodes = static_cast<uint32_t>(d.nodes.size());
    for (Instance::Pick& p : live.picks) {
        p.gain = p.reach = p.volumeRandom;
        if (p.part != Part::End) p.gain *= m.life;
        p.inner = p.gain;
        p.pitch = p.pitchRandom;
        p.lowpass = 0.0f;
        eachHolder(program, p.holder, p.child, [&](uint32_t at) {
            const Motion::Gain& g = m.gains[at];
            if (at > 0 && at <= nodes) {
                const NodeDef& n = d.nodes[at - 1];
                p.gain *= std::max(n.volume, 0.0f);
                p.inner *= std::max(n.volume, 0.0f);
                p.reach *= std::max(n.volume, 0.0f);
                p.pitch *= std::max(n.pitch, 0.0f);
            }
            p.gain *= g.volume;
            if (at != 0) p.inner *= g.volume;
            p.reach *= g.reach;
            p.pitch *= g.pitch;
            if (g.lowpass > 0.0f) p.lowpass = p.lowpass > 0.0f ? std::min(p.lowpass, g.lowpass) : g.lowpass;
        });
        // How full it is in the blends it is in
        for (uint32_t holder = p.holder, child = p.child;; child = program.holders[holder].slot, holder = program.holders[holder].parent) {
            const Program::Holder& h = program.holders[holder];
            if (h.container == Container::Blend) {
                const float weight = blendWeight(h, child, holderValue(v, h, h.min));
                p.gain *= weight;
                p.inner *= weight;
                p.reach *= weight;
            }
            if (holder == 0 || holder > nodes) break; // beside the event's own container
        }
    }
}

bool Mixer::Impl::filtered(const Voice& v, const Instance::Pick& p) const {
    const EventInfo& e = events[v.event];
    bool lowpass = e.def.lowpassAtMin > 0.0f || e.def.lowpassAtMax > 0.0f || (v.spatial && e.def.occlusionLowpass > 0.0f) || v.filter;
    eachHolder(*e.program, p.holder, p.child, [&](uint32_t at) { lowpass = lowpass || e.program->holders[at].lowpass; });
    return lowpass;
}

bool Mixer::Impl::openPart(Voice& v, PartVoice& part) {
    const EventInfo& e = events[v.event];
    Instance::Pick& p = v.live->picks[part.pick];
    const bool lowpass = filtered(v, p);
    part.cut = cutOf(e.def, *e.program, p);
    return openLayer(part.layer, v, pickClip(e, p), lowpass, lowpass ? cutoffOf(v, e.def, curveT(v, e.def), p.lowpass) : 0.0f, p.loop,
                     v.live->timeline ? p.cursor + 1e-6 : p.cursor, &part, p.again); // counted in whole frames, which must not fall just under
}

ClipCut Mixer::Impl::cutOf(const EventDef& d, const Program& p, const Instance::Pick& pick) const {
    const uint32_t own = p.holders[pick.holder].children[pick.child].holder;
    if (own == 0) return {};
    const NodeDef& n = d.nodes[own - 1];
    const auto seconds = [](float value) { return static_cast<double>(std::max(value, 0.0f)); };
    ClipCut cut{seconds(n.from), seconds(n.to), seconds(n.fadeIn), seconds(n.fadeOut)};
    if (pick.loop && !d.stream) {
        cut.loopFrom = seconds(n.loopFrom);
        cut.loopTo = seconds(n.loopTo);
    }
    return cut;
}

void Mixer::Impl::turn(const EventInfo& e, Instance::Pick& p) {
    if (!p.loop) return;
    const uint32_t clip = pickClip(e, p);
    if (clip == kMissing && !e.program->holders[p.holder].children[p.child].synth) return;
    const double rate = ma_engine_get_sample_rate(&engine);
    ClipCut cut = cutOf(e.def, *e.program, p);
    if (clip == kMissing || !clips[clip]->decoded) cut.loopFrom = cut.loopTo = 0.0;
    const LoopRegion loop = loopRegion(cut, static_cast<uint64_t>(std::llround(playedOf(e, p) * rate)), rate);
    const double from = static_cast<double>(loop.from) / rate, to = static_cast<double>(loop.to) / rate;
    if (to <= from || p.cursor < to) return;
    p.cursor = from + std::fmod(p.cursor - from, to - from);
    p.again = true;
}

float Mixer::Impl::synthValueOf(const Voice& v, const Instance::Pick& p, const SynthDef& synth, uint32_t key) const {
    const Program& program = *events[v.event].program;
    const std::vector<float>& turned = v.live->motion.synths;
    const size_t at = size_t{program.holders[p.holder].children[p.child].holder - 1} * kSynthValues + key;
    return at < turned.size() && turned[at] == turned[at] ? turned[at] : synth.values[key];
}

void Mixer::Impl::openParts(Voice& v) {
    Instance& live = *v.live;
    live.mixed = 0;
    for (uint32_t i = 0; i < live.picks.size(); ++i) {
        if (live.parts.size() == live.mixed) live.parts.push_back(std::make_unique<PartVoice>());
        PartVoice& part = *live.parts[live.mixed];
        part.pick = i;
        if (openPart(v, part)) ++live.mixed;
    }
}

void Mixer::Impl::rebind(Voice& v, const EventInfo& was) {
    const EventInfo& e = events[v.event];
    if (v.pending || (!v.live && !e.program)) return;
    if (v.live && e.program) {
        // What moves goes on where it was, by name
        Instance& live = *v.live;
        const Motion old = std::move(live.motion);
        live.motion = {};
        live.motion.released = old.released;
        live.motion.fresh = old.fresh;
        for (const ParamDef& p : e.def.params) {
            const uint32_t i = paramNamed(was.def, p.name);
            live.motion.params.push_back(i != kMissing ? old.params[i] : paramTarget(v, p));
        }
        for (const ModulatorDef& def : e.def.modulators) {
            Motion::Modulator now;
            for (size_t i = 0; i < was.def.modulators.size(); ++i)
                if (was.def.modulators[i].name == def.name && was.def.modulators[i].kind == def.kind) {
                    now = old.modulators[i];
                    break;
                }
            if (now.seed == 0 && def.shape == LfoShape::Random) now.seed = rng.next() | 1u;
            live.motion.modulators.push_back(now);
        }
        live.motion.gains.resize(e.program->holders.size());
        if (e.program->synths) applyCurves(live.motion, *e.program); // they go on at the values of their curves
        // The same clips, by part and file
        const auto find = [&](const Instance::Pick& p, uint32_t& holder, uint32_t& child) {
            if (p.holder > was.def.nodes.size()) holder = p.holder == was.program->starts ? e.program->starts : e.program->ends;
            else holder = p.holder ? partNamed(e.def, was.def.nodes[p.holder - 1].id) : 0;
            if (holder == kMissing) return false;
            for (uint32_t at = holder; at != 0; at = e.program->holders[at].parent)
                if (!e.program->holders[at].placed) return false;
            const Program::Child& c = was.program->holders[p.holder].children[p.child];
            const Program::Holder& h = e.program->holders[holder];
            bool found = false;
            for (uint32_t i = 0; i < h.children.size(); ++i) {
                const Program::Child& now = h.children[i];
                const bool same = c.holder ? now.holder && e.def.nodes[now.holder - 1].id == was.def.nodes[c.holder - 1].id && !now.group && (now.synth ? c.synth != nullptr : !c.synth && now.clip != kMissing)
                                           : !now.holder && !now.event && now.clip == c.clip;
                if (!same || (found && now.ref != c.ref)) continue; // the same file twice: the one at its place
                child = i;
                found = true;
            }
            return found;
        };
        const bool clock = live.timeline != nullptr, same = clock ? e.program->timeline : !e.program->timeline || v.waiting;
        if (clock) count(v, static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame())); // resumeTimeline moves it on
        std::vector<Instance::Pick> picks;
        std::vector<uint32_t> moved(live.picks.size(), kMissing);
        std::vector<bool> other; // by new pick: a sound without a file that has to begin again
        for (size_t i = 0; same && i < live.picks.size(); ++i) {
            Instance::Pick p = live.picks[i];
            if (!find(live.picks[i], p.holder, p.child)) continue;
            p.loop = p.part == Part::Body && ((e.def.loop && !e.program->rounds) || e.program->holders[e.program->holders[p.holder].children[p.child].holder].loop);
            if (p.track) p.track = partNamed(e.def, was.def.nodes[p.track - 1].id);
            if (p.track == kMissing) p.track = 0;
            const SynthDef* const synth = e.program->holders[p.holder].children[p.child].synth;
            other.push_back(false);
            if (const SynthDef* const old = was.program->holders[live.picks[i].holder].children[live.picks[i].child].synth; synth && old) {
                if (synth->seed != old->seed) p.seed = synth->seed ? synth->seed : rng.next() | 1u;
                bool changed = synth->kind != old->kind || synth->seed != old->seed || (p.loop != live.picks[i].loop && synthEndless(synth->kind));
                const std::span<const SynthKey> keys = synthKeys(synth->kind);
                for (size_t k = 0; k < keys.size() && !changed; ++k) changed = !keys[k].curve && synth->values[k] != old->values[k]; // the others move there
                other.back() = changed;
            }
            moved[i] = static_cast<uint32_t>(picks.size());
            picks.push_back(p);
        }
        if (same && (!picks.empty() || live.picks.empty())) {
            if (v.real && !clock) keepPlace(v);
            for (size_t i = 0; i < live.picks.size(); ++i)
                if (moved[i] != kMissing) {
                    if (!(cutOf(was.def, *was.program, live.picks[i]) == cutOf(e.def, *e.program, picks[moved[i]]))) turn(was, live.picks[i]);
                    picks[moved[i]].cursor = live.picks[i].cursor;
                    picks[moved[i]].again = live.picks[i].again;
                }
            live.picks = std::move(picks);
            if (clock) keepTimeline(v);
            std::vector<PartVoice*> again;
            for (size_t i = 0; i < live.mixed;) {
                PartVoice& part = *live.parts[i];
                part.pick = moved[part.pick];
                const bool gone = part.pick == kMissing;
                if (!gone && !other[part.pick] && filtered(v, live.picks[part.pick]) == part.layer.lpf_ && cutOf(e.def, *e.program, live.picks[part.pick]) == part.cut) {
                    ma_sound_set_looping(&part.layer.sound, live.picks[part.pick].loop);
                    ++i;
                    continue;
                }
                closeLayer(part.layer);
                closeSlice(part.slice);
                if (!gone && openPart(v, part)) { // with a lowpass now, or without, or cut elsewhere
                    again.push_back(&part);
                    ++i;
                    continue;
                }
                if (!gone) live.picks[part.pick].open = false;
                std::swap(live.parts[i], live.parts[--live.mixed]);
            }
            if (clock) {
                apply(v);
                for (size_t i = 0; i < live.mixed; ++i) schedule(v, *live.parts[i]);
                for (PartVoice* part : again)
                    if (!v.paused) ma_sound_start(&part->layer.sound);
                return;
            }
            if (again.empty()) return;
            apply(v);
            for (PartVoice* part : again) {
                if (v.startAt > engineFrame()) ma_sound_set_start_time_in_pcm_frames(&part->layer.sound, v.startAt);
                if (!v.paused) ma_sound_start(&part->layer.sound);
            }
            return;
        }
        // None of its clips is left, or it has a timeline now, or none any more: it goes on with what a new play would pick
        if (v.real && !clock) keepPlace(v);
        live.motion.fresh = true;
    }
    // From one path to the other, at the same place
    if (v.live && v.live->timeline) {
        if (v.live->timeline->ending) { // there is nothing to go on with
            endVoice(v, EndReason::Stopped, false);
            return;
        }
        // The head, but with the event it was: a loop counts what it has been through
        v.virtualCursor = was.program && v.live->timeline->placed ? headSeconds(*v.live->timeline, was.def.loop, static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame())) : v.from;
    }
    if (v.real && !v.live) keepPlace(v);
    unrealize(v);
    v.from = v.virtualCursor;
    if (!e.program) {
        v.live.reset();
        v.layerCount = 0;
        return;
    }
    if (!v.live) begin(v);
    if (v.fading) releaseModulators(v.live->motion);
    if (v.waiting) {
        v.live->picks.clear();
        v.live->timeline.reset();
    } // it picks when its next clip starts; the old picks are of the old event
    else pickParts(v, true);
}

std::string Mixer::Impl::clipName(const EventDef& d, const Program& p, const Instance::Pick& pick) const {
    if (pick.given != kMissing) return clips[pick.given]->file;
    const Program::Child& c = p.holders[pick.holder].children[pick.child];
    if (c.synth) return "synth:" + d.nodes[c.holder - 1].id;
    if (c.holder) return d.nodes[c.holder - 1].clip.name;
    return pick.holder ? d.nodes[pick.holder - 1].clips[c.ref].name : d.clips[c.ref].name;
}

std::string Mixer::Impl::clipName(const Voice& v) const {
    if (!v.live && v.given != kMissing) return clips[v.given]->file;
    if (v.pending || v.waiting) return {};
    const EventInfo& e = events[v.event];
    if (v.live) {
        if (v.live->picks.empty()) return {};
        const Instance::Pick* pick = &v.live->picks.front();
        for (const Instance::Pick& p : v.live->picks) // of a timeline what began last
            if (v.live->timeline && !p.done && p.start <= static_cast<int64_t>(engineFrame()) && (pick->done || p.start >= pick->start)) pick = &p;
        return clipName(e.def, *e.program, *pick);
    }
    if (e.def.clips.empty()) return {};
    return e.def.clips[together(e.def.container) ? 0 : v.clip % e.def.clips.size()].name;
}

void Mixer::Impl::values(const Voice& v, std::vector<ValueInfo>& out) const {
    if (v.pending) return;
    const EventDef& d = events[v.event].def;
    if (!d.param.empty() && paramNamed(d, d.param) == kMissing)
        out.push_back({d.param, std::clamp(param(v, d.param, d.paramMin), std::min(d.paramMin, d.paramMax), std::max(d.paramMin, d.paramMax)), ValueKind::Parameter});
    if (!v.live) return;
    for (size_t i = 0; i < d.params.size(); ++i) out.push_back({d.params[i].name, v.live->motion.params[i], ValueKind::Parameter});
    for (size_t i = 0; i < d.modulators.size(); ++i) out.push_back({d.modulators[i].name, v.live->motion.modulators[i].value, ValueKind::Modulator});
}

void Mixer::Impl::parts(const Voice& v, std::vector<PartInfo>& out) const {
    if (!v.real) return;
    const EventInfo& e = events[v.event];
    const double rate = ma_engine_get_sample_rate(&engine);
    const auto add = [&](const Layer& l, std::string node, const std::string& clip, uint64_t from = 0, uint64_t whole = 0) {
        ma_uint64 cursor = 0, length = 0;
        ma_sound_get_cursor_in_pcm_frames(&l.sound, &cursor);
        ma_sound_get_length_in_pcm_frames(&l.sound, &length);
        PartInfo info;
        info.node = std::move(node);
        info.clip = clip;
        info.seconds = static_cast<double>(from + cursor) / rate;
        info.length = static_cast<double>(whole ? whole : length) / rate;
        out.push_back(std::move(info));
    };
    if (v.live) {
        for (size_t i = 0; i < v.live->mixed; ++i) {
            const PartVoice& part = *v.live->parts[i];
            const Instance::Pick& p = v.live->picks[part.pick];
            const uint32_t own = e.program->holders[p.holder].children[p.child].holder, node = own ? own : p.holder;
            add(part.layer, node ? e.def.nodes[node - 1].id : std::string(), clipName(e.def, *e.program, p), part.slice.from, part.slice.whole);
            if (!v.live->timeline) continue;
            PartInfo& info = out.back();
            if (p.track) info.track = e.def.nodes[p.track - 1].id;
            if (p.part == Part::Body) info.start = p.at;
            info.part = p.part;
            info.waiting = p.start > static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame());
        }
        return;
    }
    uint32_t layer = 0;
    const auto count = v.given != kMissing ? 0u : static_cast<uint32_t>(std::min(e.clips.size(), e.def.clips.size()));
    if (v.given != kMissing && v.layerCount > 0) add(v.layers[0], {}, clips[v.given]->file);
    for (uint32_t i = 0; i < count && layer < v.layerCount; ++i) {
        const bool plays = together(e.def.container) ? e.clips[i] != kMissing : i == v.clip % count;
        if (plays) add(v.layers[layer++], {}, e.def.clips[i].name);
    }
}

void Mixer::Impl::listenToBuses() {
    for (auto& b : buses) {
        if (!b->fx.followed.load(std::memory_order_relaxed)) continue;
        const float level = b->fx.loudest.exchange(-1.0f, std::memory_order_relaxed);
        if (level >= 0.0f) b->heard = level; // otherwise nothing was mixed since the last update
    }
}

void Mixer::Impl::followBuses() {
    std::vector<bool> followed(buses.size(), false);
    for (const EventInfo& e : events)
        if (e.program)
            for (const uint32_t bus : e.program->buses)
                if (bus != kMissing) followed[bus] = true;
    for (size_t i = 0; i < buses.size(); ++i) {
        Bus& b = *buses[i];
        if (b.fx.followed.load(std::memory_order_relaxed) == followed[i]) continue;
        b.heard = 0.0f;
        b.fx.loudest.store(-1.0f, std::memory_order_relaxed);
        b.fx.followed.store(followed[i], std::memory_order_relaxed);
    }
}

} // namespace mkaudio
