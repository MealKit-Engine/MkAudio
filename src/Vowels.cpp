#include "Vowels.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace mkaudio {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kLowRate = 11025.0; // formants that matter are below 3 kHz
constexpr size_t kOrder = 12;        // resonances of the prediction, two for each formant
constexpr double kFrame = 0.03;      // seconds

// First and second formant of a, i, u, e, o, between those of men and of women (Hz)
constexpr double kFormants[kVowels][2] = {{800, 1350}, {310, 2350}, {370, 840}, {480, 2000}, {540, 890}};

double bark(double hz) { return 26.81 * hz / (1960.0 + hz) - 0.53; } // equal steps sound equally far apart

} // namespace

Vowels::Vowels(double rate) : m_every(static_cast<size_t>(std::max(1.0, std::round(rate / kLowRate)))), m_rate(rate / static_cast<double>(m_every)) {
    const size_t taps = m_every * 16 + 1;
    m_filter.resize(taps);
    m_recent.resize(taps);
    double sum = 0.0;
    for (size_t i = 0; i < taps; ++i) { // a windowed sinc, down before half of the low rate
        const double x = static_cast<double>(i) - static_cast<double>(taps - 1) / 2.0, cut = 0.9 / static_cast<double>(m_every);
        const double sinc = x == 0.0 ? cut : std::sin(kPi * cut * x) / (kPi * x);
        const double w = sinc * (0.54 - 0.46 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(taps - 1)));
        m_filter[i] = static_cast<float>(w);
        sum += w;
    }
    for (float& f : m_filter) f /= static_cast<float>(sum);
    const auto frame = static_cast<size_t>(kFrame * m_rate);
    m_window.resize(frame);
    m_sound.resize(frame + 1); // one more for the difference to the sample before
    m_frame.resize(frame);
    for (size_t i = 0; i < frame; ++i) m_window[i] = 0.54 - 0.46 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(frame - 1));
}

void Vowels::add(float sample) {
    m_recent[m_recentAt] = sample;
    m_recentAt = (m_recentAt + 1) % m_recent.size();
    if (++m_skip < m_every) return;
    m_skip = 0;
    float low = 0.0f;
    size_t at = m_recentAt;
    for (const float f : m_filter) {
        low += f * m_recent[at];
        if (++at == m_recent.size()) at = 0;
    }
    m_sound[m_soundAt] = static_cast<double>(low);
    m_soundAt = (m_soundAt + 1) % m_sound.size();
}

bool Vowels::shares(std::array<float, kVowels>& out) {
    const size_t n = m_frame.size();
    const auto sound = [&](size_t i) { return m_sound[(m_soundAt + i) % m_sound.size()]; };
    double energy = 0.0, next = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double before = sound(i), now = sound(i + 1);
        energy += now * now;
        next += now * before;
        m_frame[i] = (now - 0.97 * before) * m_window[i]; // high tones are weaker in a voice: brought up
    }
    if (energy / static_cast<double>(n) < 1e-7) return false; // -70 dB
    if (next < 0.1 * energy) {                                // no tone, a hiss
        out = {0.0f, 1.0f, 0.0f, 0.0f, 0.0f};
        return true;
    }
    // Linear prediction (Levinson-Durbin): the filter that a throat is
    double r[kOrder + 1], a[kOrder + 1] = {1.0};
    for (size_t k = 0; k <= kOrder; ++k) {
        r[k] = 0.0;
        for (size_t i = k; i < n; ++i) r[k] += m_frame[i] * m_frame[i - k];
    }
    if (r[0] <= 0.0) return false;
    double error = r[0] * 1.0001;
    for (size_t i = 1; i <= kOrder; ++i) {
        double k = r[i];
        for (size_t j = 1; j < i; ++j) k += a[j] * r[i - j];
        k /= -error;
        double b[kOrder + 1];
        for (size_t j = 1; j < i; ++j) b[j] = a[j] + k * a[i - j];
        for (size_t j = 1; j < i; ++j) a[j] = b[j];
        a[i] = k;
        error *= 1.0 - k * k;
        if (error <= 0.0) return false;
    }
    // Its resonances are the roots of the polynomial, found all at once (Durand-Kerner)
    using Complex = std::complex<double>;
    Complex z[kOrder];
    for (size_t i = 0; i < kOrder; ++i) z[i] = std::polar(0.9, 2.0 * kPi * (static_cast<double>(i) + 0.3) / static_cast<double>(kOrder));
    for (int turn = 0; turn < 60; ++turn) {
        double moved = 0.0;
        for (size_t i = 0; i < kOrder; ++i) {
            Complex value = 1.0, others = 1.0;
            for (size_t k = 1; k <= kOrder; ++k) value = value * z[i] + a[k];
            for (size_t k = 0; k < kOrder; ++k)
                if (k != i) others *= z[i] - z[k];
            if (std::norm(others) < 1e-30) continue;
            const Complex step = value / others;
            z[i] -= step;
            moved = std::max(moved, std::norm(step));
        }
        if (moved < 1e-12) break;
    }
    double first = 0.0, second = 0.0; // the two lowest
    for (const Complex& c : z) {
        if (c.imag() <= 0.0) continue;
        const double hz = std::arg(c) * m_rate / (2.0 * kPi), width = -std::log(std::abs(c)) * m_rate / kPi;
        if (!(hz > 150.0 && hz < m_rate / 2.0 - 300.0 && width < 700.0)) continue;
        if (first == 0.0 || hz < first) second = first, first = hz;
        else if (second == 0.0 || hz < second) second = hz;
    }
    if (first == 0.0) return false;
    if (second == 0.0) second = 2500.0;
    if (second > 1900.0 && first > 640.0) second = first * 1.25, first *= 0.75; // u and o: the two so close that they look like one
    double sum = 0.0, weight[kVowels];
    for (size_t v = 0; v < kVowels; ++v) {
        const double x = bark(first) - bark(kFormants[v][0]), y = bark(second) - bark(kFormants[v][1]);
        const double far = x * x + 0.35 * y * y + 0.05;
        weight[v] = 1.0 / (far * far);
        sum += weight[v];
    }
    for (size_t v = 0; v < kVowels; ++v) out[v] = static_cast<float>(weight[v] / sum);
    return true;
}

} // namespace mkaudio
