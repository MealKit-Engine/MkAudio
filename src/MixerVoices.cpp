// Playing sounds: requests, picking clips, starting, parameters, which voices are mixed
#include "MixerImpl.h"

namespace mkaudio {

// Speed of something that moved from `last` to `position`, eased over 50 ms
void follow(Vec3& velocity, Vec3& last, Vec3 position, double dt) {
    if (dt <= 0.0) return;
    const float t = static_cast<float>(dt), k = std::min(t / 0.05f, 1.0f);
    Vec3 v{(position.x - last.x) / t, (position.y - last.y) / t, (position.z - last.z) / t};
    if (v.x * v.x + v.y * v.y + v.z * v.z > kTeleport * kTeleport) v = velocity = {};
    velocity = {lerpf(velocity.x, v.x, k), lerpf(velocity.y, v.y, k), lerpf(velocity.z, v.z, k)};
    last = position;
}

float Mixer::Impl::param(const Voice& v, const std::string& name, float fallback) const {
    const EventDef& d = events[v.event].def;
    for (size_t i = 0; i < d.params.size(); ++i) // a parameter of the event itself: its value moves with the sound
        if (d.params[i].name == name) return v.live ? v.live->motion.params[i] : paramTarget(v, d.params[i]);
    for (const std::vector<GivenParam>* given : {&v.params, &globals})
        for (const GivenParam& p : *given)
            if (p.name == name && p.state.empty()) return p.value;
    return fallback;
}

float Mixer::Impl::curveT(const Voice& v, const EventDef& d) const {
    if (d.param.empty()) return 0.0f;
    const float p = param(v, d.param, d.paramMin);
    const float range = d.paramMax - d.paramMin;
    return range != 0.0f ? std::clamp((p - d.paramMin) / range, 0.0f, 1.0f) : 0.0f;
}

float Mixer::Impl::cutoffOf(const Voice& v, const EventDef& d, float t, float curves) const {
    float c = (d.lowpassAtMin > 0.0f || d.lowpassAtMax > 0.0f) ? lerpf(d.lowpassAtMin, d.lowpassAtMax, t) : 0.0f;
    if (curves > 0.0f) c = c > 0.0f ? std::min(c, curves) : curves;
    if (const float o = v.detour.on ? v.detour.lowpass : wallCutoff(v, d); o > 0.0f) c = c > 0.0f ? std::min(c, o) : o;
    if (v.placeLowpass > 0.0f) c = c > 0.0f ? std::min(c, v.placeLowpass) : v.placeLowpass;
    const float top = static_cast<float>(ma_engine_get_sample_rate(&engine)) * 0.45f;
    return c <= 0.0f ? top : std::clamp(c, 20.0f, top);
}

void Mixer::Impl::unrealize(Voice& v) {
    eachLayer(v, [&](Layer& l) { closeLayer(l); });
    if (v.live) {
        for (size_t i = 0; i < v.live->mixed; ++i) closeSlice(v.live->parts[i]->slice);
        v.live->mixed = 0;
        for (Instance::Pick& p : v.live->picks) p.open = false;
    }
    if (v.wire) dropWire(std::move(v.wire));
    v.real = false;
}

void Mixer::Impl::closeLayer(Layer& l) {
    if (l.sound_) ma_sound_uninit(&l.sound);
    if (l.measured) closeSlice(*l.measured);
    l.measured.reset();
    if (l.lpf_) closeLowpass(l.lpf);
    l.around.reset();
    l.ears.reset();
    l.focus = 1.0f;
    l.leaves = false;
    l.sound_ = l.lpf_ = false;
}

void Mixer::Impl::release(Voice& v) {
    unrealize(v);
    v.live.reset();
    v.used = false;
    v.params.clear();
    ++v.generation;
}

void Mixer::Impl::place(Layer& l, double seconds, bool loop) {
    ma_uint64 length = 0;
    ma_sound_get_length_in_pcm_frames(&l.sound, &length);
    if (length == 0) return;
    const auto at = static_cast<ma_uint64>(std::max(seconds, 0.0) * ma_engine_get_sample_rate(&engine));
    ma_sound_seek_to_pcm_frame(&l.sound, loop ? at % length : std::min(at, length));
}

void Mixer::Impl::pause(Voice& v, bool on) {
    if (v.paused == on) return;
    const uint64_t frame = engineFrame();
    if (on && (noticeMask & kVoiceNotices) != 0) watch(v, frame);
    v.paused = on;
    if (on) v.pausedAt = frame;
    else v.marks.frame += frame - v.pausedAt;
    if (!on && v.startAt > v.pausedAt) v.startAt += frame - v.pausedAt; // the rest of its delay
    if (!on && v.live && v.live->timeline) resumeTimeline(v, static_cast<int64_t>(frame - v.pausedAt));
    if (!v.real) return;
    eachLayer(v, [&](Layer& l) {
        ma_sound& s = l.sound;
        if (on) {
            ma_sound_stop(&s);
            return;
        }
        if (v.startAt > frame && !(v.live && v.live->timeline)) ma_sound_set_start_time_in_pcm_frames(&s, v.startAt);
        if (!ma_sound_at_end(&s)) ma_sound_start(&s); // starting an ended layer would play it again
    });
}

void Mixer::Impl::seek(Voice& v, double seconds) {
    v.from = v.virtualCursor = std::max(seconds, 0.0);
    if (v.live && v.live->timeline) {
        seekTimeline(v, v.from);
        return;
    }
    if (v.live) {
        for (Instance::Pick& p : v.live->picks) p.cursor = v.from;
        for (size_t i = 0; i < v.live->mixed; ++i) {
            PartVoice& part = *v.live->parts[i];
            const double rate = ma_engine_get_sample_rate(&engine);
            const bool region = part.slice.loop.within(part.slice.length);
            place(part.layer, region ? (static_cast<double>(part.slice.loop.turned(static_cast<uint64_t>(v.from * rate))) + 0.5) / rate : v.from,
                  v.live->picks[part.pick].loop);
        }
        return;
    }
    if (!v.real) return;
    for (uint32_t i = 0; i < v.layerCount; ++i) place(v.layers[i], v.from, events[v.event].def.loop);
}

Playhead Mixer::Impl::playhead(const Voice& v) const {
    if (v.live && v.live->timeline) return timelineHead(v);
    Playhead p;
    p.valid = true;
    p.clip = together(events[v.event].def.container) ? 0 : v.clip;
    p.paused = v.paused;
    p.waiting = v.waiting || v.startAt > (v.paused ? v.pausedAt : engineFrame());
    p.seconds = loops(v) ? v.virtualCursor : v.from;
    if (!v.real) return p;
    const double rate = ma_engine_get_sample_rate(&engine);
    ma_uint64 cursor = 0, length = 0;
    // The longest layer of a blend
    bool first = true;
    eachLayer(v, [&](const Layer& l) {
        ma_uint64 c = 0, n = 0;
        ma_sound_get_cursor_in_pcm_frames(&l.sound, &c);
        ma_sound_get_length_in_pcm_frames(&l.sound, &n);
        if (!std::exchange(first, false) && n <= length) return;
        cursor = c;
        length = n;
    });
    p.seconds = static_cast<double>(cursor) / rate;
    p.length = static_cast<double>(length) / rate;
    return p;
}

bool Mixer::Impl::openLayer(Layer& l, const Voice& v, uint32_t clip, bool lowpass, float cutoff, bool loop, double cursor, PartVoice* part, bool again) {
    const EventInfo& e = events[v.event];
    const Instance::Pick* const pick = part ? &v.live->picks[part->pick] : nullptr;
    const SynthDef* const synth = pick ? e.program->holders[pick->holder].children[pick->child].synth : nullptr;
    const Clip* const c = synth ? nullptr : clips[clip].get();
    ma_node* target = wayOut(v);
    if (v.spatial && surround() && (l.around = openSurround(engine, target))) target = &l.around->base;
    if (v.eared && (l.ears = openSpatial(engine, target, *desc.spatializer, {seenBy(heads[v.head], heardAt(v)), v.focus, false}))) target = &l.ears->base;
    if (lowpass) {
        const bool own = e.def.lowpassAtMin > 0.0f || e.def.lowpassAtMax > 0.0f || (v.spatial && e.def.occlusionLowpass > 0.0f);
        if (openLowpass(l.lpf, engine, cutoff, !own) == MA_SUCCESS) {
            l.lpf_ = true;
            l.cutoff = cutoff;
            ma_node_attach_output_bus(&l.lpf.base, 0, target, 0);
        }
    }
    ma_result r;
    const ma_uint32 flags = v.spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION; // play2D of a 3D event has no place in the world
    const bool decoded = c && c->decoded && !e.def.stream;
    if (synth) {
        part->slice.joins = v.live->timeline != nullptr;
        part->slice.measures = e.def.mouth;
        SynthDef first = *synth;
        for (uint32_t i = 0; i < kSynthValues; ++i) first.values[i] = synthValueOf(v, *pick, *synth, i); // from its first frame on
        r = openSynthSlice(part->slice, engine, first, pick->seed, loop, cursor);
        if (r == MA_SUCCESS) r = ma_sound_init_from_data_source(&engine, &part->slice.base, flags, nullptr, &l.sound);
        if (r != MA_SUCCESS) closeSlice(part->slice);
    } else if (!decoded && (tooBig(c->file) || !openable(c->file))) {
        r = MA_INVALID_FILE;
    } else if (part) {
        // A stream needs its length only to start in its middle, or to loop a part of it
        const bool measure = !decoded && (cursor > 0.0 || part->cut.from > 0.0 || part->cut.to > 0.0);
        part->slice.joins = v.live->timeline != nullptr;
        part->slice.measures = e.def.mouth;
        r = openSlice(part->slice, engine, decoded ? &c->source : nullptr, c->file, measure ? static_cast<uint64_t>(clipFrames(clip)) : 0, part->cut, loop, cursor, again);
        if (r == MA_SUCCESS) r = ma_sound_init_from_data_source(&engine, &part->slice.base, flags, nullptr, &l.sound);
        if (r != MA_SUCCESS) closeSlice(part->slice);
    } else if (e.def.mouth) {
        l.measured = std::make_unique<Slice>();
        l.measured->measures = true;
        r = openSlice(*l.measured, engine, decoded ? &c->source : nullptr, c->file, decoded ? 0 : static_cast<uint64_t>(clipFrames(clip)), {}, loop, cursor, false);
        if (r == MA_SUCCESS) r = ma_sound_init_from_data_source(&engine, &l.measured->base, flags, nullptr, &l.sound);
    } else if (decoded) {
        r = ma_sound_init_copy(&engine, &c->source, flags, nullptr, &l.sound);
    } else {
        r = ma_sound_init_from_file(&engine, c->file.c_str(), flags | MA_SOUND_FLAG_STREAM, nullptr, nullptr, &l.sound);
    }
    vfs.kept = {};
    if (r != MA_SUCCESS) {
        if (l.lpf_) closeLowpass(l.lpf);
        l.lpf_ = false;
        l.around.reset();
        l.ears.reset();
        if (l.measured) closeSlice(*l.measured);
        l.measured.reset();
        return false;
    }
    l.sound_ = true;
    ma_node_detach_output_bus(&l.sound, 0); // from the end of the graph, where miniaudio put it: attaching would take it away without waiting for the audio thread
    ma_node_attach_output_bus(&l.sound, 0, l.lpf_ ? static_cast<ma_node*>(&l.lpf.base) : target, 0);
    ma_sound_set_looping(&l.sound, loop); // a new ma_sound also turns off what its slice was opened with
    if (v.spatial) ma_sound_set_attenuation_model(&l.sound, ma_attenuation_model_linear);
    if (cursor > 0.0 && !part && !l.measured) place(l, cursor, loop); // a loop returning from virtual, or a start from a point
    return true;
}

bool Mixer::Impl::realize(Voice& v, double cursor) {
    const EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    v.eared = v.spatial && headphones.load(std::memory_order_relaxed);
    v.earsAt = 0;
    openWire(v);
    if (v.live && v.live->timeline) {
        v.real = true;
        openDue(v);
        return true;
    }
    if (v.live) {
        openParts(v);
        if (v.live->mixed == 0) {
            unrealize(v);
            return false;
        }
    } else {
        // Blend and layer play all clips together, others the one chosen clip
        std::vector<uint32_t> chosen;
        if (v.given != kMissing)
            chosen.push_back(v.given);
        else if (together(d.container))
            for (uint32_t i = 0; i < e.clips.size() && i < kMaxLayers; ++i) chosen.push_back(e.clips[i]);
        else if (!e.clips.empty())
            chosen.push_back(e.clips[v.clip % e.clips.size()]);
        const bool lowpass = d.lowpassAtMin > 0.0f || d.lowpassAtMax > 0.0f || (v.spatial && d.occlusionLowpass > 0.0f) || v.filter;
        const float cutoff = lowpass ? cutoffOf(v, d, curveT(v, d)) : 0.0f;
        v.layerCount = 0;
        for (const uint32_t ci : chosen)
            if (ci != kMissing && openLayer(v.layers[v.layerCount], v, ci, lowpass, cutoff, d.loop, cursor)) ++v.layerCount;
        if (v.layerCount == 0) {
            unrealize(v);
            return false;
        }
    }
    v.real = true;
    apply(v);
    const uint64_t frame = engineFrame(), fade = cursor > 0.0 ? 0 : frames(d.fadeIn);
    const bool later = v.startAt > frame;
    eachLayer(v, [&](Layer& l) {
        if (fade > 0) ma_sound_set_fade_start_in_pcm_frames(&l.sound, 0.0f, 1.0f, fade, later ? v.startAt : frame);
        if (later) ma_sound_set_start_time_in_pcm_frames(&l.sound, v.startAt);
        ma_sound_start(&l.sound);
    });
    return true;
}

void Mixer::Impl::setLayer(Layer& l, const Voice& v, float volume, float pitch, float cutoff) {
    const EventDef& d = events[v.event].def;
    // miniaudio plays what has no direction twice as loud as what has one
    if (const float focus = placer(l) ? 0.0f : v.focus; focus != l.focus) ma_sound_set_directional_attenuation_factor(&l.sound, l.focus = focus);
    if (v.earsAt > 0 && !l.leaves) volume = 0.0f; // it hadn't begun, or begins now
    ma_sound_set_volume(&l.sound, l.around ? volume : volume / (2.0f - l.focus));
    ma_sound_set_pitch(&l.sound, v.detour.on ? pitch * dopplerOf(v, d) : pitch);
    if (v.spatial) { // left-handed → miniaudio right-handed
        const Vec3 at = heardAt(v);
        if (desc.maxListeners > 1) ma_sound_set_pinned_listener_index(&l.sound, v.head);
        if (l.around) {
            float gains[kMaxChannels];
            surroundGains(seenBy(heads[v.head], at), v.focus, l.around->channels, gains);
            l.around->turn(gains);
        }
        if (l.ears) l.ears->turn({seenBy(heads[v.head], at), v.focus, v.distance > cheapFrom});
        ma_sound_set_position(&l.sound, at.x, at.y, -at.z);
        ma_sound_set_min_distance(&l.sound, d.minDistance);
        ma_sound_set_max_distance(&l.sound, std::max(d.maxDistance, d.minDistance + 0.01f));
        ma_sound_set_rolloff(&l.sound, d.falloff == Falloff::Linear && !v.wire ? 1.0f : 0.0f); // the others are in volume, and with a Wire on it
        ma_sound_set_doppler_factor(&l.sound, v.detour.on ? 0.0f : std::max(d.doppler, 0.0f));
        ma_sound_set_velocity(&l.sound, v.velocity.x, v.velocity.y, -v.velocity.z);
    }
    if (!l.lpf_ && v.filter) addLowpass(l, v, cutoff);
    if (l.lpf_ && std::fabs(cutoff - l.cutoff) > 1.0f) {
        l.cutoff = cutoff;
        l.lpf.cutoff.store(cutoff, std::memory_order_relaxed);
    }
}

void Mixer::Impl::apply(Voice& v) {
    const EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    if (v.spatial && v.eared != headphones.load(std::memory_order_relaxed)) turnEars(v);
    else if (std::exchange(v.earsAt, 0) > 0) fadeBack(v, -1.0f); // on and off again at once
    const float t = curveT(v, d);
    float volume = d.volume * v.volumeScale * lerpf(d.volumeAtMin, d.volumeAtMax, t) * occlusionGain(v, d);
    const float fade = v.fading ? static_cast<float>(std::clamp((v.fadeEnd - time) / std::max(v.fadeEnd - v.fadeStart, 1e-4), 0.0, 1.0)) : 1.0f;
    if (v.wire) { // before the effects there are only fades and what is between the layers
        turnWire(v);
        volume = v.live ? 1.0f : fade;
    } else {
        if (v.fading && !v.live) volume *= fade;
        volume *= v.heard;
        volume *= v.hdr;
        if (v.spatial && d.falloff != Falloff::Linear) volume *= attenuation(d.falloff, d.minDistance, d.maxDistance, v.distance);
    }
    const float pitch = d.pitch * v.pitchScale * lerpf(d.pitchAtMin, d.pitchAtMax, t);
    if (v.live) {
        const bool ending = v.live->timeline && v.live->timeline->ending; // the end part doesn't fade
        for (size_t i = 0; i < v.live->mixed; ++i) {
            PartVoice& part = *v.live->parts[i];
            const Instance::Pick& p = v.live->picks[part.pick];
            part.slice.gain.store(volume * (v.wire ? p.inner : p.gain) * (ending && p.part == Part::End ? 1.0f : fade), std::memory_order_relaxed);
            if (part.slice.synth) {
                const SynthDef& synth = *e.program->holders[p.holder].children[p.child].synth;
                for (uint32_t k = 0; k < kSynthValues; ++k) turnSynth(*part.slice.synth, k, synthValueOf(v, p, synth, k));
            }
            setLayer(part.layer, v, 1.0f, std::max(0.01f, pitch * p.pitch), cutoffOf(v, d, t, p.lowpass));
        }
        return;
    }
    const float cutoff = cutoffOf(v, d, t);
    for (uint32_t i = 0; i < v.layerCount; ++i) {
        float weight = 1.0f;
        if (d.container == Container::Blend && v.layerCount > 1) { // crossfades two adjacent clips
            const float at = (d.param.empty() ? 0.0f : t) * static_cast<float>(v.layerCount - 1);
            weight = std::max(0.0f, 1.0f - std::fabs(at - static_cast<float>(i)));
        }
        setLayer(v.layers[i], v, volume * weight, std::max(0.01f, pitch), cutoff);
    }
}

float Mixer::Impl::wideGain(const Voice& v) const {
    const EventDef& d = events[v.event].def;
    float gain = d.volume * v.volumeScale * lerpf(d.volumeAtMin, d.volumeAtMax, curveT(v, d)) * occlusionGain(v, d) * v.heard * v.hdr;
    if (v.live) gain *= v.live->motion.gains[0].volume;
    if (v.spatial) gain *= attenuation(d.falloff, d.minDistance, d.maxDistance, v.distance);
    return gain;
}

float Mixer::Impl::estimate(Voice& v) const {
    const EventDef& d = events[v.event].def;
    const float t = curveT(v, d);
    float gain = d.volume * v.volumeScale * lerpf(d.volumeAtMin, d.volumeAtMax, t) * occlusionGain(v, d);
    if (v.live) {
        float loudest = 0.0f;
        bool silent = v.live->timeline != nullptr; // between two clips of a timeline: as if one played
        for (const Instance::Pick& p : v.live->picks) {
            if (p.done) continue;
            loudest = std::max(loudest, p.reach);
            silent = false;
        }
        gain *= silent ? 1.0f : loudest;
    }
    v.distance = 0.0f;
    if (v.spatial) {
        v.distance = heardDistance(v);
        gain *= attenuation(d.falloff, d.minDistance, d.maxDistance, v.distance);
    }
    return gain;
}

bool Mixer::Impl::finished(const Voice& v) const {
    if (v.live && v.live->timeline) return v.live->timeline->over;
    if (!v.real) return false;
    bool ended = true;
    eachLayer(v, [&](const Layer& l) { ended = ended && playedOut(l); });
    return ended;
}

void Mixer::Impl::start(Voice& v, bool sounds) {
    EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    v.pending = false;
    v.startTime = time;
    if (v.spatial && headCount > 1) findHead(v, true);
    if (v.spatial && !rooms.empty()) goRound(v, 0.0f);
    if (e.program) begin(v);
    if (!sounds) { // the next one may
        rest(v);
        e.lastPlay = time;
        ++stats.playsThisFrame;
        return;
    }
    pick(v);
    const float wait = std::max(d.delay, 0.0f) + (d.delayRandom > 0.0f ? rng.range(0.0f, d.delayRandom) : 0.0f);
    if (wait > 0.0f) v.startAt = std::max<uint64_t>(v.startAt, engineFrame()) + frames(wait);
    e.lastPlay = time;
    ++stats.playsThisFrame;
    if (!d.actions.empty()) queueActions(v, ActionWhen::Start);
    queueNested(v);
    if (!bankLoaded(d.bank) && !d.stream && !e.warned && !isLoading(d.bank) && !(e.clips.empty() && e.program && e.program->clips.empty())) {
        e.warned = true;
        log(LogLevel::Warn, "event " + d.name + " plays from disk: bank " + d.bank + " isn't loaded");
    }
}

void Mixer::Impl::pick(Voice& v) {
    EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    v.volumeScale = 1.0f + (d.volumeRandom > 0.0f ? rng.range(-d.volumeRandom, d.volumeRandom) : 0.0f);
    v.pitchScale = 1.0f + (d.pitchRandom > 0.0f ? rng.range(-d.pitchRandom, d.pitchRandom) : 0.0f);
    v.volumeScale *= v.outerVolume;
    v.pitchScale *= v.outerPitch;
    if (v.live) {
        pickParts(v);
        return;
    }
    const uint32_t n = static_cast<uint32_t>(e.clips.size());
    if (d.container == Container::Layer) {
        v.clip = 0;
    } else if (d.container == Container::Switch && n > 0) {
        const float p = param(v, d.param, 0.0f);
        v.clip = static_cast<uint32_t>(std::clamp(std::lround(p), 0l, static_cast<long>(n) - 1));
    } else if (d.container == Container::Sequence && n > 0) {
        v.clip = e.history.last < n ? (e.history.last + 1) % n : 0;
    } else if (n > 1) { // a blend draws one too, as it always did: what comes after it stays the same
        static const std::vector<float> even;
        v.clip = d.container == Container::Blend ? next(Container::Random, 1, even, n, e.history) : next(d.container, d.avoid, d.weights, n, e.history);
    } else {
        v.clip = 0;
    }
    e.history.last = v.clip;
    scatter(v);
}

uint32_t Mixer::Impl::next(Container c, uint32_t avoid, const std::vector<float>& weights, uint32_t n, History& h) {
    if (c == Container::Shuffle) { // a bag: every one once, then a new one, which doesn't begin with the one just played
        if (h.bag.empty() || h.bagOf != n) {
            h.bag.resize(n);
            for (uint32_t i = 0; i < n; ++i) h.bag[i] = i;
            for (uint32_t i = n - 1; i > 0; --i) std::swap(h.bag[i], h.bag[rng.below(i + 1)]);
            if (h.bag.back() == h.last) std::swap(h.bag.back(), h.bag[rng.below(n - 1)]);
            h.bagOf = n;
        }
        const uint32_t chosen = h.bag.back();
        h.bag.pop_back();
        return chosen;
    }
    if (avoid == 1) { // the last one isn't picked again
        if (!weights.empty()) return weighted(weights, n, h.last);
        const uint32_t chosen = rng.below(n - 1);
        return chosen >= h.last && h.last < n ? chosen + 1 : chosen;
    }
    std::erase_if(h.recent, [&](uint32_t i) { return i >= n; });
    if (h.recent.empty() && h.last < n) h.recent.push_back(h.last);
    const size_t most = std::min(avoid, n - 1);
    std::vector<float> left(n);
    for (size_t barred = std::min(most, h.recent.size());; --barred) { // fewer, if nothing with a weight is left
        float total = 0.0f;
        for (uint32_t i = 0; i < n; ++i) {
            const bool out = std::find(h.recent.end() - static_cast<std::ptrdiff_t>(barred), h.recent.end(), i) != h.recent.end();
            total += left[i] = out ? 0.0f : i < weights.size() ? std::max(weights[i], 0.0f) : 1.0f;
        }
        if (total > 0.0f || barred == 0) break;
    }
    const uint32_t chosen = weighted(left, n, kMissing);
    h.recent.push_back(chosen);
    if (h.recent.size() > most) h.recent.erase(h.recent.begin(), h.recent.end() - static_cast<std::ptrdiff_t>(most));
    return chosen;
}

void Mixer::Impl::scatter(Voice& v) {
    const EventDef& d = events[v.event].def;
    v.offset = {};
    if (!v.spatial || !(d.scatterMax > 0.0f || d.scatterMin > 0.0f || d.scatterHeight > 0.0f)) return;
    constexpr float kFar = 1e6f; // its square is still a number
    const float from = std::clamp(d.scatterMin, 0.0f, kFar), to = std::clamp(d.scatterMax, from, kFar);
    const float r = std::sqrt(lerpf(from * from, to * to, rng.range(0.0f, 1.0f))), angle = rng.range(0.0f, 6.2831853f); // even over the ring
    const float height = std::clamp(d.scatterHeight, 0.0f, kFar);
    v.offset = {r * std::cos(angle), rng.range(-height, height), r * std::sin(angle)};
}

uint32_t Mixer::Impl::weighted(const std::vector<float>& weights, uint32_t n, uint32_t last) {
    const auto weight = [&](uint32_t i) { return i < weights.size() ? std::max(weights[i], 0.0f) : 1.0f; };
    float total = 0.0f;
    for (uint32_t i = 0; i < n; ++i)
        if (i != last) total += weight(i);
    if (total <= 0.0f) return last < n ? last : 0;
    float at = rng.range(0.0f, total);
    uint32_t chosen = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (i == last || weight(i) <= 0.0f) continue;
        chosen = i;
        if (at < weight(i)) break;
        at -= weight(i);
    }
    return chosen;
}

void Mixer::Impl::rest(Voice& v) {
    const EventDef& d = events[v.event].def;
    if ((noticeMask & kVoiceNotices) != 0 && (v.real || v.begun)) watch(v, engineFrame()); // the clip that is over
    v.marks = {};
    unrealize(v);
    if (v.live) {
        v.live->picks.clear();
        v.live->timeline.reset();
    }
    v.waiting = true;
    v.audibility = 0.0f;
    const float from = std::max(std::min(d.repeatMin, d.repeatMax), 0.0f), to = std::max(d.repeatMin, d.repeatMax);
    v.nextAt = time + static_cast<double>(rng.range(from, to));
    v.asked = false;
    if (!events[v.event].old) return;
    if (const EventInfo* now = find(v.eventName)) { // the clip in the old language is over
        const uint32_t was = std::exchange(v.event, static_cast<uint32_t>(now - events.data()));
        rebind(v, events[was]);
    }
}

Voice* Mixer::Impl::voiceOf(Handle h) const {
    if (!voices || !h.valid() || h.index >= kVoiceSlots) return nullptr;
    Voice& v = voices[h.index];
    return v.used && v.generation == h.generation ? &v : nullptr;
}

Handle Mixer::Impl::request(std::string_view name, bool spatial, Vec3 position, std::initializer_list<Param> params) {
    return request(name, spatial, position, params.begin(), params.size());
}

Handle Mixer::Impl::request(std::string_view name, bool spatial, Vec3 position, const Param* params, size_t count) {
    if (!ready) return {};
    const EventInfo* e = find(name);
    if (!e) {
        cull(std::string(name), "missing event");
        return {};
    }
    if (!e->def.subtitle.empty()) { // subtitles: same keys on one line
        auto at = std::find_if(subtitles.begin(), subtitles.end(), [&](const Subtitle& s) { return s.key == e->def.subtitle; });
        if (at != subtitles.end()) at->secondsLeft = std::max(at->secondsLeft, e->def.subtitleSeconds);
        else {
            std::string speaker = e->def.speaker;
            for (size_t p = 0; p < count && speaker.empty(); ++p)
                if (params[p].state && std::string_view(params[p].name) == "speaker") speaker = params[p].state;
            subtitles.push_back({e->def.subtitle, e->def.subtitleSeconds, std::move(speaker)});
        }
    }
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (v.used) continue;
        v.used = true;
        v.pending = true;
        v.leader = {};
        v.given = kMissing;
        v.outerVolume = v.outerPitch = 1.0f;
        v.depth = 0;
        v.real = v.fading = false;
        v.eventName = e->def.name;
        v.event = static_cast<uint32_t>(e - events.data());
        v.spatial = spatial && e->def.spatial;
        v.position = position;
        v.offset = v.velocity = {};
        v.params.clear();
        for (size_t p = 0; p < count; ++p) {
            if (!params[p].state && !std::isfinite(params[p].value)) continue; // as in setParam
            v.params.push_back({params[p].name, params[p].value, params[p].state ? params[p].state : ""});
        }
        v.strength = e->def.param.empty() ? e->def.volume : param(v, e->def.param, e->def.paramMin);
        v.layerCount = 0;
        v.virtualCursor = 0.0;
        v.occlusion = v.occlusionTarget = 0.0f;
        v.walls = v.directed = v.shaped = v.filter = false;
        v.head = 0;
        v.placeGain = v.focus = 1.0f;
        v.placeLowpass = v.spread = 0.0f;
        v.detour = {};
        v.room = 0;
        v.eared = false;
        v.earsAt = 0;
        v.startAt = 0;
        v.stinger = false;
        v.waiting = false;
        v.paused = false;
        v.from = 0.0;
        v.lastPosition = position;
        v.hdr = 1.0f;
        v.onlySends = sendsOnly(*e);
        v.begun = false;
        v.mouth = 0.0f;
        v.vowels = {};
        v.asked = false;
        v.cueKey = e->def.cues.empty() ? std::string() : e->def.subtitle;
        v.cueUntil = time + static_cast<double>(e->def.subtitleSeconds);
        v.marks = {};
        v.heard = auditioning && !heard(e, e->bus) ? 0.0f : 1.0f;
        return handleOf(i);
    }
    cull(e->def.name, "voice limit");
    return {};
}

void Mixer::Impl::startPending() {
    std::vector<uint32_t> pending;
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (voices[i].used && voices[i].pending && !awaits(voices[i])) pending.push_back(i);
    std::sort(pending.begin(), pending.end(), [&](uint32_t a, uint32_t b) {
        const Voice &va = voices[a], &vb = voices[b];
        if (va.event != vb.event) return va.event < vb.event;
        if (va.strength != vb.strength) return va.strength > vb.strength;
        return a < b;
    });
    for (size_t at = 0; at < pending.size();) {
        const uint32_t event = voices[pending[at]].event;
        size_t end = at;
        while (end < pending.size() && voices[pending[end]].event == event) ++end;
        EventInfo& e = events[event];
        const EventDef& d = e.def;
        const bool cooling = d.cooldown > 0.0f && time - e.lastPlay < d.cooldown;
        uint32_t active = 0;
        for (uint32_t i = 0; i < kVoiceSlots; ++i)
            if (voices[i].used && !voices[i].pending && voices[i].event == event) ++active;
        const uint32_t cap = std::max(d.maxInstances, 1u);
        for (size_t k = at; k < end; ++k) {
            Voice& v = voices[pending[k]];
            if (cooling) {
                cull(d.name, "cooldown");
                endVoice(v, EndReason::Dropped);
                continue;
            }
            if (k - at >= cap) { // more than the limit arrived in one frame: only the loudest
                cull(d.name, "same frame");
                endVoice(v, EndReason::Dropped);
                continue;
            }
            const bool sounds = lucky(d.chance);
            if (!sounds && !repeats(d)) {
                cull(d.name, "chance");
                endVoice(v, EndReason::Dropped);
                continue;
            }
            if (active >= cap) {
                Voice* victim = nullptr;
                if (d.steal != Steal::None)
                    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
                        Voice& o = voices[i];
                        if (!o.used || o.pending || o.event != event) continue;
                        if (!victim ||
                            (d.steal == Steal::Oldest ? o.startTime < victim->startTime : o.audibility < victim->audibility))
                            victim = &o;
                    }
                if (!victim) {
                    cull(d.name, "max instances");
                    endVoice(v, EndReason::Dropped);
                    continue;
                }
                cull(d.name, "max instances (stolen)");
                endVoice(*victim, taken(*victim));
                --active;
            }
            start(v, sounds);
            ++active;
        }
        at = end;
    }
}

void Mixer::Impl::manageVoices(double dt) {
    std::vector<uint32_t> active;
    uint32_t held = 0; // paused
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (!v.used || v.pending) continue;
        const EventDef& d = events[v.event].def;
        if (v.paused) { // stays as it is: no end, no next clip, no place among the mixed voices
            if (v.waiting) v.nextAt += dt;
            ++held;
            continue;
        }
        const bool done = finished(v), ending = v.live && v.live->timeline && v.live->timeline->ending; // its end part goes on after the fade
        const double heardOut = v.eared ? static_cast<double>(behind(v)) / ma_engine_get_sample_rate(&engine) : 0.0;
        const bool holding = v.live && v.live->nests && holds(v);
        if (holding && !v.fading && v.live->picks.empty() && !v.waiting) continue; // nothing of its own: only its events
        if ((v.fading && time >= v.fadeEnd + heardOut && !ending) || (done && ending) || ((done || v.waiting) && !repeats(d) && !holding) ||
            (v.live && v.live->nests && !holding && v.live->picks.empty() && !v.waiting && !repeats(d))) {
            endVoice(v, v.fading || ending ? EndReason::Stopped : EndReason::Finished);
            continue;
        }
        if (done && !holding) rest(v);
        if (v.waiting) {
            if (time < v.nextAt) {
                if (v.live) advance(v, dt);
                continue;
            }
            v.waiting = false;
            v.startAt = 0;
            v.from = 0.0;
            if (!lucky(d.chance)) {
                rest(v);
                if (v.live) advance(v, dt);
                continue;
            }
            pick(v);
            queueNested(v);
        }
        follow(v.velocity, v.lastPosition, v.position, dt);
        const float step = static_cast<float>(dt) / kOcclusionEase;
        v.occlusion += std::clamp(v.occlusionTarget - v.occlusion, -step, step);
        if (v.walls) moveWalls(v, step);
        if (v.spatial && (headCount > 1 || v.head > 0)) findHead(v, false);
        if (v.spatial && (!rooms.empty() || v.detour.on || v.room > 0)) goRound(v, static_cast<float>(dt));
        // Its first update moves a loop on too, as it always did. One that only loops through a part starts at 0
        const bool still = v.live && v.live->motion.fresh && !events[v.event].def.loop;
        if (v.live) {
            const Timeline* clock = v.live->timeline.get();
            // A timeline that comes round goes on when chance left all of a round out
            const bool nothing = v.live->picks.empty() && v.live->nested.empty() && (!clock || (!clock->placed && !(events[v.event].program->rounds && !v.live->missing)));
            if (nothing && v.live->missed && !v.live->missing && repeats(d)) {
                rest(v);
                advance(v, dt);
                continue;
            }
            if (!nothing) advance(v, dt);
            if (nothing && v.live->nests) continue;
            if (nothing || (clock && clock->over && clock->failed && !clock->heard)) {
                cull(v.eventName, nothing && v.live->unmatched ? "nothing picked" : "missing clip");
                endVoice(v, taken(v));
                continue;
            }
        }
        if (v.spatial && (events[v.event].shaped || v.shaped)) shape(v);
        v.audibility = estimate(v);
        if (!v.real && !still) v.virtualCursor += dt * events[v.event].def.pitch;
        active.push_back(i);
    }
    if (hdrOn) moveHdr(active, dt);
    std::sort(active.begin(), active.end(), [&](uint32_t a, uint32_t b) {
        const Voice &va = voices[a], &vb = voices[b];
        const float sa = static_cast<float>(events[va.event].def.priority + 1) * va.audibility;
        const float sb = static_cast<float>(events[vb.event].def.priority + 1) * vb.audibility;
        if (sa != sb) return sa > sb;
        return va.startTime > vb.startTime;
    });
    cheapFrom = kFarAway;
    if (headphones.load(std::memory_order_relaxed)) {
        std::vector<float> away; // of those that will be mixed
        for (const uint32_t i : active)
            if (voices[i].spatial && voices[i].audibility >= kInaudible) away.push_back(voices[i].distance);
        if (away.size() > kExactEars) {
            std::nth_element(away.begin(), away.begin() + (kExactEars - 1), away.end());
            cheapFrom = away[kExactEars - 1];
        }
    }
    uint32_t real = 0;
    stats.realVoices = 0;
    stats.virtualVoices = held;
    for (const uint32_t i : active) {
        Voice& v = voices[i];
        const bool loop = loops(v);
        const bool audible = v.audibility >= kInaudible && real < desc.maxVoices;
        if (audible) {
            if (!v.real && awaits(v)) { // it comes back when its file is there
                ++stats.virtualVoices;
                continue;
            }
            if (!v.real) {
                // First start, or returning from virtual (short sounds come here only on first start)
                if (!realize(v, loop ? v.virtualCursor : v.from)) {
                    cull(v.eventName, "missing clip");
                    endVoice(v, taken(v));
                    continue;
                }
            } else {
                apply(v);
                if (v.live && v.live->timeline) openDue(v);
            }
            ++real;
            ++stats.realVoices;
            continue;
        }
        if (repeats(events[v.event].def)) { // tries again with the next clip
            rest(v);
            continue;
        }
        if (!loop && !(v.live && (v.live->nests || (v.live->timeline && !v.live->timeline->ending)))) { // short sounds aren't kept virtual. A timeline is: its clock costs nothing
            cull(v.eventName, v.audibility < kInaudible ? "inaudible" : "voice limit");
            endVoice(v, taken(v));
            continue;
        }
        if (v.real) {
            if (!v.live || !v.live->timeline) keepPlace(v);
            unrealize(v);
        }
        ++stats.virtualVoices;
    }
}

void Mixer::Impl::keepPlace(Voice& v) {
    const double rate = ma_engine_get_sample_rate(&engine);
    ma_uint64 cursor = 0;
    if (!v.live) {
        ma_sound_get_cursor_in_pcm_frames(&v.layers[0].sound, &cursor);
        v.virtualCursor = static_cast<double>(cursor) / rate;
        return;
    }
    for (size_t i = v.live->mixed; i-- > 0;) {
        ma_sound_get_cursor_in_pcm_frames(&v.live->parts[i]->layer.sound, &cursor);
        Instance::Pick& p = v.live->picks[v.live->parts[i]->pick];
        v.virtualCursor = p.cursor = static_cast<double>(cursor) / rate;
        p.again = p.again || v.live->parts[i]->slice.again.load(std::memory_order_relaxed);
    }
}

void Mixer::Impl::stop(Handle h, float fadeSeconds) {
    Voice* v = voiceOf(h);
    if (!v) return;
    if (v->startAt > engineFrame()) { // still in its delay: there is nothing to fade
        endVoice(*v, EndReason::Stopped);
        return;
    }
    if (v->live && v->live->timeline && v->live->timeline->ending) { // stopped once more
        endVoice(*v, EndReason::Stopped);
        return;
    }
    const bool ending = v->live && v->live->timeline && v->real && !v->paused && endTimeline(*v);
    const float fade = std::max({fadeSeconds, events[v->event].def.fadeOut, ending ? 0.01f : 0.0f});
    // An adsr that turns the volume has its release first; the fade is the end of it
    if (const float release_ = v->live ? events[v->event].program->release : 0.0f; release_ > 0.0f && v->real && !v->paused) {
        const float tail = std::max(fade, 0.01f), life = std::max(release_, tail);
        if (!v->fading) {
            v->fadeEnd = time + static_cast<double>(life);
            v->fadeStart = v->fadeEnd - static_cast<double>(tail);
        } else if (time < v->fadeStart && time + static_cast<double>(tail) < v->fadeEnd) { // stopped again, faster
            v->fadeStart = time;
            v->fadeEnd = time + static_cast<double>(tail);
        }
        v->fading = true;
        releaseModulators(v->live->motion);
        return;
    }
    if (fade <= 0.0f || !v->real || v->paused) {
        endVoice(*v, EndReason::Stopped);
        return;
    }
    if (v->live) releaseModulators(v->live->motion);
    v->fading = true;
    v->fadeStart = time;
    v->fadeEnd = time + static_cast<double>(fade);
}

} // namespace mkaudio
