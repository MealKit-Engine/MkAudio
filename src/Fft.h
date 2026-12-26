#pragma once

#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

namespace mkaudio {

// Complex FFT in place, for sizes that are a power of two. run() allocates nothing, so the audio thread may use it
class Fft {
public:
    explicit Fft(size_t size) : m_size(size), m_cos(size / 2), m_sin(size / 2) {
        for (size_t i = 0; i < size / 2; ++i) {
            const double angle = -6.283185307179586 * static_cast<double>(i) / static_cast<double>(size);
            m_cos[i] = static_cast<float>(std::cos(angle));
            m_sin[i] = static_cast<float>(std::sin(angle));
        }
    }
    size_t size() const { return m_size; }

    // inverse: divided by the size, so there and back gives the same
    void run(float* re, float* im, bool inverse = false) const {
        for (size_t i = 1, j = 0; i < m_size; ++i) { // into bit-reversed order
            size_t bit = m_size >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) {
                std::swap(re[i], re[j]);
                std::swap(im[i], im[j]);
            }
        }
        for (size_t half = 1; half < m_size; half *= 2) {
            const size_t step = m_size / (half * 2);
            for (size_t begin = 0; begin < m_size; begin += half * 2) {
                for (size_t k = 0; k < half; ++k) {
                    const float c = m_cos[k * step], s = inverse ? -m_sin[k * step] : m_sin[k * step];
                    const size_t a = begin + k, b = a + half;
                    const float x = re[b] * c - im[b] * s, y = re[b] * s + im[b] * c;
                    re[b] = re[a] - x;
                    im[b] = im[a] - y;
                    re[a] += x;
                    im[a] += y;
                }
            }
        }
        if (!inverse) return;
        const float scale = 1.0f / static_cast<float>(m_size);
        for (size_t i = 0; i < m_size; ++i) {
            re[i] *= scale;
            im[i] *= scale;
        }
    }

private:
    size_t m_size;
    std::vector<float> m_cos, m_sin;
};

} // namespace mkaudio
