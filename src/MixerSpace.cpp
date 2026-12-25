// How a 3D sound is heard: by which listener, what is in the way, what its cone and its size make of it
#include "MixerImpl.h"

namespace mkaudio {
namespace {

constexpr float kNearer = 0.9f; // another listener takes a sound over when it is this much nearer

Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }

// Degrees a ball fills, seen from this far. Inside it grows on to all around
float widthOf(float radius, float distance) {
    if (distance >= radius) return 2.0f * std::atan(radius / std::max(distance, 1e-6f)) * 57.29578f;
    return 360.0f - 270.0f * distance / radius;
}

} // namespace

void Mixer::Impl::setHeads(const ListenerDef* given, uint32_t count) {
    for (uint32_t i = 0; i < count; ++i) {
        const ListenerDef& l = given[i];
        Head& h = heads[i];
        h.position = l.position;
        h.forward = l.forward;
        h.up = l.up;
        if (!h.placed) { // the first place isn't a movement
            h.last = h.position;
            h.velocity = {};
        }
        h.placed = true;
        ma_engine_listener_set_position(&engine, i, l.position.x, l.position.y, -l.position.z); // left-handed coordinates → miniaudio right-handed
        ma_engine_listener_set_direction(&engine, i, l.forward.x, l.forward.y, -l.forward.z);
        ma_engine_listener_set_world_up(&engine, i, l.up.x, l.up.y, -l.up.z);
        if (i >= headCount) ma_engine_listener_set_enabled(&engine, i, MA_TRUE);
    }
    for (uint32_t i = count; i < headCount; ++i) {
        heads[i].placed = false;
        ma_engine_listener_set_enabled(&engine, i, MA_FALSE);
    }
    headCount = count;
}

uint32_t Mixer::Impl::nearestHead(Vec3 position) const {
    uint32_t best = 0;
    for (uint32_t i = 1; i < headCount; ++i)
        if (distanceOf(position, heads[i].position) < distanceOf(position, heads[best].position)) best = i;
    return best;
}

void Mixer::Impl::findHead(Voice& v, bool fresh) {
    const Vec3 at = placeOf(v);
    const uint32_t best = nearestHead(at);
    if (fresh || v.head >= headCount || distanceOf(at, heads[best].position) < kNearer * distanceOf(at, heads[v.head].position)) v.head = best;
}

Vec3 Mixer::Impl::seenBy(const Head& h, Vec3 position) const {
    const Vec3 to{position.x - h.position.x, position.y - h.position.y, position.z - h.position.z};
    const auto unit = [](Vec3 a, Vec3 other) {
        const float size = lengthOf(a);
        return size > 1e-6f ? Vec3{a.x / size, a.y / size, a.z / size} : other;
    };
    const auto along = [&](Vec3 a) { return to.x * a.x + to.y * a.y + to.z * a.z; };
    const Vec3 ahead = unit(h.forward, {0.0f, 0.0f, 1.0f}), right = unit(cross(h.up, ahead), {1.0f, 0.0f, 0.0f});
    return {along(right), along(cross(ahead, right)), along(ahead)};
}

void Mixer::Impl::shape(Voice& v) {
    const EventInfo& e = events[v.event];
    const EventDef& d = e.def;
    v.shaped = e.shaped;
    v.placeGain = v.focus = 1.0f;
    v.placeLowpass = v.spread = 0.0f;
    if (!e.shaped) return; // no more, after an edit
    const Vec3 at = placeOf(v), ear = heads[v.head].position;
    const float flat = v.live ? v.live->motion.flat : 0.0f, wide = d.size > 0.0f ? widthOf(d.size, heardDistance(v)) : 0.0f;
    v.spread = std::clamp(std::max(wide, v.live ? v.live->motion.spread : 0.0f), 0.0f, 360.0f);
    v.focus = (1.0f - std::clamp(flat, 0.0f, 1.0f)) * (1.0f - v.spread / 360.0f);
    if (!v.directed || d.coneInner >= 360.0f) return;
    const float angle = 2.0f * angleTo(v.direction, {ear.x - at.x, ear.y - at.y, ear.z - at.z}); // of the cone the listener is on
    const float inner = std::max(d.coneInner, 0.0f), outer = std::max(d.coneOuter, inner);
    const float t = angle <= inner ? 0.0f : angle >= outer ? 1.0f : (angle - inner) / (outer - inner);
    v.placeGain = lerpf(1.0f, std::max(d.coneVolume, 0.0f), t);
    if (d.coneLowpass <= 0.0f || t <= 0.0f) return;
    v.placeLowpass = closing(d.coneLowpass, t);
    v.filter = true;
}

void Mixer::Impl::setWalls(Voice& v, const Occlusion& o) {
    v.occlusionTarget = std::clamp(o.blocked, 0.0f, 1.0f);
    if (v.occlusionTarget <= 0.0f) return; // it comes out from behind what is there now
    v.wallVolumeTarget = std::max(o.volume, 0.0f);
    v.wallLowpassTarget = o.lowpass > 0.0f ? std::clamp(o.lowpass, 20.0f, kOpenCutoff) : kOpenCutoff;
    if (v.occlusion <= 0.0f) {
        v.wallVolume = v.wallVolumeTarget;
        v.wallLowpass = v.wallLowpassTarget;
    } else if (!v.walls) {
        const EventDef& d = events[v.event].def;
        v.wallVolume = d.occlusionVolume;
        v.wallLowpass = d.occlusionLowpass > 0.0f ? std::clamp(d.occlusionLowpass, 20.0f, kOpenCutoff) : kOpenCutoff;
    }
    v.walls = true;
    v.filter = v.filter || (v.spatial && v.wallLowpassTarget < kOpenCutoff);
}

void Mixer::Impl::moveWalls(Voice& v, float step) {
    v.wallVolume += std::clamp(v.wallVolumeTarget - v.wallVolume, -step, step);
    if (v.wallLowpass == v.wallLowpassTarget) return;
    const float octaves = std::log2(v.wallLowpassTarget / v.wallLowpass), most = 10.0f * step; // from 20 to 20000 Hz in the whole time
    v.wallLowpass = std::fabs(octaves) <= most ? v.wallLowpassTarget : v.wallLowpass * std::exp2(std::copysign(most, octaves));
}

void Mixer::Impl::addLowpass(Layer& l, const Voice& v, float cutoff) {
    if (openLowpass(l.lpf, engine, cutoff) != MA_SUCCESS) return;
    ma_node_attach_output_bus(&l.lpf.base, 0, l.around ? static_cast<ma_node*>(&l.around->base) : wayOut(v), 0);
    ma_node_attach_output_bus(&l.sound, 0, &l.lpf.base, 0);
    l.lpf_ = true;
    l.cutoff = cutoff;
}

void Mixer::Impl::turnStreams() {
    for (auto& s : streams) {
        if (!s->around) continue;
        float gains[kMaxChannels];
        surroundGains(seenBy(heads[nearestHead(s->position)], s->position), 1.0f, s->around->channels, gains);
        s->around->turn(gains);
    }
}

void Mixer::setListener(Vec3 position, Vec3 forward) {
    const ListenerDef one{position, forward, {0.0f, 1.0f, 0.0f}};
    if (m->ready) m->setHeads(&one, 1);
}

void Mixer::setListeners(std::span<const ListenerDef> listeners) {
    if (m->ready && !listeners.empty()) m->setHeads(listeners.data(), static_cast<uint32_t>(std::min<size_t>(listeners.size(), m->desc.maxListeners)));
}

void Mixer::setDirection(Handle h, Vec3 forward) {
    Voice* const v = m->voiceOf(h);
    if (!v) return;
    v->directed = lengthOf(forward) > 1e-3f;
    v->direction = forward;
}

void Mixer::setOcclusion(Handle h, float amount) {
    Voice* const v = m->voiceOf(h);
    if (!v) return;
    if (amount > 0.0f && v->walls && v->occlusion > 0.0f) { // from a known material to what the event says, without a jump
        const EventDef& d = m->events[v->event].def;
        m->setWalls(*v, {amount, d.occlusionVolume, d.occlusionLowpass});
        return;
    }
    v->occlusionTarget = std::clamp(amount, 0.0f, 1.0f);
    if (amount > 0.0f) v->walls = false;
}

void Mixer::setOcclusion(Handle h, const Occlusion& occlusion, uint32_t listener) {
    if (Voice* const v = m->voiceOf(h); v && v->head == listener) m->setWalls(*v, occlusion);
}

} // namespace mkaudio
