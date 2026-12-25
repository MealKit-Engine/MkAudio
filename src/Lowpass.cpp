#include "Lowpass.h"

namespace mkaudio {
namespace {

void lowpassProcess(ma_node* node, const float** in, ma_uint32*, float** out, ma_uint32* frames) {
    LowpassNode& n = *reinterpret_cast<LowpassNode*>(node);
    if (const float cutoff = n.cutoff.load(std::memory_order_relaxed); cutoff != n.applied) {
        n.applied = cutoff;
        const ma_lpf_config config = ma_lpf_config_init(ma_format_f32, n.channels, n.rate, static_cast<double>(cutoff), 2);
        ma_lpf_reinit(&config, &n.filter); // keeps what the filter remembers, allocates nothing
    }
    ma_lpf_process_pcm_frames(&n.filter, out[0], in[0], *frames);
}
ma_node_vtable g_lowpassVtable = {lowpassProcess, nullptr, 1, 1, 0};

} // namespace

ma_result openLowpass(LowpassNode& n, ma_engine& engine, float cutoff) {
    n.channels = ma_engine_get_channels(&engine);
    n.rate = ma_engine_get_sample_rate(&engine);
    n.applied = cutoff;
    n.cutoff.store(cutoff, std::memory_order_relaxed);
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
