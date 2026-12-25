// Test 12's probe, below the mixer: Taps are attached, started, stopped and used again while another thread mixes. The source counts its frames, so a send
// that plays a round late, a lost or a repeated frame shows as a step
#include "TestKit.h"

#include "../src/Tap.h"

#include <algorithm>
#include <atomic>
#include <deque>
#include <memory>

using namespace mkaudio;

namespace {

constexpr double kStep = 1.0 / (1 << 22);
constexpr uint64_t kRound = 4096; // the counter starts again: the sum of all ways stays a number a float holds exactly

struct Counter {
    ma_node_base base;
    uint64_t at = 0;
};
void countProcess(ma_node* node, const float**, ma_uint32*, float** out, ma_uint32* frames) {
    Counter& c = *reinterpret_cast<Counter*>(node);
    for (ma_uint32 i = 0; i < *frames; ++i, ++c.at) out[0][i * 2] = out[0][i * 2 + 1] = static_cast<float>(static_cast<double>(c.at % kRound) * kStep);
}
ma_node_vtable g_counter = {countProcess, nullptr, 0, 1, 0};

void passProcess(ma_node*, const float** in, ma_uint32* framesIn, float** out, ma_uint32* framesOut) {
    const ma_uint32 frames = std::min(*framesIn, *framesOut);
    std::copy(in[0], in[0] + frames * 2, out[0]);
    *framesIn = *framesOut = frames;
}
ma_node_vtable g_pass = {passProcess, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING};

void openNode(ma_engine& engine, ma_node_base& node, ma_node_vtable& vtable) {
    const ma_uint32 channels = 2;
    ma_node_config config = ma_node_config_init();
    config.vtable = &vtable;
    config.pInputChannels = vtable.inputBusCount ? &channels : nullptr;
    config.pOutputChannels = &channels;
    CHECK(ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &node) == MA_SUCCESS);
}

// before: the audio thread also calls between() before a round, as Mixer::render does. With a device it is only after it
void testAttach(bool before) {
    constexpr int kSwaps = 1000;
    TapGate gate;
    ma_engine engine;
    ma_engine_config config = ma_engine_config_init();
    config.noDevice = MA_TRUE;
    config.channels = 2;
    config.sampleRate = 48000;
    config.onProcess = [](void* user, float*, ma_uint64) { static_cast<TapGate*>(user)->between(); };
    config.pProcessUserData = &gate;
    CHECK(ma_engine_init(&config, &engine) == MA_SUCCESS);
    ma_node_base master, dry, wet;
    for (ma_node_base* n : {&master, &dry, &wet}) openNode(engine, *n, g_pass);
    ma_node_attach_output_bus(&master, 0, ma_engine_get_endpoint(&engine), 0);
    ma_node_attach_output_bus(&dry, 0, &master, 0);
    ma_node_attach_output_bus(&wet, 0, &master, 0);

    std::atomic<bool> stop{false};
    std::atomic<uint64_t> mixed{0}, heard{0}, wrong{0};
    std::thread audio([&] {
        const ma_uint64 sizes[] = {480, 137, 1024, 33, 441, 512, 800, 64};
        std::vector<float> out(1024 * 2);
        uint32_t random = 7;
        double last = 0.0;
        uint32_t zeros = 0, odd = 0;
        while (!stop.load()) {
            random = random * 1664525u + 1013904223u;
            const ma_uint64 frames = sizes[(random >> 20) & 7];
            if (before) gate.between();
            ma_uint64 got = 0;
            ma_engine_read_pcm_frames(&engine, out.data(), frames, &got);
            for (ma_uint64 i = 0; i < got; ++i) {
                const double x = static_cast<double>(out[i * 2]) / kStep;
                if (out[i * 2] != out[i * 2 + 1]) ++wrong;
                // All ways together are 1.75 times the counter, from one frame to the next. It may begin, end and go round
                // Only what is stopped may lose a way in its last chunk, and then nothing follows
                if (x == 0.0) {
                    if (++zeros == 2) odd = 0;
                } else {
                    ++heard;
                    zeros = 0;
                    if (last != 0.0) {
                        if (std::fabs(x - last - 1.75) > 1e-3) {
                            if (++odd == 481) ++wrong;
                        } else if (odd) {
                            ++wrong;
                            odd = 0;
                        }
                    }
                }
                last = x;
            }
            mixed += got;
            if ((random >> 8) % 5 == 0) std::this_thread::yield();
        }
    });

    Counter source;
    openNode(engine, source.base, g_counter);
    std::deque<std::pair<uint64_t, std::unique_ptr<Tap>>> rested;
    uint32_t random = 3;
    for (int i = 0; i < kSwaps; ++i) {
        random = random * 1664525u + 1013904223u;
        std::unique_ptr<Tap> tap;
        if (!rested.empty() && (random & 1024) && gate.passed(rested.front().first)) {
            tap = std::move(rested.front().second);
            rested.pop_front();
        } else {
            tap = std::make_unique<Tap>();
            CHECK(openTap(*tap, engine, {&dry, &wet, &wet}));
        }
        tap->want[0] = 1.0f;
        tap->want[1] = 0.5f;
        tap->want[2] = 0.25f;
        ma_node_attach_output_bus(&source.base, 0, &tap->base, 0);
        gate.start(*tap);
        const uint64_t until = mixed + (random >> 16) % 6000; // often stopped before it began
        while (mixed < until) std::this_thread::yield();
        gate.stop(*tap);
        ma_node_detach_output_bus(&source.base, 0);
        const uint64_t round = gate.rounds();
        while (!gate.passed(round + 4)) std::this_thread::yield(); // silence between two, or the next one's beginning looks like a step
        if (random & 128) rested.emplace_back(round, std::move(tap));
    }
    rested.clear();
    stop = true;
    audio.join();
    std::printf("%d Taps while mixing: %llu frames heard, %llu wrong\n", kSwaps, static_cast<unsigned long long>(heard.load()), static_cast<unsigned long long>(wrong.load()));
    CHECK(heard > 100000 && wrong == 0);
    ma_node_uninit(&source.base, nullptr);
    for (ma_node_base* n : {&dry, &wet, &master}) ma_node_uninit(n, nullptr);
    ma_engine_uninit(&engine);
}

} // namespace

void tapTests() {
    testAttach(true);
    testAttach(false);
}
