#include "Tap.h"

#include "Effects.h"

#include <algorithm>
#include <cmath>
#include <thread>

namespace mkaudio {
namespace {

std::atomic<uint32_t> g_made{0};

void tapProcess(ma_node* node, const float** in, ma_uint32* framesIn, float** out, ma_uint32* framesOut) {
    Tap& tap = *reinterpret_cast<Tap*>(node);
    const ma_uint32 frames = std::min(*framesIn, *framesOut), channels = tap.channels, samples = frames * channels;
    const float* from = in[0];
    if (Chain* const chain = tap.chain.load(std::memory_order_acquire)) {
        std::copy(from, from + samples, tap.work.begin());
        chain->process(tap.work.data(), frames);
        from = tap.work.data();
    }
    float loudest = 0.0f;
    for (uint32_t i = 0; i < tap.outputs; ++i) {
        float* const to = out[i];
        const float want = tap.want[i].load(std::memory_order_relaxed), was = tap.now[i];
        tap.now[i] = want;
        if (!to) continue;
        if (was == 0.0f && want == 0.0f) {
            std::fill(to, to + samples, 0.0f);
            continue;
        }
        if (was == want) {
            for (ma_uint32 s = 0; s < samples; ++s) to[s] = from[s] * want;
        } else {
            const float step = (want - was) / static_cast<float>(frames);
            for (ma_uint32 f = 0; f < frames; ++f) {
                const float gain = f + 1 == frames ? want : was + step * static_cast<float>(f + 1);
                for (ma_uint32 c = 0; c < channels; ++c) to[f * channels + c] = from[f * channels + c] * gain;
            }
        }
        for (ma_uint32 s = 0; s < samples; ++s) loudest = std::max(loudest, std::fabs(to[s]));
    }
    tap.quiet.store(loudest > kTapQuiet ? 0 : tap.quiet.load(std::memory_order_relaxed) + frames, std::memory_order_relaxed);
    *framesIn = *framesOut = frames;
}

void begin(Tap& tap) {
    for (uint32_t i = 0; i < tap.outputs; ++i) tap.now[i] = tap.want[i].load(std::memory_order_relaxed);
    tap.quiet.store(0, std::memory_order_relaxed);
    ma_node_set_state(&tap.base, ma_node_state_started);
}

// Not MA_NODE_FLAG_ALLOW_NULL_INPUT: after a round without anything attached, miniaudio then plays what its input buffer held before
ma_node_vtable g_tapVtable = {tapProcess, nullptr, 1, MA_NODE_BUS_COUNT_UNKNOWN, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

} // namespace

uint32_t tapsMade() { return g_made.load(std::memory_order_relaxed); }

Tap::~Tap() {
    if (made) ma_node_uninit(&base, nullptr); // the audio thread is done with it after this
}

bool openTap(Tap& tap, ma_engine& engine, const std::vector<ma_node*>& to) {
    g_made.fetch_add(1, std::memory_order_relaxed);
    const ma_uint32 channels = tap.channels = ma_engine_get_channels(&engine);
    ma_uint32 each[1 + kMaxTapSends];
    std::fill(std::begin(each), std::end(each), channels);
    tap.outputs = static_cast<uint32_t>(std::min<size_t>(to.size(), 1 + kMaxTapSends));
    ma_node_config config = ma_node_config_init();
    config.vtable = &g_tapVtable;
    config.initialState = ma_node_state_stopped;
    config.outputBusCount = tap.outputs;
    config.pInputChannels = &channels;
    config.pOutputChannels = each;
    if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &tap.base) != MA_SUCCESS) return false;
    tap.made = true;
    tap.work.resize(static_cast<size_t>(tap.base.cachedDataCapInFramesPerBus) * channels);
    for (uint32_t i = 0; i < tap.outputs; ++i) ma_node_attach_output_bus(&tap.base, i, to[i], 0);
    return true;
}

void TapGate::start(Tap& tap) {
    tap.waits.store(true);
    for (uint32_t i = 0; i < kSlots; ++i) {
        if (m_slots[i].load()) continue;
        m_slots[i].store(&tap);
        if (i >= m_used.load()) m_used.store(i + 1);
        return;
    }
    tap.waits.store(false); // too many. Its first round may lack a send
    mkaudioNodeMarkRead(&tap.base);
    begin(tap);
}

void TapGate::stop(Tap& tap) {
    if (!tap.made) return;
    const uint32_t used = m_used.load();
    for (uint32_t i = 0; i < used; ++i)
        if (m_slots[i].load() == &tap) {
            m_slots[i].store(nullptr);
            if (i + 1 == used) {
                uint32_t last = i;
                while (last > 0 && !m_slots[last - 1].load()) --last;
                m_used.store(last);
            }
            break;
        }
    while (m_inside.load()) std::this_thread::yield(); // it may be at this one. It takes no time
    tap.waits.store(false);
    ma_node_set_state(&tap.base, ma_node_state_stopped);
}

void TapGate::between() {
    m_rounds.fetch_add(1);
    if (m_used.load() == 0) return;
    m_inside.store(true);
    const uint32_t used = m_used.load();
    for (uint32_t i = 0; i < used; ++i) {
        Tap* const tap = m_slots[i].load();
        if (!tap) continue;
        mkaudioNodeMarkRead(&tap->base);
        if (tap->waits.exchange(false)) begin(*tap);
    }
    m_inside.store(false);
}

} // namespace mkaudio
