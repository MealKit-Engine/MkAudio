#pragma once

// A 3D sound that goes through a SpatialEffect (mkaudio/Spatializer.h): after the sound and its lowpass, before its Wire or bus. miniaudio still does distance
// and Doppler, but no panning. What comes in is collected to blocks of kSpatialBlock, so the effect sees the same whatever the device asks for
#include "mkaudio/Spatializer.h"

#include "MiniaudioConfig.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <utility>

namespace mkaudio {

// Direction, blend and cheap in one number, so the audio thread never sees half of a new direction
inline uint64_t packSource(const SpatialSource& s) {
    const float size = std::sqrt(s.direction.x * s.direction.x + s.direction.y * s.direction.y + s.direction.z * s.direction.z);
    const bool known = std::isfinite(size) && size > 1e-6f; // the listener is where the sound is: ahead
    const auto part = [&](float v, int shift) { return static_cast<uint64_t>(static_cast<uint16_t>(static_cast<int16_t>(std::lround(std::clamp(v / size, -1.0f, 1.0f) * 32767.0f)))) << shift; };
    const uint64_t direction = known ? part(s.direction.x, 0) | part(s.direction.y, 16) | part(s.direction.z, 32) : uint64_t{32767} << 32;
    const float blend = std::isfinite(s.blend) ? std::clamp(s.blend, 0.0f, 1.0f) : 1.0f;
    return direction | static_cast<uint64_t>(std::lround(blend * 32767.0f)) << 48 | (s.cheap ? uint64_t{1} << 63 : 0);
}
inline SpatialSource unpackSource(uint64_t packed) {
    const auto part = [&](int shift) { return static_cast<float>(static_cast<int16_t>(static_cast<uint16_t>(packed >> shift))) / 32767.0f; };
    SpatialSource s;
    s.direction = {part(0), part(16), part(32)};
    const float size = std::sqrt(s.direction.x * s.direction.x + s.direction.y * s.direction.y + s.direction.z * s.direction.z);
    s.direction = {s.direction.x / size, s.direction.y / size, s.direction.z / size};
    s.blend = static_cast<float>((packed >> 48) & 0x7FFF) / 32767.0f;
    s.cheap = (packed >> 63) != 0;
    return s;
}

struct SpatialNode {
    ma_node_base base; // first member: miniaudio casts the ma_node* to it
    std::atomic<uint64_t> source{packSource({})};
    std::atomic<uint32_t> silent{0}; // frames since something came in. The last of the sound is out after drained()
    std::unique_ptr<SpatialEffect> effect;
    bool made = false; // main thread
    // audio thread only
    float mono[kSpatialBlock] = {}, left[kSpatialBlock] = {}, right[kSpatialBlock] = {};
    uint32_t at = 0;

    SpatialNode() = default;
    SpatialNode(const SpatialNode&) = delete;
    SpatialNode& operator=(const SpatialNode&) = delete;
    ~SpatialNode() {
        if (made) ma_node_uninit(&base, nullptr); // the audio thread is done with it after this
    }
    void turn(const SpatialSource& s) { source.store(packSource(s), std::memory_order_relaxed); }
    bool drained() const { return silent.load(std::memory_order_relaxed) >= 3 * kSpatialBlock; } // the block it waits in, and what the ears add
};

namespace detail {

inline std::atomic<uint32_t> g_spatialsMade{0};
constexpr float kNothing = 1e-7f; // -140 dB. A lowpass before it never comes to 0 by itself

inline void spatialProcess(ma_node* node, const float** in, ma_uint32* framesIn, float** out, ma_uint32* framesOut) {
    SpatialNode& n = *reinterpret_cast<SpatialNode*>(node);
    const ma_uint32 frames = std::min(*framesIn, *framesOut);
    const float* from = in[0];
    float* to = out[0];
    uint32_t silent = n.silent.load(std::memory_order_relaxed);
    for (ma_uint32 f = 0; f < frames; ++f, from += 2, to += 2) {
        to[0] = n.left[n.at];
        to[1] = n.right[n.at];
        n.mono[n.at] = 0.5f * (from[0] + from[1]);
        silent = std::fabs(from[0]) < kNothing && std::fabs(from[1]) < kNothing ? std::min(silent + 1, 1u << 20) : 0;
        if (++n.at < kSpatialBlock) continue;
        n.at = 0;
        float* const ears[] = {n.left, n.right};
        n.effect->process(n.mono, ears, kSpatialBlock, unpackSource(n.source.load(std::memory_order_relaxed)));
    }
    n.silent.store(silent, std::memory_order_relaxed);
    *framesIn = *framesOut = frames;
}
// It goes on after the sound has ended, with silence, so that the last block comes out. Not MA_NODE_FLAG_ALLOW_NULL_INPUT: see Tap.cpp
inline ma_node_vtable g_spatialVtable = {spatialProcess, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

} // namespace detail

inline uint32_t spatialsMade() { return detail::g_spatialsMade.load(std::memory_order_relaxed); } // since the start (a test: panning makes none)

// Attached to `to`, only in stereo. first: where the sound is now. null: it is panned
inline std::unique_ptr<SpatialNode> openSpatial(ma_engine& engine, ma_node* to, Spatializer& spatializer, const SpatialSource& first) {
    const ma_uint32 channels = ma_engine_get_channels(&engine);
    if (channels != 2) return nullptr;
    auto n = std::make_unique<SpatialNode>();
    n->effect = spatializer.create();
    if (!n->effect) return nullptr;
    n->turn(first);
    ma_node_config config = ma_node_config_init();
    config.vtable = &detail::g_spatialVtable;
    config.pInputChannels = &channels;
    config.pOutputChannels = &channels;
    if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &n->base) != MA_SUCCESS) return nullptr;
    n->made = true;
    detail::g_spatialsMade.fetch_add(1, std::memory_order_relaxed);
    ma_node_attach_output_bus(&n->base, 0, to, 0);
    return n;
}

} // namespace mkaudio
