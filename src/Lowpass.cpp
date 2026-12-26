#include "Lowpass.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace mkaudio {
namespace {

float warped(float cutoff, uint32_t rate) {
    const float hz = std::clamp(cutoff, 1.0f, 0.45f * static_cast<float>(rate));
    return std::tan(3.14159265f * hz / static_cast<float>(rate));
}

void glide(LowpassNode& n, const float* in, float* out, ma_uint32 frames) {
    if (frames == 0) return;
    const float cutoff = n.cutoff.load(std::memory_order_relaxed);
    const bool moves = cutoff != n.applied;
    const float want = moves ? warped(cutoff, n.rate) : n.g, step = (want - n.g) / static_cast<float>(frames);
    n.applied = cutoff;
    if (!std::exchange(n.begun, true)) std::copy(in, in + n.channels, n.low); // as if its first sample had been there all along
    float a1 = 0.0f, a2 = 0.0f, a3 = 0.0f;
    for (ma_uint32 f = 0; f < frames; ++f, in += n.channels, out += n.channels) {
        if (moves || f == 0) {
            n.g = f + 1 == frames ? want : n.g + step;
            a1 = 1.0f / (1.0f + n.g * (n.g + 1.41421356f)); // Butterworth
            a2 = n.g * a1;
            a3 = n.g * a2;
        }
        for (uint32_t c = 0; c < n.channels; ++c) {
            const float high = in[c] - n.low[c], b = a1 * n.band[c] + a2 * high, l = n.low[c] + a2 * n.band[c] + a3 * high;
            n.band[c] = 2.0f * b - n.band[c];
            n.low[c] = 2.0f * l - n.low[c];
            out[c] = l;
        }
    }
}

void lowpassProcess(ma_node* node, const float** in, ma_uint32*, float** out, ma_uint32* frames) {
    LowpassNode& n = *reinterpret_cast<LowpassNode*>(node);
    if (n.smooth) {
        glide(n, in[0], out[0], *frames);
        return;
    }
    if (const float cutoff = n.cutoff.load(std::memory_order_relaxed); cutoff != n.applied) {
        n.applied = cutoff;
        const ma_lpf_config config = ma_lpf_config_init(ma_format_f32, n.channels, n.rate, static_cast<double>(cutoff), 2);
        ma_lpf_reinit(&config, &n.filter); // keeps what the filter remembers, allocates nothing
    }
    ma_lpf_process_pcm_frames(&n.filter, out[0], in[0], *frames);
}
ma_node_vtable g_lowpassVtable = {lowpassProcess, nullptr, 1, 1, 0};

} // namespace

ma_result openLowpass(LowpassNode& n, ma_engine& engine, float cutoff, bool smooth) {
    n.channels = ma_engine_get_channels(&engine);
    n.rate = ma_engine_get_sample_rate(&engine);
    n.applied = cutoff;
    n.cutoff.store(cutoff, std::memory_order_relaxed);
    n.smooth = smooth;
    n.begun = false;
    n.g = warped(cutoff, n.rate);
    std::fill(std::begin(n.low), std::end(n.low), 0.0f);
    std::fill(std::begin(n.band), std::end(n.band), 0.0f);
    const ma_lpf_config filter = ma_lpf_config_init(ma_format_f32, n.channels, n.rate, static_cast<double>(cutoff), 2);
    ma_result r = ma_lpf_init(&filter, nullptr, &n.filter);
    if (r != MA_SUCCESS) return r;
    ma_node_config config = ma_node_config_init();
    config.vtable = &g_lowpassVtable;
    config.pInputChannels = &n.channels;
    config.pOutputChannels = &n.channels;
    r = ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &n.base);
    if (r != MA_SUCCESS) ma_lpf_uninit(&n.filter, nullptr);
    return r;
}

void closeLowpass(LowpassNode& n) {
    ma_node_uninit(&n.base, nullptr); // the audio thread is done with it after this
    ma_lpf_uninit(&n.filter, nullptr);
}

} // namespace mkaudio
