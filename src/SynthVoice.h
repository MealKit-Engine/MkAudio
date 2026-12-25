#pragma once

// One playing sound without a file (mkaudio/Synth.h). Knows nothing of miniaudio (SynthSource.h gives it to the mixer). It never allocates, and what it
// makes doesn't depend on the size of the blocks: everything moves in steps of 64 frames counted from its start
#include "mkaudio/Synth.h"

#include <cstdint>

namespace mkaudio {

class Synth {
public:
    static constexpr uint32_t kStep = 64;

    // From the beginning. loop: an endless kind goes on, else it ends after its length
    void start(const SynthDef& def, uint32_t seed, uint32_t rate, bool loop) noexcept;
    void restart() noexcept; // the same again, but with the values it has now
    // A new value of a key with SynthKey::curve. Taken over at the next step, within 20 ms; at once before the first frame
    void set(uint32_t key, float value) noexcept;
    uint32_t render(float* mono, uint32_t frames) noexcept; // fewer than frames: it is over
    void skip(uint64_t frames) noexcept;                    // the same without the samples
    // Goes to a frame. Ui is made up to there, which is short. In wind and engines one place is like another: they go on as they are, only their end is
    // as far away as it should be, so it takes no time however long they are
    void seek(uint64_t frame) noexcept;
    uint64_t length() const noexcept { return m_length; }   // frames, 0: endless

private:
    static constexpr uint32_t kPartials = 24, kHarmonics = 16;
    struct Filter { // state variable, topology preserving: stable while it moves
        float k = 1.0f, a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, low = 0.0f, band = 0.0f;
        float level = 1.0f; // makes the band of white noise as loud as the noise
        void tune(double hz, double q, uint32_t rate) noexcept;
        void run(float x) noexcept { // then `band` and `low` hold the state, and these the output
            const float v3 = x - low, v1 = a1 * band + a2 * v3, v2 = low + a2 * band + a3 * v3;
            band = 2.0f * v1 - band;
            low = 2.0f * v2 - low;
            outBand = v1 * k;
            outLow = v2;
        }
        float outBand = 0.0f, outLow = 0.0f;
    };
    struct Partial {
        uint32_t order = 0;  // of the cycle, which is two turns
        uint32_t offset = 0; // of its phase
        float share = 0.0f;  // harmonics of the firing: log2 of the number. Others: how strong
        float gain = 0.0f;   // at the end of the last step
        bool firing = false;
    };

    void step() noexcept; // fills m_out
    void wind(float* out) noexcept;
    void engine(float* out) noexcept;
    void ui(float* out) noexcept;
    float white(uint64_t& state) noexcept; // -1..1
    float value(uint32_t key) const noexcept { return m_now[key]; }

    SynthKind m_kind = SynthKind::Wind;
    bool m_silent = true;
    bool m_first = true; // no step was made yet: values begin where they are instead of moving there
    uint32_t m_rate = 48000, m_seed = 1;
    uint64_t m_length = 0, m_frame = 0; // frame: made so far, whole steps
    uint32_t m_left = 0;                // of m_out
    float m_ease = 1.0f;
    float m_target[kSynthValues] = {}, m_now[kSynthValues] = {};
    uint64_t m_noise = 0, m_slow = 0; // states of the random numbers
    Filter m_filters[3];
    float m_level = 0.0f, m_level2 = 0.0f; // at the end of the last step
    float m_rumble = 0.0f;
    double m_gustAt = 0.0;
    float m_gustFrom = 0.0f, m_gustTo = 0.0f;
    uint64_t m_phase = 0; // of a cycle or wave: 2^64 is a whole one
    double m_speed = 0.0; // cycles per frame at the end of the last step
    float m_envelope = 0.0f;
    Partial m_partials[kPartials];
    uint32_t m_partialCount = 0;
    float m_out[kStep] = {};
};

} // namespace mkaudio
