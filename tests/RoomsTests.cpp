// Rooms and portals by themselves (src/Rooms.h), the node of the headphones (src/SpatialNode.h), and both in the mixer
#include "../src/Rooms.h"
#include "../src/SpatialNode.h"
#include "TestKit.h"

#include <memory>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

RoomDef box(const char* name, Vec3 center, Vec3 half) {
    RoomDef r;
    r.name = name;
    r.center = center;
    r.half = half;
    return r;
}
// An opening in a wall across x
PortalDef door(const char* name, Vec3 center, float halfWidth = 0.5f, float open = 1.0f) {
    PortalDef p;
    p.name = name;
    p.center = center;
    p.right = {0.0f, 0.0f, 1.0f};
    p.halfWidth = halfWidth;
    p.open = open;
    return p;
}
float byDistance(float meters) { return 1.0f / std::fmax(meters, 1.0f); }

void testPlaces() {
    Rooms r;
    CHECK(r.empty() && r.roomOf({1.0f, 2.0f, 3.0f}) == 0);
    RoomDef turned = box("turned", {100.0f, 0.0f, 0.0f}, {10.0f, 1.0f, 1.0f});
    turned.rotation = {0.0f, 0.70710678f, 0.0f, 0.70710678f}; // a quarter around y
    r.set({box("hall", {}, {10.0f, 5.0f, 10.0f}), box("closet", {8.0f, 0.0f, 8.0f}, {1.0f, 1.0f, 1.0f}), box("hall", {15.0f, 0.0f, 0.0f}, {5.0f, 5.0f, 2.0f}), turned}, {});
    CHECK(!r.empty() && r.name(r.roomOf({})) == "hall" && r.name(r.roomOf({8.0f, 0.0f, 8.0f})) == "closet" && r.roomOf({16.0f, 0.0f, 0.0f}) == r.roomOf({}));
    CHECK(r.roomOf({0.0f, 50.0f, 0.0f}) == 0 && r.name(0).empty() && r.name(99).empty());
    CHECK(r.name(r.roomOf({100.0f, 0.0f, 9.0f})) == "turned" && r.roomOf({109.0f, 0.0f, 0.0f}) == 0);
}

void testWay() {
    Rooms r;
    r.set({box("a", {-10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f}), box("b", {10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f})}, {door("door", {})});
    RoomView view;
    RoomWay w;
    r.look(view, {-5.0f, 0.0f, 0.0f});
    const uint32_t b = r.roomOf({5.0f, 0.0f, 0.0f});
    CHECK(r.way(view, b, {5.0f, 0.0f, 0.0f}, w) && closeTo(w.length, 10.0, 1e-3) && closeTo(w.bend, 0.0, 0.1) && closeTo(w.volume(), 1.0, 1e-3) && closeTo(w.lowpass(), 20000.0, 50.0));
    CHECK(!r.way(view, view.room, {-3.0f, 0.0f, 0.0f}, w));
    CHECK(r.way(view, b, {4.0f, 0.0f, 9.0f}, w) && w.length > 12.7f && w.bend > 30.0f && w.toward.x > 0.99f && w.volume() < 0.95f && w.lowpass() < 15000.0f); // around the corner
    CHECK(!r.way(view, 0, {0.0f, 100.0f, 0.0f}, w)); // nothing leads out
    r.open("door", 0.0f);
    r.look(view, {-5.0f, 0.0f, 0.0f});
    CHECK(!r.way(view, b, {5.0f, 0.0f, 0.0f}, w));
    r.open("door", 0.5f);
    r.look(view, {-5.0f, 0.0f, 0.0f});
    CHECK(r.way(view, b, {5.0f, 0.0f, 0.0f}, w) && closeTo(w.volume(), 0.5, 1e-3));

    const uint32_t before = view.searches;
    for (int i = 0; i < 100; ++i) r.look(view, {-5.0f + 0.002f * static_cast<float>(i), 0.0f, 0.0f});
    r.open("door", 0.5f); // as it was
    r.open("window", 1.0f);
    r.look(view, {-5.0f, 0.0f, 0.0f});
    CHECK(view.searches == before);
    r.look(view, {-4.0f, 0.0f, 0.0f});
    CHECK(view.searches == before + 1);
}

void testManyWays() {
    Rooms r;
    const RoomDef a = box("a", {-10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f}), b = box("b", {10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f});
    RoomView view;
    RoomWay w;
    // Two doors: the near one is closed
    r.set({a, b}, {door("near", {}, 0.5f, 0.0f), door("far", {0.0f, 0.0f, 8.0f})});
    r.look(view, {-5.0f, 0.0f, 0.0f});
    CHECK(r.way(view, r.roomOf({5.0f, 0.0f, 0.0f}), {5.0f, 0.0f, 0.0f}, w) && w.portal == 1 && w.length > 17.0f);
    r.open("near", 1.0f);
    r.look(view, {-5.0f, 0.0f, 0.0f});
    CHECK(r.way(view, r.roomOf({5.0f, 0.0f, 0.0f}), {5.0f, 0.0f, 0.0f}, w) && w.portal == 0 && closeTo(w.length, 10.0, 1e-3));
    // Through a room between
    r.set({a, box("mid", {2.0f, 0.0f, 0.0f}, {2.0f, 5.0f, 10.0f}), box("b", {14.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f})}, {door("in", {}), door("out", {4.0f, 0.0f, 0.0f}, 0.5f, 0.5f)});
    r.look(view, {-5.0f, 0.0f, 0.0f});
    CHECK(r.way(view, r.roomOf({9.0f, 0.0f, 0.0f}), {9.0f, 0.0f, 0.0f}, w) && closeTo(w.length, 14.0, 1e-2) && closeTo(w.open, 0.5, 1e-3) && w.bend < 1.0f && w.portal == 0);
    // One that joins a room with itself leads nowhere, and takes nothing away from the others
    r.set({a, b}, {door("inside", {-7.0f, 0.0f, 0.0f}), door("door", {})});
    CHECK(r.joined(0).a == r.joined(0).b && r.joined(1).a != r.joined(1).b && r.joined(9).a == r.joined(9).b);
    r.look(view, {-9.0f, 0.0f, 0.0f});
    CHECK(r.way(view, r.roomOf({5.0f, 0.0f, 0.0f}), {5.0f, 0.0f, 0.0f}, w) && w.portal == 1);
    // Out into the open, and a longer chain than is followed
    std::vector<RoomDef> row;
    std::vector<PortalDef> doors;
    for (int i = 0; i < 12; ++i) {
        row.push_back(box(("r" + std::to_string(i)).c_str(), {2.0f + 4.0f * static_cast<float>(i), 0.0f, 0.0f}, {2.0f, 2.0f, 2.0f}));
        doors.push_back(door("d", {4.0f * static_cast<float>(i + 1), 0.0f, 0.0f}));
    }
    r.set(row, doors);
    r.look(view, {2.0f, 0.0f, 0.0f});
    CHECK(r.way(view, r.roomOf({30.0f, 0.0f, 0.0f}), {30.0f, 0.0f, 0.0f}, w) && closeTo(w.length, 28.0, 0.01));
    CHECK(!r.way(view, r.roomOf({46.0f, 0.0f, 0.0f}), {46.0f, 0.0f, 0.0f}, w));
    r.look(view, {46.0f, 0.0f, 0.0f});
    CHECK(r.way(view, 0, {55.0f, 0.0f, 0.0f}, w) && closeTo(w.length, 9.0, 0.01));
}

void testWalkThrough() { // in steps of a cm, straight and to a sound beside the door: nothing jumps
    Rooms r;
    r.set({box("a", {-10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f}), box("b", {10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f})}, {door("door", {})});
    for (const Vec3 source : {Vec3{6.0f, 0.0f, 0.0f}, Vec3{5.0f, 0.0f, 4.0f}}) {
        RoomView view;
        float last = 0.0f, most = 0.0f;
        for (int i = 0; i < 600; ++i) {
            const Vec3 ear{-3.0f + 0.01f * static_cast<float>(i), 0.0f, 0.2f};
            r.look(view, ear);
            const uint32_t room = r.roomOf(source);
            RoomWay w;
            float volume = 0.0f;
            if (room == view.room) {
                volume = byDistance(std::sqrt((source.x - ear.x) * (source.x - ear.x) + (source.z - ear.z) * (source.z - ear.z)));
            } else {
                CHECK(r.way(view, room, source, w));
                volume = w.volume() * byDistance(w.length);
            }
            if (i > 0) most = std::fmax(most, std::fabs(20.0f * std::log10(volume / last)));
            last = volume;
        }
        CHECK(most < 0.5f);
    }
}

void testHeard() {
    RoomWay w;
    w.length = 10.0f;
    w.toward = {1.0f, 0.0f, 0.0f};
    const Vec3 ear{1.0f, 0.0f, 0.0f}, source{1.0f, 0.0f, 8.0f};
    RoomHeard h = heardBetween(ear, source, 0.0f, 500.0f, w, byDistance);
    CHECK(h.viaPortal && h.distance == 10.0f && h.volume == 1.0f && closeTo(h.position.x, 11.0, 1e-3) && closeTo(h.position.z, 0.0, 1e-3));
    h = heardBetween(ear, source, 1.0f, 500.0f, w, byDistance);
    CHECK(!h.viaPortal && h.distance == 8.0f && h.lowpass == 500.0f && h.position.x > 1.0f && h.position.z > h.position.x - ear.x); // between both, nearer to the louder one
    w.length = 8.0f;
    CHECK(heardBetween(ear, source, 1.0f, 500.0f, w, byDistance).viaPortal); // as loud: the way
    w.open = 0.0f;
    h = heardBetween(ear, source, 0.0f, 500.0f, w, byDistance);
    CHECK(std::isfinite(h.position.x) && std::isfinite(h.position.z));
    CHECK(std::isfinite(heardBetween(ear, ear, 1.0f, 500.0f, w, byDistance).position.x));
}

void testOdd() { // whatever a level says: no crash, no endless numbers
    Rooms r;
    PortalDef flat = door("flat", {});
    flat.right = flat.up = {};
    const PortalDef lost = door("lost", {NAN, 0.0f, 0.0f});
    RoomDef still = box("still", {}, {});
    still.rotation = {0.0f, 0.0f, 0.0f, 0.0f};
    std::vector<PortalDef> doors{flat, lost};
    for (int i = 0; i < 100; ++i) doors.push_back(door("many", {0.0f, 0.0f, static_cast<float>(i % 10)}));
    r.set({box("a", {-10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f}), box("b", {10.0f, 0.0f, 0.0f}, {-10.0f, 5.0f, 10.0f}), still, box("", {0.0f, 20.0f, 0.0f}, {1.0f, 1.0f, 1.0f}), box("bad", {INFINITY, 0.0f, 0.0f}, {})}, doors);
    RoomView view;
    RoomWay w;
    r.look(view, {-0.001f, 0.0f, 0.0f});
    CHECK(r.roomOf({0.0f, 20.0f, 0.0f}) == 0);
    CHECK(r.way(view, r.roomOf({5.0f, 0.0f, 0.0f}), {5.0f, 0.0f, 0.0f}, w) && std::isfinite(w.length) && std::isfinite(w.bend) && std::isfinite(w.toward.x));
    r.open("lost", NAN);
    r.set({}, {});
    r.look(view, {});
    CHECK(r.empty() && !r.way(view, 1, {}, w));
}

void testPacked() {
    for (const Vec3 d : {Vec3{0.0f, 0.0f, 1.0f}, Vec3{-3.0f, 4.0f, 0.0f}, Vec3{0.1f, -0.2f, -0.3f}}) {
        const float size = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
        for (const float blend : {0.0f, 0.4f, 1.0f})
            for (const bool cheap : {false, true}) {
                const SpatialSource s = unpackSource(packSource({d, blend, cheap}));
                CHECK(closeTo(s.direction.x, d.x / size, 1e-4) && closeTo(s.direction.y, d.y / size, 1e-4) && closeTo(s.direction.z, d.z / size, 1e-4) && closeTo(s.blend, blend, 1e-4) && s.cheap == cheap);
            }
    }
    CHECK(unpackSource(packSource({{0.0f, 0.0f, 0.0f}, 1.0f, false})).direction.z == 1.0f); // the listener is in it
}

// Left ear only from the left, and it notes what it is called with
struct Ears final : Spatializer {
    bool good = true;
    uint32_t wrongSize = 0;
    struct One final : SpatialEffect {
        Ears& all;
        explicit One(Ears& e) : all(e) {}
        void process(const float* mono, float* const* out, uint32_t frames, const SpatialSource& s) noexcept override {
            if (frames != kSpatialBlock) ++all.wrongSize;
            for (uint32_t i = 0; i < frames; ++i) {
                out[0][i] = s.direction.x < 0.0f ? mono[i] : 0.0f;
                out[1][i] = s.direction.x < 0.0f ? 0.0f : mono[i];
            }
        }
        void reset() noexcept override {}
    };
    const char* name() const override { return "test"; }
    bool open(uint32_t, uint32_t, uint32_t, std::string&) override { return good; }
    std::unique_ptr<SpatialEffect> create() override { return good ? std::make_unique<One>(*this) : nullptr; }
};

void testNode() { // whatever is asked for at once: the same sound, a block later
    std::vector<float> samples(8000);
    for (size_t i = 0; i < samples.size(); ++i) samples[i] = 0.5f * std::sin(static_cast<float>(i) * 0.05f) + 0.1f;
    for (const ma_uint32 step : {64u, 480u, 5000u}) {
        ma_engine_config config = ma_engine_config_init();
        config.noDevice = MA_TRUE;
        config.channels = 2;
        config.sampleRate = 48000;
        ma_engine engine;
        CHECK(ma_engine_init(&config, &engine) == MA_SUCCESS);
        Ears ears;
        const uint32_t before = spatialsMade();
        ears.good = false;
        CHECK(!openSpatial(engine, ma_engine_get_endpoint(&engine), ears, {}) && spatialsMade() == before);
        ears.good = true;
        std::unique_ptr<SpatialNode> node = openSpatial(engine, ma_engine_get_endpoint(&engine), ears, {{-1.0f, 0.0f, 0.0f}, 1.0f, false});
        CHECK(node && spatialsMade() == before + 1);
        ma_audio_buffer_config source = ma_audio_buffer_config_init(ma_format_f32, 1, samples.size(), samples.data(), nullptr);
        source.sampleRate = 48000;
        ma_audio_buffer buffer;
        CHECK(ma_audio_buffer_init(&source, &buffer) == MA_SUCCESS);
        ma_sound sound;
        CHECK(ma_sound_init_from_data_source(&engine, &buffer, MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH, nullptr, &sound) == MA_SUCCESS);
        if (node) ma_node_attach_output_bus(&sound, 0, &node->base, 0);
        ma_sound_start(&sound);
        std::vector<float> out;
        while (out.size() < 2 * 15000) {
            std::vector<float> some(2 * step);
            ma_uint64 got = 0;
            ma_engine_read_pcm_frames(&engine, some.data(), step, &got);
            CHECK(got == step);
            if (got == 0) break;
            out.insert(out.end(), some.begin(), some.end());
        }
        float off = 0.0f, right = 0.0f;
        for (size_t i = 0; i < 15000 && 2 * i + 1 < out.size(); ++i) {
            const float want = i >= kSpatialBlock && i - kSpatialBlock < samples.size() ? samples[i - kSpatialBlock] : 0.0f; // to the last one, though the sound ended
            off = std::fmax(off, std::fabs(out[2 * i] - want));
            right = std::fmax(right, std::fabs(out[2 * i + 1]));
        }
        CHECK(off < 1e-4f && right == 0.0f && ears.wrongSize == 0 && node && node->drained());
        ma_sound_uninit(&sound);
        ma_audio_buffer_uninit(&buffer);
        node.reset();
        ma_engine_uninit(&engine);
    }
}

// ---------------------------------------------------------------- In the mixer
const std::string kHum = "mkaudio_r_hum.wav";

EventDef hum(const char* name) { // 20 m away it is silent
    EventDef e = event(name, kHum);
    e.spatial = e.loop = true;
    e.minDistance = 1.0f;
    e.maxDistance = 20.0f;
    e.occlusionVolume = 0.0f;
    return e;
}
std::vector<RoomDef> twoRooms() { return {box("a", {-10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f}), box("b", {10.0f, 0.0f, 0.0f}, {10.0f, 5.0f, 10.0f})}; }
VoiceInfo one(const Mixer& m) {
    std::vector<VoiceInfo> all;
    m.voices(all);
    CHECK(all.size() == 1);
    return all.empty() ? VoiceInfo{} : all[0];
}
struct Stereo {
    std::vector<float> left, right;
};
template <class Each>
Stereo run(Mixer& m, double seconds, Each&& each) {
    Stereo out;
    std::vector<float> block(960);
    for (int i = 0; i < static_cast<int>(seconds * 100.0 + 0.5); ++i) {
        each(i);
        m.update(0.01);
        CHECK(m.render(block.data(), 480) == 480);
        for (size_t f = 0; f < 480; ++f) {
            out.left.push_back(block[2 * f]);
            out.right.push_back(block[2 * f + 1]);
        }
    }
    return out;
}
Stereo run(Mixer& m, double seconds) { return run(m, seconds, [](int) {}); }

void testRoomsMixed() {
    Quiet q;
    Mixer& m = q.mixer;
    m.setEvents({hum("hum")});
    m.setRooms(twoRooms(), {door("door", {})});
    m.setListener({-5.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    Handle h = m.play("hum", {5.0f, 0.0f, 6.0f});
    run(m, 0.3);
    VoiceInfo v = one(m);
    CHECK(v.room == "b" && !v.viaPortal && closeTo(v.distance, 11.66, 0.05)); // nobody said that there is a wall
    m.setOcclusion(h, 1.0f);
    run(m, 0.5);
    v = one(m);
    CHECK(v.viaPortal && closeTo(v.distance, 12.45, 0.2) && v.audibility > 0.2f && v.position.z == 6.0f);
    Stereo s = run(m, 0.2);
    CHECK(closeTo(peakOf(s.left, 0.0, 0.2) / peakOf(s.right, 0.0, 0.2), 1.0, 0.3)); // out of the door, which is ahead
    m.setPortalOpen("door", 0.0f);
    run(m, 0.5);
    v = one(m);
    CHECK(!v.viaPortal && v.virtualVoice && v.audibility < 0.002f);
    m.setPortalOpen("door", 1.0f);
    run(m, 0.05);
    CHECK(one(m).viaPortal && !one(m).virtualVoice);
    m.setRooms({}, {});
    run(m, 0.5);
    v = one(m);
    CHECK(v.room.empty() && !v.viaPortal && closeTo(v.distance, 11.66, 0.05));
    m.stopAll();

    // Its pitch is that of the real movement, also around the corner
    EventDef fast = hum("fast");
    fast.doppler = 1.0f;
    fast.maxDistance = 60.0f;
    m.setEvents({fast});
    m.setRooms(twoRooms(), {door("door", {0.0f, 0.0f, 9.0f})});
    m.setListener({-2.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    h = m.play("fast", {1.0f, 0.0f, 0.0f});
    m.setOcclusion(h, 1.0f);
    s = run(m, 0.6, [&](int i) { m.setPosition(h, {1.0f + 0.15f * static_cast<float>(i), 0.0f, 0.0f}); }); // away at 15 m/s
    CHECK(one(m).viaPortal && closeTo(hzOf(s.left, 0.3, 0.55), 440.0 * 343.3 / 358.3, 3.0));

    // The same room, or none: not one sample changes
    std::vector<float> out[3];
    for (int i = 0; i < 3; ++i) {
        Quiet p;
        p.mixer.setEvents({hum("hum")});
        if (i == 1) p.mixer.setRooms({box("all", {}, {50.0f, 50.0f, 50.0f})}, {door("door", {})});
        if (i == 2) p.mixer.setRooms({box("elsewhere", {500.0f, 0.0f, 0.0f}, {5.0f, 5.0f, 5.0f})}, {});
        const Handle there = p.mixer.play("hum", {2.0f, 0.0f, 4.0f});
        out[i] = run(p.mixer, 0.4, [&](int k) {
                     if (k == 10) p.mixer.setPosition(there, {-3.0f, 0.0f, 4.0f});
                     if (k == 20) p.mixer.setOcclusion(there, 0.5f);
                 }).left;
    }
    CHECK(out[0] == out[1] && out[0] == out[2]);
}

void testHeadphones() {
    const auto open = [](Mixer& m, std::shared_ptr<Spatializer> ears, std::vector<std::string>* log = nullptr, Speakers speakers = Speakers::Stereo, uint32_t listeners = 1) {
        Desc desc;
        desc.noDevice = true;
        desc.seed = 5;
        desc.spatializer = std::move(ears);
        desc.speakers = speakers;
        desc.maxListeners = listeners;
        if (log) desc.log = [log](LogLevel, const std::string& text) { log->push_back(text); };
        CHECK(m.init(desc));
        m.setListener({}, {0.0f, 0.0f, 1.0f});
    };
    const uint32_t made = spatialsMade();
    { // it can't
        Mixer none, many, wide, broken;
        open(none, nullptr);
        CHECK(!none.setHeadphones(true) && none.setHeadphones(false));
        open(many, std::make_shared<Ears>(), nullptr, Speakers::Stereo, 2);
        open(wide, std::make_shared<Ears>(), nullptr, Speakers::Surround51);
        CHECK(!many.setHeadphones(true) && !wide.setHeadphones(true));
        auto bad = std::make_shared<Ears>();
        bad->good = false;
        std::vector<std::string> log;
        open(broken, bad, &log);
        CHECK(!broken.setHeadphones(true) && !broken.setHeadphones(true) && log.size() == 1);
        broken.setEvents({hum("hum")});
        broken.play("hum", {0.0f, 0.0f, 3.0f});
        CHECK(peakOf(run(broken, 0.2).left, 0.1, 0.2) > 0.1f && spatialsMade() == made);
    }
    EventDef flat = hum("flat"), beep = hum("beep"), wired = hum("wired"), parts = hum("parts");
    beep.loop = false;
    beep.clips[0].file = "mkaudio_r_beep.wav";
    EffectDef eq;
    eq.id = "eq";
    wired.effects = {eq};
    ParamDef p;
    p.name = "p";
    parts.params = {p};
    const std::vector<EventDef> events{hum("hum"), flat, beep, wired, parts};
    for (const char* name : {"hum", "wired", "parts"}) { // on and off while it plays
        Mixer m;
        auto ears = std::make_shared<Ears>();
        open(m, ears);
        m.setEvents(events);
        const uint32_t before = spatialsMade();
        m.play(name, {1.0f, 0.0f, 3.0f});
        CHECK(m.setHeadphones(true) && m.setHeadphones(false));
        const Stereo s = run(m, 1.2, [&](int i) {
            if (i == 40) CHECK(m.setHeadphones(true));
            if (i == 80) CHECK(m.setHeadphones(false));
        });
        CHECK(spatialsMade() == before + 1 && ears->wrongSize == 0);
        CHECK(peakOf(s.left, 0.2, 0.4) > 0.05f && peakOf(s.left, 0.5, 0.8) < 1e-4f && peakOf(s.right, 0.5, 0.8) > 0.1f && peakOf(s.left, 0.9, 1.2) > 0.05f);
        float step = 0.0f;
        for (size_t i = 480; i < s.right.size(); ++i) step = std::fmax(step, std::fmax(std::fabs(s.right[i] - s.right[i - 1]), std::fabs(s.left[i] - s.left[i - 1])));
        CHECK(step < 0.05f); // no click
    }
    for (const float at : {0.405f, 0.41f, 0.415f, 0.425f}) // a part that begins just while it changes, and one where it is turned off again at once
        for (const bool back : {false, true}) {
            Mixer m;
            open(m, std::make_shared<Ears>());
            EventDef late = hum("late");
            late.loop = false;
            late.container = Container::Layer;
            NodeDef part;
            part.id = "part";
            part.clip = late.clips[0];
            part.at = at;
            late.nodes = {part};
            late.clips.clear();
            m.setEvents({late});
            m.play("late", {1.0f, 0.0f, 3.0f});
            const Stereo s = run(m, 0.6, [&](int i) {
                if (i == 40) CHECK(m.setHeadphones(true));
                if (i == 42 && back) CHECK(m.setHeadphones(false));
            });
            float step = 0.0f;
            for (size_t i = 1; i < s.right.size(); ++i) step = std::fmax(step, std::fabs(s.right[i] - s.right[i - 1]));
            CHECK(step < 0.05f && peakOf(s.right, 0.0, 0.4) == 0.0f && peakOf(s.right, 0.5, 0.6) > 0.05f);
        }
    Mixer m;
    open(m, std::make_shared<Ears>());
    m.setEvents(events);
    CHECK(m.setHeadphones(true));
    const uint32_t before = spatialsMade();
    m.play2D("flat");
    run(m, 0.1);
    CHECK(spatialsMade() == before); // only with a place
    m.stopAll();
    run(m, 0.1);
    m.play("beep", {1.0f, 0.0f, 0.0f});
    const Stereo s = run(m, 0.3);
    size_t last = 0;
    for (size_t i = 0; i < s.right.size(); ++i)
        if (std::fabs(s.right[i]) > 1e-6f) last = i;
    std::vector<VoiceInfo> all;
    m.voices(all);
    CHECK(last + 10 > 4800 + kSpatialBlock && last < 4800 + 2 * kSpatialBlock && all.empty() && peakOf(s.left, 0.02, 0.3) == 0.0f); // to its end
}

} // namespace

// Called by main() of MixerTests.cpp
void roomsTests() {
    testPlaces();
    testWay();
    testManyWays();
    testWalkThrough();
    testHeard();
    testOdd();
    testPacked();
    testNode();
    CHECK(writeWav(kHum, 0.5, 440.0) && writeWav("mkaudio_r_beep.wav", 0.1, 440.0));
    testRoomsMixed();
    testHeadphones();
    std::remove(kHum.c_str());
    std::remove("mkaudio_r_beep.wav");
}
