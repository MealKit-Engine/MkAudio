// Rooms and portals by themselves (src/Rooms.h), and the node of the headphones (src/SpatialNode.h)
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
}
