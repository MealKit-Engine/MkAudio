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
    for (const auto& [n, value] : v.params)
        if (n == name) return value;
    for (const auto& [n, value] : globals)
        if (n == name) return value;
    return fallback;
}

float Mixer::Impl::curveT(const Voice& v, const EventDef& d) const {
    if (d.param.empty()) return 0.0f;
    const float p = param(v, d.param, d.paramMin);
    const float range = d.paramMax - d.paramMin;
    return range != 0.0f ? std::clamp((p - d.paramMin) / range, 0.0f, 1.0f) : 0.0f;
}

float Mixer::Impl::cutoffOf(const Voice& v, const EventDef& d, float t) const {
    float c = (d.lowpassAtMin > 0.0f || d.lowpassAtMax > 0.0f) ? lerpf(d.lowpassAtMin, d.lowpassAtMax, t) : 0.0f;
    if (v.spatial && d.occlusionLowpass > 0.0f && v.occlusion > 0.001f) {
        const float o = kOpenCutoff * std::pow(std::min(d.occlusionLowpass, kOpenCutoff) / kOpenCutoff, v.occlusion); // even in octaves
        c = c > 0.0f ? std::min(c, o) : o;
    }
    const float top = static_cast<float>(ma_engine_get_sample_rate(&engine)) * 0.45f;
    return c <= 0.0f ? top : std::clamp(c, 20.0f, top);
}

void Mixer::Impl::unrealize(Voice& v) {
    for (uint32_t i = 0; i < v.layerCount; ++i) {
        Layer& l = v.layers[i];
        if (l.sound_) ma_sound_uninit(&l.sound);
        if (l.lpf_) ma_lpf_node_uninit(&l.lpf, nullptr);
        l.sound_ = l.lpf_ = false;
    }
    v.real = false;
}

void Mixer::Impl::release(Voice& v) {
    unrealize(v);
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
    v.paused = on;
    const uint64_t frame = engineFrame();
    if (on) v.pausedAt = frame;
    else if (v.startAt > v.pausedAt) v.startAt += frame - v.pausedAt; // the rest of its delay
    if (!v.real) return;
    for (uint32_t i = 0; i < v.layerCount; ++i) {
        ma_sound& s = v.layers[i].sound;
        if (on) {
            ma_sound_stop(&s);
            continue;
        }
        if (v.startAt > frame) ma_sound_set_start_time_in_pcm_frames(&s, v.startAt);
        if (!ma_sound_at_end(&s)) ma_sound_start(&s); // starting an ended layer would play it again
    }
}

void Mixer::Impl::seek(Voice& v, double seconds) {
    v.from = v.virtualCursor = std::max(seconds, 0.0);
    if (!v.real) return;
    for (uint32_t i = 0; i < v.layerCount; ++i) place(v.layers[i], v.from, events[v.event].def.loop);
}

Playhead Mixer::Impl::playhead(const Voice& v) const {
    Playhead p;
    p.valid = true;
    p.clip = events[v.event].def.container == Container::Blend ? 0 : v.clip;
    p.paused = v.paused;
    p.waiting = v.waiting || v.startAt > (v.paused ? v.pausedAt : engineFrame());
    p.seconds = events[v.event].def.loop ? v.virtualCursor : v.from;
    if (!v.real) return p;
    const double rate = ma_engine_get_sample_rate(&engine);
    ma_uint64 cursor = 0, length = 0;
    // The longest layer of a blend
    for (uint32_t i = 0; i < v.layerCount; ++i) {
        ma_uint64 c = 0, n = 0;
        ma_sound_get_cursor_in_pcm_frames(&v.layers[i].sound, &c);
        ma_sound_get_length_in_pcm_frames(&v.layers[i].sound, &n);
        if (i > 0 && n <= length) continue;
        cursor = c;
        length = n;
    }
    p.seconds = static_cast<double>(cursor) / rate;
    p.length = static_cast<double>(length) / rate;
    return p;
}

bool Mixer::Impl::realize(Voice& v, double cursor) {
    const EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    // Blend plays all clips together, others the one chosen clip
    std::vector<uint32_t> chosen;
    if (d.container == Container::Blend)
        for (uint32_t i = 0; i < e.clips.size() && i < kMaxLayers; ++i) chosen.push_back(e.clips[i]);
    else if (!e.clips.empty())
        chosen.push_back(e.clips[v.clip % e.clips.size()]);
    v.layerCount = 0;
    for (const uint32_t ci : chosen) {
        if (ci == kMissing) continue;
        Clip& c = *clips[ci];
        Layer& l = v.layers[v.layerCount];
        const bool lowpass = d.lowpassAtMin > 0.0f || d.lowpassAtMax > 0.0f || (v.spatial && d.occlusionLowpass > 0.0f);
        ma_node* target = &buses[e.bus]->group;
        if (lowpass) {
            const ma_uint32 channels = ma_engine_get_channels(&engine);
            const float cutoff = cutoffOf(v, d, curveT(v, d));
            ma_lpf_node_config lc = ma_lpf_node_config_init(channels, ma_engine_get_sample_rate(&engine), cutoff, 2);
            if (ma_lpf_node_init(ma_engine_get_node_graph(&engine), &lc, nullptr, &l.lpf) == MA_SUCCESS) {
                l.lpf_ = true;
                l.cutoff = cutoff;
                ma_node_attach_output_bus(&l.lpf, 0, target, 0);
            }
        }
        ma_result r;
        const ma_uint32 flags = v.spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION; // play2D of a 3D event has no place in the world
        if (c.decoded && !d.stream)
            r = ma_sound_init_copy(&engine, &c.source, flags, nullptr, &l.sound);
        else if (tooBig(c.file))
            r = MA_TOO_BIG;
        else
            r = ma_sound_init_from_file(&engine, c.file.c_str(), flags | MA_SOUND_FLAG_STREAM, nullptr, nullptr, &l.sound);
        if (r != MA_SUCCESS) {
            if (l.lpf_) ma_lpf_node_uninit(&l.lpf, nullptr);
            l.lpf_ = false;
            continue;
        }
        l.sound_ = true;
        ma_node_attach_output_bus(&l.sound, 0, l.lpf_ ? static_cast<ma_node*>(&l.lpf) : target, 0);
        ma_sound_set_looping(&l.sound, d.loop);
        if (v.spatial) ma_sound_set_attenuation_model(&l.sound, ma_attenuation_model_linear);
        if (cursor > 0.0) place(l, cursor, d.loop); // a loop returning from virtual, or a start from a point
        ++v.layerCount;
    }
    if (v.layerCount == 0) return false;
    v.real = true;
    apply(v);
    const uint64_t frame = engineFrame(), fade = cursor > 0.0 ? 0 : frames(d.fadeIn);
    const bool later = v.startAt > frame;
    for (uint32_t i = 0; i < v.layerCount; ++i) {
        if (fade > 0) ma_sound_set_fade_start_in_pcm_frames(&v.layers[i].sound, 0.0f, 1.0f, fade, later ? v.startAt : frame);
        if (later) ma_sound_set_start_time_in_pcm_frames(&v.layers[i].sound, v.startAt);
        ma_sound_start(&v.layers[i].sound);
    }
    return true;
}

void Mixer::Impl::apply(Voice& v) {
    const EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    const float t = curveT(v, d);
    float volume = d.volume * v.volumeScale * lerpf(d.volumeAtMin, d.volumeAtMax, t) * occlusionGain(v, d);
    if (v.fading)
        volume *= static_cast<float>(std::clamp((v.fadeEnd - time) / std::max(v.fadeEnd - v.fadeStart, 1e-4), 0.0, 1.0));
    if (v.spatial && d.falloff != Falloff::Linear) volume *= attenuation(d.falloff, d.minDistance, d.maxDistance, v.distance);
    const float pitch = std::max(0.01f, d.pitch * v.pitchScale * lerpf(d.pitchAtMin, d.pitchAtMax, t));
    const float cutoff = cutoffOf(v, d, t);
    for (uint32_t i = 0; i < v.layerCount; ++i) {
        Layer& l = v.layers[i];
        float weight = 1.0f;
        if (d.container == Container::Blend && v.layerCount > 1) { // crossfades two adjacent clips
            const float at = (d.param.empty() ? 0.0f : t) * static_cast<float>(v.layerCount - 1);
            weight = std::max(0.0f, 1.0f - std::fabs(at - static_cast<float>(i)));
        }
        ma_sound_set_volume(&l.sound, volume * weight);
        ma_sound_set_pitch(&l.sound, pitch);
        if (v.spatial) { // left-handed → miniaudio right-handed
            ma_sound_set_position(&l.sound, v.position.x, v.position.y, -v.position.z);
            ma_sound_set_min_distance(&l.sound, d.minDistance);
            ma_sound_set_max_distance(&l.sound, std::max(d.maxDistance, d.minDistance + 0.01f));
            ma_sound_set_rolloff(&l.sound, d.falloff == Falloff::Linear ? 1.0f : 0.0f); // the others are in volume
            ma_sound_set_doppler_factor(&l.sound, std::max(d.doppler, 0.0f));
            ma_sound_set_velocity(&l.sound, v.velocity.x, v.velocity.y, -v.velocity.z);
        }
        if (l.lpf_ && std::fabs(cutoff - l.cutoff) > 1.0f) {
            l.cutoff = cutoff;
            ma_lpf_config lc = ma_lpf_config_init(ma_format_f32, ma_engine_get_channels(&engine), ma_engine_get_sample_rate(&engine), cutoff, 2);
            ma_lpf_node_reinit(&lc, &l.lpf);
        }
    }
}

float Mixer::Impl::estimate(Voice& v) const {
    const EventDef& d = events[v.event].def;
    const float t = curveT(v, d);
    float gain = d.volume * v.volumeScale * lerpf(d.volumeAtMin, d.volumeAtMax, t) * occlusionGain(v, d);
    v.distance = 0.0f;
    if (v.spatial) {
        v.distance = distanceOf(v.position, listener);
        gain *= attenuation(d.falloff, d.minDistance, d.maxDistance, v.distance);
    }
    return gain;
}

bool Mixer::Impl::finished(const Voice& v) const {
    if (!v.real) return false;
    for (uint32_t i = 0; i < v.layerCount; ++i)
        if (!ma_sound_at_end(&v.layers[i].sound)) return false;
    return true;
}

void Mixer::Impl::start(Voice& v) {
    EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    v.pending = false;
    v.startTime = time;
    pick(v);
    const float wait = std::max(d.delay, 0.0f) + (d.delayRandom > 0.0f ? rng.range(0.0f, d.delayRandom) : 0.0f);
    if (wait > 0.0f) v.startAt = std::max<uint64_t>(v.startAt, engineFrame()) + frames(wait);
    e.lastPlay = time;
    ++stats.playsThisFrame;
    if (!bankLoaded(d.bank) && !d.stream && !e.warned) {
        e.warned = true;
        log(LogLevel::Warn, "event " + d.name + " plays from disk: bank " + d.bank + " isn't loaded");
    }
}

void Mixer::Impl::pick(Voice& v) {
    EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    v.volumeScale = 1.0f + (d.volumeRandom > 0.0f ? rng.range(-d.volumeRandom, d.volumeRandom) : 0.0f);
    v.pitchScale = 1.0f + (d.pitchRandom > 0.0f ? rng.range(-d.pitchRandom, d.pitchRandom) : 0.0f);
    const uint32_t n = static_cast<uint32_t>(e.clips.size());
    if (d.container == Container::Switch && n > 0) {
        const float p = param(v, d.param, 0.0f);
        v.clip = static_cast<uint32_t>(std::clamp(std::lround(p), 0l, static_cast<long>(n) - 1));
    } else if (d.container == Container::Sequence && n > 0) {
        v.clip = e.lastClip < n ? (e.lastClip + 1) % n : 0;
    } else if (n > 1 && d.container == Container::Random && !d.weights.empty()) {
        v.clip = weighted(d, n, e.lastClip);
    } else if (n > 1) { // random: the last clip isn't picked again
        v.clip = rng.below(n - 1);
        if (v.clip >= e.lastClip && e.lastClip < n) ++v.clip;
    } else {
        v.clip = 0;
    }
    e.lastClip = v.clip;
}

uint32_t Mixer::Impl::weighted(const EventDef& d, uint32_t n, uint32_t last) {
    const auto weight = [&](uint32_t i) { return i < d.weights.size() ? std::max(d.weights[i], 0.0f) : 1.0f; };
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
    unrealize(v);
    v.waiting = true;
    v.audibility = 0.0f;
    const float from = std::max(std::min(d.repeatMin, d.repeatMax), 0.0f), to = std::max(d.repeatMin, d.repeatMax);
    v.nextAt = time + static_cast<double>(rng.range(from, to));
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
        else subtitles.push_back({e->def.subtitle, e->def.subtitleSeconds});
    }
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (v.used) continue;
        v.used = true;
        v.pending = true;
        v.real = v.fading = false;
        v.eventName = e->def.name;
        v.event = static_cast<uint32_t>(e - events.data());
        v.spatial = spatial && e->def.spatial;
        v.position = position;
        v.params.clear();
        for (size_t p = 0; p < count; ++p) v.params.emplace_back(params[p].name, params[p].value);
        v.strength = e->def.param.empty() ? e->def.volume : param(v, e->def.param, e->def.paramMin);
        v.layerCount = 0;
        v.virtualCursor = 0.0;
        v.occlusion = v.occlusionTarget = 0.0f;
        v.startAt = 0;
        v.waiting = false;
        v.paused = false;
        v.from = 0.0;
        v.lastPosition = position;
        v.velocity = {};
        return handleOf(i);
    }
    cull(e->def.name, "voice limit");
    return {};
}

void Mixer::Impl::startPending() {
    std::vector<uint32_t> pending;
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (voices[i].used && voices[i].pending) pending.push_back(i);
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
                release(v);
                continue;
            }
            if (k - at >= cap) { // more than the limit arrived in one frame: only the loudest
                cull(d.name, "same frame");
                release(v);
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
                    release(v);
                    continue;
                }
                cull(d.name, "max instances (stolen)");
                release(*victim);
                --active;
            }
            start(v);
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
        const bool done = finished(v);
        if ((v.fading && time >= v.fadeEnd) || ((done || v.waiting) && !repeats(d))) {
            release(v);
            continue;
        }
        if (done) rest(v);
        if (v.waiting) {
            if (time < v.nextAt) continue;
            v.waiting = false;
            v.startAt = 0;
            v.from = 0.0;
            pick(v);
        }
        follow(v.velocity, v.lastPosition, v.position, dt);
        const float step = static_cast<float>(dt) / kOcclusionEase;
        v.occlusion += std::clamp(v.occlusionTarget - v.occlusion, -step, step);
        v.audibility = estimate(v);
        if (!v.real) v.virtualCursor += dt * events[v.event].def.pitch;
        active.push_back(i);
    }
    std::sort(active.begin(), active.end(), [&](uint32_t a, uint32_t b) {
        const Voice &va = voices[a], &vb = voices[b];
        const float sa = static_cast<float>(events[va.event].def.priority + 1) * va.audibility;
        const float sb = static_cast<float>(events[vb.event].def.priority + 1) * vb.audibility;
        if (sa != sb) return sa > sb;
        return va.startTime > vb.startTime;
    });
    uint32_t real = 0;
    stats.realVoices = 0;
    stats.virtualVoices = held;
    for (const uint32_t i : active) {
        Voice& v = voices[i];
        const bool loop = events[v.event].def.loop;
        const bool audible = v.audibility >= kInaudible && real < desc.maxVoices;
        if (audible) {
            if (!v.real) {
                // First start, or returning from virtual (short sounds come here only on first start)
                if (!realize(v, loop ? v.virtualCursor : v.from)) {
                    cull(v.eventName, "missing clip");
                    release(v);
                    continue;
                }
            } else {
                apply(v);
            }
            ++real;
            ++stats.realVoices;
            continue;
        }
        if (repeats(events[v.event].def)) { // tries again with the next clip
            rest(v);
            continue;
        }
        if (!loop) { // short sounds aren't kept virtual
            cull(v.eventName, v.audibility < kInaudible ? "inaudible" : "voice limit");
            release(v);
            continue;
        }
        if (v.real) {
            ma_uint64 cursor = 0;
            ma_sound_get_cursor_in_pcm_frames(&v.layers[0].sound, &cursor);
            v.virtualCursor = static_cast<double>(cursor) / ma_engine_get_sample_rate(&engine);
            unrealize(v);
        }
        ++stats.virtualVoices;
    }
}

void Mixer::Impl::stop(Handle h, float fadeSeconds) {
    Voice* v = voiceOf(h);
    if (!v) return;
    const float fade = std::max(fadeSeconds, events[v->event].def.fadeOut);
    if (fade <= 0.0f || !v->real || v->paused) {
        release(*v);
        return;
    }
    v->fading = true;
    v->fadeStart = time;
    v->fadeEnd = time + static_cast<double>(fade);
}

} // namespace mkaudio
