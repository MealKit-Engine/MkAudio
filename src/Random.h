#pragma once

#include <cstdint>

namespace mkaudio {

// Cosmetic randomness (PCG32, unrelated to determinism)
struct Random {
    uint64_t state = 0x853c49e6748fea9bull;
    explicit Random(uint64_t seed = 1) { reseed(seed); }
    void reseed(uint64_t seed) {
        state = 0;
        next();
        state += seed;
        next();
    }
    uint32_t next() {
        const uint64_t old = state;
        state = old * 6364136223846793005ull + 1442695040888963407ull;
        const uint32_t shifted = static_cast<uint32_t>(((old >> 18u) ^ old) >> 27u);
        const uint32_t rot = static_cast<uint32_t>(old >> 59u);
        return (shifted >> rot) | (shifted << ((~rot + 1u) & 31u));
    }
    uint32_t below(uint32_t n) { return n ? next() % n : 0; }
    float range(float a, float b) { return a + (b - a) * (static_cast<float>(next() >> 8) / 16777216.0f); }
};

} // namespace mkaudio
