#pragma once

// What goes out, on its way from the audio thread to a recording (Mixer::heard): about a second of it, mono. The audio thread never waits: when nobody
// has read for that long it turns off, and what it holds is too old for anyone. Off it costs one test per block
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace mkaudio {

class OutputRing {
public:
    static constexpr uint32_t kFrames = 1u << 17;

    // Audio thread: a mixed block. The mean of the first two channels
    void write(const float* samples, uint32_t frames, uint32_t channels) {
        if (!m_on.load(std::memory_order_acquire) || channels == 0) return;
        const uint32_t end = m_written.load(std::memory_order_relaxed), waits = end - m_read.load(std::memory_order_acquire);
        if (frames > kFrames - waits) {
            m_on.store(false, std::memory_order_relaxed);
            return;
        }
        for (uint32_t f = 0; f < frames; ++f) {
            const float* const s = samples + static_cast<size_t>(f) * channels;
            m_samples[(end + f) & (kFrames - 1)] = channels > 1 ? 0.5f * (s[0] + s[1]) : s[0];
        }
        m_written.store(end + frames, std::memory_order_release);
    }
    // Main thread: what was written since the last call. The first call turns it on, and so does one after it turned off: both give nothing
    void read(std::vector<float>& out) {
        out.clear();
        if (!m_samples) m_samples = std::make_unique<float[]>(kFrames); // before the audio thread may look at it
        const bool on = m_on.load(std::memory_order_acquire); // first: it may turn off meanwhile, but what is read here came before
        const uint32_t end = m_written.load(std::memory_order_acquire), from = on ? m_read.load(std::memory_order_relaxed) : end;
        out.reserve(end - from);
        for (uint32_t i = from; i != end; ++i) out.push_back(m_samples[i & (kFrames - 1)]);
        m_read.store(end, std::memory_order_release);
        m_on.store(true, std::memory_order_release);
    }

private:
    std::unique_ptr<float[]> m_samples;
    std::atomic<uint32_t> m_written{0}, m_read{0};
    std::atomic<bool> m_on{false};
};

} // namespace mkaudio
