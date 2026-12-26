// How a 3D sound is heard: by which listener, what is in the way, what its cone and its size make of it
#include "MixerImpl.h"

namespace mkaudio {
namespace {

constexpr float kNearer = 0.9f; // another listener takes a sound over when it is this much nearer

constexpr float kDetourEase = 0.033f; // seconds: another way is taken in a tenth of a second
constexpr double kDetourOut = 0.3;    // and this long after it isn't needed any more nothing is left of it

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

Vec3 Mixer::Impl::heardAt(const Voice& v) const {
    if (!v.detour.on) return placeOf(v);
    const Vec3 ear = heads[v.head].position, to = v.detour.toward;
    return {ear.x + to.x * v.detour.distance, ear.y + to.y * v.detour.distance, ear.z + to.z * v.detour.distance};
}

void Mixer::Impl::goRound(Voice& v, float dt) {
    const EventDef& d = events[v.event].def;
    const Vec3 at = placeOf(v);
    const Head& h = heads[v.head];
    v.room = rooms.roomOf(at);
    RoomWay way;
    const bool other = v.room != h.view.room && rooms.way(h.view, v.room, at, way);
    Voice::Detour& now = v.detour;
    if (!other && !now.on) return;
    if (!other && (!v.real || time >= now.until)) { // straight again
        now = {};
        return;
    }
    const float wall = wallCutoff(v, d);
    RoomHeard to;
    to.distance = distanceOf(at, h.position);
    to.volume = wallGain(v, d);
    to.lowpass = wall > 0.0f ? wall : kOpenCutoff;
    to.position = at;
    if (other) {
        to = heardBetween(h.position, at, to.volume, to.lowpass, way, [&](float meters) { return attenuation(d.falloff, d.minDistance, d.maxDistance, meters); });
        now.until = time + kDetourOut;
    }
    now.viaPortal = to.viaPortal;
    v.filter = v.filter || to.lowpass < 0.99f * kOpenCutoff;
    const auto toward = [&](Vec3 place) {
        const Vec3 away{place.x - h.position.x, place.y - h.position.y, place.z - h.position.z};
        const float size = lengthOf(away);
        return size > 1e-4f ? Vec3{away.x / size, away.y / size, away.z / size} : Vec3{};
    };
    if (!now.on) { // from what it was
        now.on = true;
        now.volume = wallGain(v, d);
        now.lowpass = wall > 0.0f ? wall : kOpenCutoff;
        now.distance = distanceOf(at, h.position);
        now.toward = toward(at);
    }
    const float k = v.real ? 1.0f - std::exp(-dt / kDetourEase) : 1.0f; // one that isn't heard yet is there at once
    now.volume = lerpf(now.volume, to.volume, k);
    now.lowpass = now.lowpass * std::pow(to.lowpass / now.lowpass, k);
    now.distance = lerpf(now.distance, to.distance, k);
    const Vec3 want = toward(to.position), mean{lerpf(now.toward.x, want.x, k), lerpf(now.toward.y, want.y, k), lerpf(now.toward.z, want.z, k)};
    const float size = lengthOf(mean);
    now.toward = size > 1e-3f ? Vec3{mean.x / size, mean.y / size, mean.z / size} : want;
}

float Mixer::Impl::dopplerOf(const Voice& v, const EventDef& d) const { // as miniaudio does it
    const float factor = std::max(d.doppler, 0.0f);
    const Head& h = heads[v.head];
    const Vec3 at = placeOf(v), to{h.position.x - at.x, h.position.y - at.y, h.position.z - at.z};
    const float size = lengthOf(to);
    if (factor <= 0.0f || size <= 0.0f) return 1.0f;
    constexpr float kSound = 343.3f; // m/s
    const auto along = [&](Vec3 speed) { return std::min((to.x * speed.x + to.y * speed.y + to.z * speed.z) / size, 0.9f * kSound / factor); };
    return (kSound - factor * along(h.velocity)) / (kSound - factor * along(v.velocity));
}

bool Mixer::Impl::openEars() {
    if (!desc.spatializer || surround() || desc.maxListeners > 1) return false;
    if (earsState == Ears::Unknown) {
        std::string error;
        earsState = desc.spatializer->open(ma_engine_get_sample_rate(&engine), kSpatialBlock, 2, error) ? Ears::Work : Ears::Fail;
        if (earsState == Ears::Fail) log(LogLevel::Warn, std::string(desc.spatializer->name()) + " can't give directions for headphones, sounds are panned: " + error);
    }
    return earsState == Ears::Work;
}

void Mixer::Impl::turnEars(Voice& v) {
    const uint64_t frame = engineFrame();
    if (v.earsAt == 0) {
        v.earsAt = frame + frames(0.03f); // the fade begins with the next block of the device
        eachSounding(v, frame, [&](Layer& l) {
            ma_sound_set_fade_in_pcm_frames(&l.sound, -1.0f, 0.0f, frames(0.02f));
            l.leaves = true;
        });
        return;
    }
    if (frame < v.earsAt + static_cast<uint64_t>(behind(v))) return;
    v.earsAt = 0;
    v.eared = headphones.load(std::memory_order_relaxed);
    eachLayer(v, [&](Layer& l) { // silent now
        ma_node* const before = l.lpf_ ? static_cast<ma_node*>(&l.lpf.base) : static_cast<ma_node*>(&l.sound);
        ma_node_detach_output_bus(before, 0); // waits for the audio thread
        l.ears.reset();
        if (v.eared) l.ears = openSpatial(engine, wayOut(v), *desc.spatializer, {seenBy(heads[v.head], heardAt(v)), v.focus, false});
        ma_node_attach_output_bus(before, 0, l.ears ? static_cast<ma_node*>(&l.ears->base) : wayOut(v), 0);
    });
    fadeBack(v, 0.0f);
}

void Mixer::Impl::fadeBack(Voice& v, float from) {
    const uint64_t frame = engineFrame();
    if (v.live)
        for (size_t i = 0; i < v.live->mixed; ++i)
            if (v.live->parts[i]->cutFades) schedule(v, *v.live->parts[i]); // where it is cut. fadeCuts gives it its fade again
    // An event that still fades in is as loud as it was meant to be at the end of it
    const double begun = v.startAt > 0 ? static_cast<double>(v.startAt) : static_cast<double>(frame) - (time - v.startTime) * ma_engine_get_sample_rate(&engine);
    const double rest = begun + static_cast<double>(frames(events[v.event].def.fadeIn)) - static_cast<double>(frame);
    const uint64_t length = std::max<uint64_t>(frames(0.02f), rest > 0.0 ? static_cast<uint64_t>(rest) : 0);
    eachSounding(v, frame, [&](Layer& l) { ma_sound_set_fade_in_pcm_frames(&l.sound, l.leaves ? from : 0.0f, 1.0f, length); });
    eachLayer(v, [](Layer& l) { l.leaves = false; });
}

uint32_t Mixer::Impl::nearestHead(Vec3 position) const {
    uint32_t best = 0;
    for (uint32_t i = 1; i < headCount; ++i)
        if (distanceOf(position, heads[i].position) < distanceOf(position, heads[best].position)) best = i;
    return best;
}

void Mixer::Impl::findHead(Voice& v, bool fresh) {
    const Vec3 at = placeOf(v);
    const auto far_ = [&](uint32_t head) { // through the doors, if it isn't in the same room
        RoomWay way;
        return !rooms.empty() && rooms.way(heads[head].view, rooms.roomOf(at), at, way) ? way.length : distanceOf(at, heads[head].position);
    };
    uint32_t best = 0;
    float least = far_(0);
    for (uint32_t i = 1; i < headCount; ++i)
        if (const float length = far_(i); length < least) {
            least = length;
            best = i;
        }
    if (fresh || v.head >= headCount || least < kNearer * far_(v.head)) v.head = best;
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
    if (openLowpass(l.lpf, engine, kOpenCutoff, true) != MA_SUCCESS) return; // the sound plays already: it closes from open
    l.lpf.cutoff.store(cutoff, std::memory_order_relaxed);
    ma_node_attach_output_bus(&l.lpf.base, 0, placer(l) ? placer(l) : wayOut(v), 0);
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

void Mixer::setRooms(std::vector<RoomDef> rooms, std::vector<PortalDef> portals) { m->rooms.set(std::move(rooms), std::move(portals)); }

void Mixer::setPortalOpen(std::string_view name, float open) { m->rooms.open(name, open); }

bool Mixer::setHeadphones(bool on) {
    if (!m->ready) return false;
    const bool works = on && m->openEars();
    m->headphones.store(works, std::memory_order_relaxed); // the sounds follow with the next update
    return works || !on;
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
