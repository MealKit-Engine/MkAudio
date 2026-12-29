#pragma once

// Which vowel a voice says now, for the shape of a mouth: the two lowest resonances of the throat (formants), found by linear prediction, placed between
// those of a, i, u, e, o. It works for any language and needs nothing prepared. Hisses (s, f, sh) count as i: the teeth are nearly shut
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mkaudio {

constexpr size_t kVowels = 5; // a, i, u, e, o

class Vowels {
public:
    explicit Vowels(double rate); // allocates. add() doesn't: it runs on the audio thread
    void add(float sample); // mono
    // Of the last 30 ms, adding up to 1. False: nothing to hear a vowel in, and `out` stays
    bool shares(std::array<float, kVowels>& out);

private:
    std::vector<float> m_filter, m_recent; // of the low-pass, and the samples it goes over (a ring)
    std::vector<double> m_window, m_sound; // m_sound: a ring at the low rate
    std::vector<double> m_frame;
    size_t m_every = 1, m_recentAt = 0, m_soundAt = 0, m_skip = 0;
    double m_rate = 0.0;
};

} // namespace mkaudio
