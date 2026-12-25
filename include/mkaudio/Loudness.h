#pragma once

#include <cstdint>

// Loudness after ITU-R BS.1770-4 / EBU R128: K-weighted energy over 400 ms (momentary) and 3 s (short-term), the gated average of
// everything measured (integrated), and the true peak (4x oversampled). Stereo or mono. No allocation, so it runs on the audio thread.
namespace mkaudio {

inline constexpr float kLoudnessFloor = -70.0f; // LUFS: the absolute gate, shown for silence

struct LoudnessInfo {
    float momentary = kLoudnessFloor;    // LUFS, the last 400 ms
    float shortTerm = kLoudnessFloor;    // LUFS, the last 3 s
    float integrated = kLoudnessFloor;   // LUFS, since the start (silence and quiet parts gated out)
    float maxMomentary = kLoudnessFloor; // LUFS, the loudest 400 ms: what to compare for short sounds
    float truePeak = kLoudnessFloor;     // dBTP
    float seconds = 0.0f;                // measured so far
};

class LoudnessMeter {
public:
    explicit LoudnessMeter(uint32_t sampleRate = 48000) { reset(sampleRate); }
    void reset(uint32_t sampleRate);
    // Interleaved samples. Above two channels the third is the middle, the fourth the LFE, which doesn't count, and the rest the surrounds (+1.5 dB). Returns true when a 100 ms step ended, i.e. info() changed
    bool process(const float* samples, uint64_t frames, uint32_t channels);
    LoudnessInfo info() const;

private:
    static constexpr int kSteps = 30;    // 100 ms steps kept (3 s)
    static constexpr int kBins = 800;    // 0.1 LU from -70 LUFS
    static constexpr int kTaps = 12;     // of each oversampling phase
    struct Biquad {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
        double z[8][2] = {};
        double run(double x, int channel);
    };
    void endStep();
    double mean(int steps) const; // energy of the last steps

    uint32_t m_rate = 48000, m_stepFrames = 4800, m_inStep = 0;
    Biquad m_shelf, m_highpass;
    double m_sum = 0.0;
    double m_steps[kSteps] = {};
    uint64_t m_stepCount = 0;
    double m_maxMomentary = 0.0;
    uint32_t m_binCount[kBins] = {};
    double m_binEnergy[kBins] = {};
    float m_phase[3][kTaps] = {}; // the points between two samples
    float m_history[8][kTaps] = {};
    int m_historyAt = 0;
    float m_peak = 0.0f;
};

} // namespace mkaudio
