// Sounds of events with a Program: their parameters and modulators, which clips and groups play, and what becomes of them when the events change
#include "MixerImpl.h"

namespace mkaudio {
namespace {

float lengthOf(Vec3 v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

// 0 (ahead) .. 180 degrees
float angleTo(Vec3 forward, Vec3 to) {
    const float size = lengthOf(forward) * lengthOf(to);
    if (!(size > 1e-6f)) return 0.0f;
    return std::acos(std::clamp((forward.x * to.x + forward.y * to.y + forward.z * to.z) / size, -1.0f, 1.0f)) * 57.29578f;
}

// The holders a pick is in, from its own part up to the event (0)
template <class Each>
void eachHolder(const Program& p, uint32_t holder, uint32_t child, Each&& each) {
    if (const uint32_t own = p.holders[holder].children[child].holder) each(own);
    for (; holder != 0; holder = p.holders[holder].parent) each(holder);
    each(0u);
}

} // namespace

bool Mixer::Impl::loops(const Voice& v) const {
    if (events[v.event].def.loop) return true;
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
    case ParamSource::Distance: return inRange(v.spatial ? distanceOf(v.position, listener) : 0.0f);
    case ParamSource::Angle:
        return inRange(v.spatial ? angleTo(listenerForward, {v.position.x - listener.x, v.position.y - listener.y, v.position.z - listener.z}) : 0.0f);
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
    live.scales.resize(e.program->holders.size());
}

void Mixer::Impl::pickParts(Voice& v, bool keep) {
    EventInfo& e = events[v.event];
    Instance& live = *v.live;
    live.picks.clear();
    live.unmatched = false;
    std::fill(live.scales.begin(), live.scales.end(), Instance::Scale{});
    e.lastPicks.resize(e.program->holders.size(), kMissing);
    if (!keep) v.clip = 0;
    choose(v, 0, keep);
    for (size_t i = 0; i < live.motion.modulators.size(); ++i) {
        const ModulatorDef& m = e.def.modulators[i];
        if (m.kind == ModulatorKind::Lfo && m.shape == LfoShape::Random && live.motion.modulators[i].seed == 0) live.motion.modulators[i].seed = rng.next() | 1u;
    }
}

void Mixer::Impl::choose(Voice& v, uint32_t holder, bool keep) {
    EventInfo& e = events[v.event];
    const Program::Holder& h = e.program->holders[holder];
    Instance& live = *v.live;
    const auto take = [&](uint32_t child) {
        const Program::Child& c = h.children[child];
        if (holder == 0 && c.holder == 0) v.clip = c.ref;
        if (c.holder) { // random volume, then pitch, then what is inside
            const NodeDef& n = e.def.nodes[c.holder - 1];
            Instance::Scale& s = live.scales[c.holder];
            s.volume = std::max(n.volume, 0.0f) * (1.0f + (n.volumeRandom > 0.0f ? rng.range(-n.volumeRandom, n.volumeRandom) : 0.0f));
            s.pitch = std::max(n.pitch, 0.0f) * (1.0f + (n.pitchRandom > 0.0f ? rng.range(-n.pitchRandom, n.pitchRandom) : 0.0f));
            if (c.group) {
                choose(v, c.holder, false);
                return;
            }
        }
        if (c.clip == kMissing || live.picks.size() >= kMaxParts) return;
        Instance::Pick p;
        p.holder = holder;
        p.child = child;
        p.loop = e.def.loop || e.program->holders[c.holder].loop;
        p.cursor = v.from;
        live.picks.push_back(p);
    };
    const auto n = static_cast<uint32_t>(h.children.size());
    if (n == 0) return;
    uint32_t& last = holder ? e.lastPicks[holder] : e.lastClip;
    uint32_t child = 0;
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
        if (!keep) child = last < n ? (last + 1) % n : 0;
        break;
    case Container::Random:
    case Container::Shuffle: // as on the plain path: the last one isn't picked again
        if (keep || n == 1) break;
        if (h.container == Container::Random && !h.weights.empty()) {
            child = weighted(h.weights, n, last);
        } else {
            child = rng.below(n - 1);
            if (child >= last && last < n) ++child;
        }
        break;
    }
    last = child;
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
    const bool begun = v.startAt <= engineFrame(); // the attack doesn't run out during a delay
    moveModulators(m, d, program, [&](uint32_t bus) { return buses[bus]->heard; }, begun ? dt : 0.0);
    applyCurves(m, program);
    const float t = curveT(v, d);
    const float pitch = d.pitch * v.pitchScale * lerpf(d.pitchAtMin, d.pitchAtMax, t);
    const bool counts = !v.real && loops(v) && (!m.fresh || d.loop); // silent: only the position moves on, as Voice::virtualCursor does
    for (Instance::Pick& p : live.picks) {
        p.gain = p.reach = p.pitch = 1.0f;
        p.lowpass = 0.0f;
        eachHolder(program, p.holder, p.child, [&](uint32_t at) {
            const Motion::Gain& g = m.gains[at];
            const Instance::Scale& s = live.scales[at];
            p.gain *= s.volume * g.volume;
            p.reach *= s.volume * g.reach;
            p.pitch *= s.pitch * g.pitch;
            if (g.lowpass > 0.0f) p.lowpass = p.lowpass > 0.0f ? std::min(p.lowpass, g.lowpass) : g.lowpass;
        });
        // How full it is in the blends it is in
        for (uint32_t holder = p.holder, child = p.child;; child = program.holders[holder].slot, holder = program.holders[holder].parent) {
            const Program::Holder& h = program.holders[holder];
            if (h.container == Container::Blend) {
                const float weight = blendWeight(h, child, holderValue(v, h, h.min));
                p.gain *= weight;
                p.reach *= weight;
            }
            if (holder == 0) break;
        }
        if (counts) p.cursor += dt * static_cast<double>(m.fresh ? d.pitch : pitch * p.pitch);
    }
    m.fresh = false;
}

bool Mixer::Impl::filtered(const Voice& v, const Instance::Pick& p) const {
    const EventInfo& e = events[v.event];
    bool lowpass = e.def.lowpassAtMin > 0.0f || e.def.lowpassAtMax > 0.0f || (v.spatial && e.def.occlusionLowpass > 0.0f);
    eachHolder(*e.program, p.holder, p.child, [&](uint32_t at) { lowpass = lowpass || e.program->holders[at].lowpass; });
    return lowpass;
}

bool Mixer::Impl::openPart(Voice& v, PartVoice& part) {
    const EventInfo& e = events[v.event];
    const Instance::Pick& p = v.live->picks[part.pick];
    const bool lowpass = filtered(v, p);
    return openLayer(part.layer, v, e.program->holders[p.holder].children[p.child].clip, lowpass, lowpass ? cutoffOf(v, e.def, curveT(v, e.def), p.lowpass) : 0.0f, p.loop,
                     p.cursor, &part.slice);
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
        const std::vector<Instance::Scale> scales = std::move(live.scales);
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
        live.scales.assign(e.program->holders.size(), {});
        for (size_t i = 0; i < e.def.nodes.size(); ++i) { // the same random volume and pitch, times what the part has now
            const NodeDef& n = e.def.nodes[i];
            live.scales[i + 1] = {std::max(n.volume, 0.0f), std::max(n.pitch, 0.0f)};
            const uint32_t at = partNamed(was.def, n.id);
            if (at == kMissing) continue;
            const NodeDef& before = was.def.nodes[at - 1];
            if (before.volume > 0.0f) live.scales[i + 1].volume *= scales[at].volume / before.volume;
            if (before.pitch > 0.0f) live.scales[i + 1].pitch *= scales[at].pitch / before.pitch;
        }
        // The same clips, by part and file
        const auto find = [&](const Instance::Pick& p, uint32_t& holder, uint32_t& child) {
            holder = p.holder ? partNamed(e.def, was.def.nodes[p.holder - 1].id) : 0;
            if (holder == kMissing) return false;
            for (uint32_t at = holder; at != 0; at = e.program->holders[at].parent)
                if (!e.program->holders[at].placed) return false;
            const Program::Child& c = was.program->holders[p.holder].children[p.child];
            const Program::Holder& h = e.program->holders[holder];
            bool found = false;
            for (uint32_t i = 0; i < h.children.size(); ++i) {
                const Program::Child& now = h.children[i];
                const bool same = c.holder ? now.holder && e.def.nodes[now.holder - 1].id == was.def.nodes[c.holder - 1].id && !now.group && now.clip != kMissing
                                           : !now.holder && now.clip == c.clip;
                if (!same || (found && now.ref != c.ref)) continue; // the same file twice: the one at its place
                child = i;
                found = true;
            }
            return found;
        };
        std::vector<Instance::Pick> picks;
        std::vector<uint32_t> moved(live.picks.size(), kMissing);
        for (size_t i = 0; i < live.picks.size(); ++i) {
            Instance::Pick p = live.picks[i];
            if (!find(live.picks[i], p.holder, p.child)) continue;
            p.loop = e.def.loop || e.program->holders[e.program->holders[p.holder].children[p.child].holder].loop;
            moved[i] = static_cast<uint32_t>(picks.size());
            picks.push_back(p);
        }
        if (!picks.empty() || live.picks.empty()) {
            if (v.real) keepPlace(v);
            for (size_t i = 0; i < live.picks.size(); ++i)
                if (moved[i] != kMissing) picks[moved[i]].cursor = live.picks[i].cursor;
            live.picks = std::move(picks);
            std::vector<PartVoice*> again;
            for (size_t i = 0; i < live.mixed;) {
                PartVoice& part = *live.parts[i];
                part.pick = moved[part.pick];
                const bool gone = part.pick == kMissing;
                if (!gone && filtered(v, live.picks[part.pick]) == part.layer.lpf_) {
                    ma_sound_set_looping(&part.layer.sound, live.picks[part.pick].loop);
                    ++i;
                    continue;
                }
                closeLayer(part.layer);
                closeSlice(part.slice);
                if (!gone && openPart(v, part)) { // with a lowpass now, or without
                    again.push_back(&part);
                    ++i;
                    continue;
                }
                std::swap(live.parts[i], live.parts[--live.mixed]);
            }
            if (again.empty()) return;
            apply(v);
            for (PartVoice* part : again) {
                if (v.startAt > engineFrame()) ma_sound_set_start_time_in_pcm_frames(&part->layer.sound, v.startAt);
                if (!v.paused) ma_sound_start(&part->layer.sound);
            }
            return;
        }
        // None of its clips is left: it goes on with what a new play would pick
        if (v.real) keepPlace(v);
        live.motion.fresh = true;
    }
    // From one path to the other, at the same place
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
    if (v.waiting) v.live->picks.clear(); // it picks when its next clip starts; the old picks are of the old event
    else pickParts(v, true);
}

const ClipRef& Mixer::Impl::clipRef(const EventDef& d, const Program& p, const Instance::Pick& pick) const {
    const Program::Child& c = p.holders[pick.holder].children[pick.child];
    if (c.holder) return d.nodes[c.holder - 1].clip;
    return pick.holder ? d.nodes[pick.holder - 1].clips[c.ref] : d.clips[c.ref];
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
    const auto add = [&](const Layer& l, std::string node, const std::string& clip) {
        ma_uint64 cursor = 0, length = 0;
        ma_sound_get_cursor_in_pcm_frames(&l.sound, &cursor);
        ma_sound_get_length_in_pcm_frames(&l.sound, &length);
        out.push_back({std::move(node), clip, {}, 0.0, static_cast<double>(cursor) / rate, static_cast<double>(length) / rate});
    };
    if (v.live) {
        for (size_t i = 0; i < v.live->mixed; ++i) {
            const PartVoice& part = *v.live->parts[i];
            const Instance::Pick& p = v.live->picks[part.pick];
            const uint32_t own = e.program->holders[p.holder].children[p.child].holder, node = own ? own : p.holder;
            add(part.layer, node ? e.def.nodes[node - 1].id : std::string(), clipRef(e.def, *e.program, p).name);
        }
        return;
    }
    uint32_t layer = 0;
    const auto count = static_cast<uint32_t>(std::min(e.clips.size(), e.def.clips.size()));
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
