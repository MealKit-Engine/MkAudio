#include "mkaudio/Loudness.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mkaudio {
namespace {

constexpr double kPi = 3.14159265358979323846;

float lufs(double energy) { return energy <= 0.0 ? kLoudnessFloor : std::max(kLoudnessFloor, static_cast<float>(-0.691 + 10.0 * std::log10(energy))); }
double energyOf(double loudness) { return std::pow(10.0, (loudness + 0.691) / 10.0); }

} // namespace

double LoudnessMeter::Biquad::run(double x, int channel) { // transposed direct form II
    double* s = z[channel];
    const double y = b0 * x + s[0];
    s[0] = b1 * x - a1 * y + s[1];
    s[1] = b2 * x - a2 * y;
    return y;
}

void LoudnessMeter::reset(uint32_t sampleRate) {
    m_rate = std::max(sampleRate, 8000u);
    m_stepFrames = m_rate / 10;
    m_inStep = 0;
    m_sum = m_maxMomentary = 0.0;
    m_stepCount = 0;
    m_historyAt = 0;
    m_peak = 0.0f;
    std::memset(m_steps, 0, sizeof(m_steps));
    std::memset(m_binCount, 0, sizeof(m_binCount));
    std::memset(m_binEnergy, 0, sizeof(m_binEnergy));
    std::memset(m_history, 0, sizeof(m_history));

    // K-weighting: a high shelf (the head) and a high-pass. BS.1770 lists the coefficients for 48 kHz; these are the analog values
    // behind them, so every rate measures the same
    {
        const double k = std::tan(kPi * 1681.974450955533 / m_rate), q = 0.7071752369554196;
        const double vh = std::pow(10.0, 3.999843853973347 / 20.0), vb = std::pow(vh, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        m_shelf = {(vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0, 2.0 * (k * k - 1.0) / a0,
                   (1.0 - k / q + k * k) / a0, {}};
    }
    {
        const double k = std::tan(kPi * 38.13547087602444 / m_rate), q = 0.5003270373238773;
        const double a0 = 1.0 + k / q + k * k;
        m_highpass = {1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0, {}};
    }

    // Windowed sinc at 1/4, 2/4 and 3/4 between the two middle samples of the history
    for (int p = 0; p < 3; ++p) {
        const double at = kTaps / 2 - 1 + (p + 1) / 4.0;
        double sum = 0.0;
        for (int i = 0; i < kTaps; ++i) {
            const double x = i - at; // never 0
            const double window = 0.5 + 0.5 * std::cos(kPi * x / (kTaps / 2 + 0.5));
            const double h = std::sin(kPi * x) / (kPi * x) * window;
            m_phase[p][i] = static_cast<float>(h);
            sum += h;
        }
        for (float& h : m_phase[p]) h = static_cast<float>(h / sum);
    }
}

bool LoudnessMeter::process(const float* samples, uint64_t frames, uint32_t channels) {
    if (channels == 0) return false;
    const int used = static_cast<int>(std::min(channels, 8u));
    bool stepped = false;
    for (uint64_t f = 0; f < frames; ++f) {
        for (int c = 0; c < used; ++c) {
            const float x = samples[f * channels + static_cast<uint32_t>(c)];
            const double y = m_highpass.run(m_shelf.run(x, c), c);
            if (c != 3) m_sum += c < 4 ? y * y : y * y * 1.41;
            m_history[c][m_historyAt] = x;
            m_peak = std::max(m_peak, std::fabs(x));
            for (const float* phase : {m_phase[0], m_phase[1], m_phase[2]}) {
                float v = 0.0f;
                for (int i = 0, at = m_historyAt + 1; i < kTaps; ++i, ++at) v += phase[i] * m_history[c][at >= kTaps ? at - kTaps : at];
                m_peak = std::max(m_peak, std::fabs(v));
            }
        }
        m_historyAt = (m_historyAt + 1) % kTaps;
        if (++m_inStep == m_stepFrames) {
            endStep();
            stepped = true;
        }
    }
    return stepped;
}

void LoudnessMeter::endStep() {
    m_steps[m_stepCount % kSteps] = m_sum / m_stepFrames;
    ++m_stepCount;
    m_sum = 0.0;
    m_inStep = 0;
    if (m_stepCount < 4) return;
    const double energy = mean(4); // 400 ms blocks overlapping by 75%
    m_maxMomentary = std::max(m_maxMomentary, energy);
    const double loudness = energy > 0.0 ? -0.691 + 10.0 * std::log10(energy) : -200.0;
    if (loudness < kLoudnessFloor) return; // absolute gate
    const int bin = std::clamp(static_cast<int>((loudness - kLoudnessFloor) * 10.0), 0, kBins - 1);
    ++m_binCount[bin];
    m_binEnergy[bin] += energy;
}

double LoudnessMeter::mean(int steps) const {
    const int have = static_cast<int>(std::min<uint64_t>(m_stepCount, static_cast<uint64_t>(steps)));
    double sum = 0.0;
    for (int i = 1; i <= have; ++i) sum += m_steps[(m_stepCount - static_cast<uint64_t>(i)) % kSteps];
    return have ? sum / have : 0.0;
}

LoudnessInfo LoudnessMeter::info() const {
    LoudnessInfo out;
    out.seconds = static_cast<float>(static_cast<double>(m_stepCount) * 0.1);
    out.truePeak = m_peak <= 0.0f ? kLoudnessFloor : std::max(kLoudnessFloor, 20.0f * std::log10(m_peak));
    if (m_stepCount < 4) return out;
    out.momentary = lufs(mean(4));
    out.shortTerm = lufs(mean(kSteps));
    out.maxMomentary = lufs(m_maxMomentary);
    // Integrated: the average of the blocks over the absolute gate, then of those within 10 LU of it (to 0.1 LU, the bin width)
    double sum = 0.0;
    uint64_t count = 0;
    for (int i = 0; i < kBins; ++i) {
        sum += m_binEnergy[i];
        count += m_binCount[i];
    }
    if (count == 0) return out;
    const double gate = energyOf(-0.691 + 10.0 * std::log10(sum / static_cast<double>(count)) - 10.0);
    sum = 0.0;
    count = 0;
    for (int i = 0; i < kBins; ++i) {
        if (m_binCount[i] == 0 || m_binEnergy[i] / m_binCount[i] < gate) continue;
        sum += m_binEnergy[i];
        count += m_binCount[i];
    }
    if (count) out.integrated = lufs(sum / static_cast<double>(count));
    return out;
}

} // namespace mkaudio
