#include "Surround.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace mkaudio {
namespace {

std::atomic<uint32_t> g_made{0};

struct Speaker {
    float angle; // degrees, 0 = ahead, clockwise
    uint32_t channel;
};
constexpr Speaker kFive[] = {{-110.0f, 4}, {-30.0f, 0}, {0.0f, 2}, {30.0f, 1}, {110.0f, 5}};
constexpr Speaker kSeven[] = {{-150.0f, 4}, {-90.0f, 6}, {-30.0f, 0}, {0.0f, 2}, {30.0f, 1}, {90.0f, 7}, {150.0f, 5}};
constexpr float kPower = 0.5f; // of all speakers together

void surroundProcess(ma_node* node, const float** in, ma_uint32*, float** out, ma_uint32* frames) {
    SurroundNode& n = *reinterpret_cast<SurroundNode*>(node);
    const uint32_t channels = n.channels;
    float want[kMaxChannels] = {}, step[kMaxChannels] = {};
    for (uint32_t c = 0; c < channels; ++c) {
        want[c] = n.want[c].load(std::memory_order_relaxed);
        if (n.fresh) n.now[c] = want[c];
        step[c] = *frames > 0 ? (want[c] - n.now[c]) / static_cast<float>(*frames) : 0.0f;
    }
    n.fresh = false;
    const float* from = in[0];
    float* to = out[0];
    for (ma_uint32 f = 0; f < *frames; ++f, from += channels, to += channels) {
        const float mono = (from[0] + from[1]) * 0.5f;
        for (uint32_t c = 0; c < channels; ++c) {
            n.now[c] += step[c];
            to[c] = mono * n.now[c];
        }
    }
    std::copy(want, want + channels, n.now); // no rounding error piles up
}
ma_node_vtable g_surroundVtable = {surroundProcess, nullptr, 1, 1, 0};

} // namespace

void surroundGains(Vec3 to, float focus, uint32_t channels, float (&gains)[kMaxChannels]) {
    std::fill(std::begin(gains), std::end(gains), 0.0f);
    const std::span<const Speaker> ring = channels == 8 ? std::span<const Speaker>(kSeven) : std::span<const Speaker>(kFive);
    const float flat = std::sqrt(to.x * to.x + to.z * to.z), size = std::sqrt(flat * flat + to.y * to.y);
    // What comes from above or below, or from the listener itself, has no speaker of its own
    const float from = size > 1e-4f ? std::clamp(focus, 0.0f, 1.0f) * flat / size : 0.0f, around = (1.0f - from) / static_cast<float>(ring.size());
    const float angle = std::atan2(to.x, to.z) * 57.29578f;
    for (size_t i = 0; i < ring.size(); ++i) {
        const Speaker &left = ring[i], &right = ring[(i + 1) % ring.size()];
        const auto past = [&](float a) { return a < left.angle ? a + 360.0f - left.angle : a - left.angle; };
        const float at = past(angle), wide = past(right.angle);
        if (at > wide) continue; // between two others. The far end counts: a hair before a speaker rounds to being at it
        const float t = at / wide * 1.5707963f;
        gains[left.channel] = std::cos(t);
        gains[right.channel] = std::sin(t);
        break;
    }
    for (const Speaker& s : ring) gains[s.channel] = std::sqrt(kPower * (from * gains[s.channel] * gains[s.channel] + around));
}

uint32_t surroundsMade() { return g_made.load(std::memory_order_relaxed); }

SurroundNode::~SurroundNode() {
    if (made) ma_node_uninit(&base, nullptr);
}

void SurroundNode::turn(const float (&gains)[kMaxChannels]) {
    for (uint32_t c = 0; c < channels; ++c) want[c].store(gains[c], std::memory_order_relaxed);
}

std::unique_ptr<SurroundNode> openSurround(ma_engine& engine, ma_node* to) {
    auto n = std::make_unique<SurroundNode>();
    n->channels = ma_engine_get_channels(&engine);
    ma_node_config config = ma_node_config_init();
    config.vtable = &g_surroundVtable;
    config.pInputChannels = &n->channels;
    config.pOutputChannels = &n->channels;
    if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &n->base) != MA_SUCCESS) return nullptr;
    n->made = true;
    g_made.fetch_add(1, std::memory_order_relaxed);
    ma_node_attach_output_bus(&n->base, 0, to, 0);
    return n;
}

} // namespace mkaudio
