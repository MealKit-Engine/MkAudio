#pragma once

// Convolution with a recording (an impulse response) in even parts of 512 frames, overlap-save. What comes out is 512 frames late.
// Knows nothing of miniaudio: Clips are read by the mixer
#include "Fft.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace mkaudio {

constexpr size_t kConvolverBlock = 512, kConvolverFft = kConvolverBlock * 2, kConvolverBins = kConvolverBlock + 1; // the other bins mirror these

// The spectra of a recording. Convolvers that use the same one share it
struct Impulse {
    size_t parts = 0;
    uint32_t channels = 0; // 1: the same for both sides
    double seconds = 0.0;
    std::vector<float> re[2], im[2]; // by channel: kConvolverBins of each part

    // samples: `count` frames of `from` interleaved channels, the first two are used. Scaled so that another recording is about as loud
    static std::shared_ptr<const Impulse> make(const float* samples, size_t count, uint32_t from, uint32_t rate) {
        auto out = std::make_shared<Impulse>();
        out->channels = std::min(from, 2u);
        out->parts = (count + kConvolverBlock - 1) / kConvolverBlock;
        out->seconds = static_cast<double>(count) / rate;
        double energy = 0.0;
        for (uint32_t c = 0; c < out->channels; ++c) {
            double sum = 0.0;
            for (size_t i = 0; i < count; ++i) sum += static_cast<double>(samples[i * from + c]) * static_cast<double>(samples[i * from + c]);
            energy = std::max(energy, sum);
        }
        const float scale = energy > 0.0 ? static_cast<float>(1.0 / std::sqrt(energy)) : 0.0f;
        const Fft fft(kConvolverFft);
        std::vector<float> re(kConvolverFft), im(kConvolverFft);
        for (uint32_t c = 0; c < out->channels; ++c) {
            out->re[c].resize(out->parts * kConvolverBins);
            out->im[c].resize(out->parts * kConvolverBins);
            for (size_t p = 0; p < out->parts; ++p) {
                std::fill(re.begin(), re.end(), 0.0f);
                std::fill(im.begin(), im.end(), 0.0f);
                const size_t first = p * kConvolverBlock, n = std::min(count - first, kConvolverBlock);
                for (size_t i = 0; i < n; ++i) re[i] = samples[(first + i) * from + c] * scale;
                fft.run(re.data(), im.data());
                std::copy_n(re.begin(), kConvolverBins, out->re[c].begin() + static_cast<std::ptrdiff_t>(p * kConvolverBins));
                std::copy_n(im.begin(), kConvolverBins, out->im[c].begin() + static_cast<std::ptrdiff_t>(p * kConvolverBins));
            }
        }
        return out;
    }
};

class Convolver {
public:
    explicit Convolver(std::shared_ptr<const Impulse> impulse) : m_impulse(std::move(impulse)), m_fft(kConvolverFft), m_re(kConvolverFft), m_im(kConvolverFft) {
        for (int c = 0; c < 2; ++c) {
            m_in[c].resize(kConvolverFft);
            m_out[c].resize(kConvolverBlock);
            m_xr[c].resize(m_impulse->parts * kConvolverBins);
            m_xi[c].resize(m_impulse->parts * kConvolverBins);
            m_yr[c].resize(kConvolverBins);
            m_yi[c].resize(kConvolverBins);
        }
    }
    const Impulse& impulse() const { return *m_impulse; }

    void clear() {
        for (int c = 0; c < 2; ++c)
            for (std::vector<float>* v : {&m_in[c], &m_out[c]}) std::fill(v->begin(), v->end(), 0.0f);
        m_at = m_newest = m_filled = 0; // the spectra of a long recording are megabytes, and this runs on the audio thread: they just don't count
    }

    // One frame in, the wet one of 512 frames ago out
    void step(float left, float right, float& wetLeft, float& wetRight) {
        wetLeft = m_out[0][m_at];
        wetRight = m_out[1][m_at];
        m_in[0][kConvolverBlock + m_at] = left;
        m_in[1][kConvolverBlock + m_at] = right;
        if (++m_at < kConvolverBlock) return;
        m_at = 0;
        turn();
    }

private:
    void turn() {
        const size_t parts = m_impulse->parts;
        if (parts == 0) return;
        // Both sides in one transform: left is the real part, right the imaginary one
        std::copy(m_in[0].begin(), m_in[0].end(), m_re.begin());
        std::copy(m_in[1].begin(), m_in[1].end(), m_im.begin());
        for (std::vector<float>& in : m_in) std::copy(in.begin() + kConvolverBlock, in.end(), in.begin());
        m_fft.run(m_re.data(), m_im.data());
        m_newest = m_newest == 0 ? parts - 1 : m_newest - 1; // older ones follow it in the ring
        m_filled = std::min(m_filled + 1, parts);
        const size_t row = m_newest * kConvolverBins;
        for (size_t k = 0; k < kConvolverBins; ++k) {
            const size_t mirror = (kConvolverFft - k) % kConvolverFft;
            const float ar = m_re[k], ai = m_im[k], br = m_re[mirror], bi = -m_im[mirror];
            m_xr[0][row + k] = (ar + br) * 0.5f;
            m_xi[0][row + k] = (ai + bi) * 0.5f;
            m_xr[1][row + k] = (ai - bi) * 0.5f;
            m_xi[1][row + k] = (br - ar) * 0.5f;
        }
        for (uint32_t c = 0; c < 2; ++c) {
            const uint32_t from = std::min(c, m_impulse->channels - 1);
            float* const yr = m_yr[c].data();
            float* const yi = m_yi[c].data();
            std::fill_n(yr, kConvolverBins, 0.0f);
            std::fill_n(yi, kConvolverBins, 0.0f);
            for (size_t p = 0; p < m_filled; ++p) {
                const size_t at = (m_newest + p) % parts * kConvolverBins;
                add(yr, yi, m_xr[c].data() + at, m_xi[c].data() + at, m_impulse->re[from].data() + p * kConvolverBins, m_impulse->im[from].data() + p * kConvolverBins);
            }
        }
        for (size_t k = 0; k < kConvolverBins; ++k) { // left + i * right; the bins above mirror each side
            const float lr = m_yr[0][k], li = m_yi[0][k], rr = m_yr[1][k], ri = m_yi[1][k];
            m_re[k] = lr - ri;
            m_im[k] = li + rr;
            if (k == 0 || k == kConvolverBlock) continue;
            m_re[kConvolverFft - k] = lr + ri;
            m_im[kConvolverFft - k] = rr - li;
        }
        m_fft.run(m_re.data(), m_im.data(), true);
        std::copy(m_re.begin() + kConvolverBlock, m_re.end(), m_out[0].begin());
        std::copy(m_im.begin() + kConvolverBlock, m_im.end(), m_out[1].begin());
    }
    // y += x * h
    static void add(float* yr, float* yi, const float* xr, const float* xi, const float* hr, const float* hi) {
        for (size_t k = 0; k < kConvolverBins; ++k) {
            yr[k] += xr[k] * hr[k] - xi[k] * hi[k];
            yi[k] += xr[k] * hi[k] + xi[k] * hr[k];
        }
    }

    std::shared_ptr<const Impulse> m_impulse;
    Fft m_fft;
    std::vector<float> m_re, m_im;
    std::vector<float> m_in[2], m_out[2]; // the last two blocks in, the last one out
    std::vector<float> m_xr[2], m_xi[2];  // spectra of the last blocks in, a ring by part
    std::vector<float> m_yr[2], m_yi[2];
    size_t m_at = 0, m_newest = 0;
    size_t m_filled = 0; // parts of the ring that hold something
};

} // namespace mkaudio
