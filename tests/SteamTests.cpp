// Steam Audio's HRTF (mkaudio/SteamSpatializer.h). Only in a build with it, and with its SOFA file
#include "TestKit.h"

#include "mkaudio/SteamSpatializer.h"

#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

using namespace mkaudio;

namespace {

struct Heard {
    std::vector<float> left, right;
};
double power(const std::vector<float>& s) {
    double sum = 0.0;
    for (const float x : s) sum += static_cast<double>(x) * static_cast<double>(x);
    return sum / static_cast<double>(s.size());
}
double decibels(double a, double b) { return 10.0 * std::log10(a / b); }

Heard listen(SpatialEffect& effect, const SpatialSource& source) { // a second of noise
    Heard h;
    uint32_t seed = 1;
    std::vector<float> mono(kSpatialBlock), left(kSpatialBlock), right(kSpatialBlock);
    for (uint32_t block = 0; block < 48000 / kSpatialBlock; ++block) {
        for (float& x : mono) {
            seed = seed * 1664525u + 1013904223u;
            x = static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f * 0.3f;
        }
        float* const out[] = {left.data(), right.data()};
        effect.process(mono.data(), out, kSpatialBlock, source);
        h.left.insert(h.left.end(), left.begin(), left.end());
        h.right.insert(h.right.end(), right.begin(), right.end());
    }
    return h;
}

} // namespace

// Called by main() of MixerTests.cpp in a build with Steam Audio
void steamTests() {
    std::string error;
    CHECK(!steamSpatializer({})->open(48000, kSpatialBlock, 2, error) && !error.empty());
    CHECK(!steamSpatializer(std::vector<uint8_t>(1000, uint8_t{7}))->open(48000, kSpatialBlock, 2, error));

    std::ifstream in(MKAUDIO_TESTS_SOFA, std::ios::binary);
    const std::vector<uint8_t> sofa((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(!sofa.empty());
    const std::shared_ptr<Spatializer> steam = steamSpatializer(sofa);
    CHECK(!steam->create()); // not open yet
    CHECK(!steam->open(48000, kSpatialBlock, 6, error));
    if (!steam->open(48000, kSpatialBlock, 2, error)) {
        CHECK(!"the SOFA file is read");
        return;
    }
    const std::unique_ptr<SpatialEffect> a = steam->create(), b = steam->create();
    CHECK(a && b);
    if (!a || !b) return;
    constexpr double kNoise = 0.03; // its power: 0.3 * 0.3 / 3
    for (const bool cheap : {false, true}) {
        const Heard right = listen(*a, {{1.0f, 0.0f, 0.0f}, 1.0f, cheap}), again = listen(*b, {{1.0f, 0.0f, 0.0f}, 1.0f, cheap});
        CHECK(right.left == again.left && right.right == again.right);
        CHECK(decibels(power(right.right), power(right.left)) > 3.0);
        a->reset();
        b->reset();
        const Heard left = listen(*a, {{-1.0f, 0.0f, 0.0f}, 1.0f, cheap}), ahead = listen(*b, {{0.0f, 0.0f, 1.0f}, 1.0f, cheap});
        CHECK(decibels(power(left.left), power(left.right)) > 3.0);
        CHECK(std::fabs(decibels((power(ahead.left) + power(ahead.right)) * 0.5, kNoise)) < 10.0 && std::fabs(decibels(power(ahead.left), power(ahead.right))) < 3.0);
        a->reset();
        b->reset();
    }
    const Heard nowhere = listen(*a, {{1.0f, 0.0f, 0.0f}, 0.0f, false});
    CHECK(std::fabs(decibels(power(nowhere.left), power(nowhere.right))) < 1.0);
    CHECK(steam->open(44100, kSpatialBlock, 2, error) && steam->create()); // another device. The effects from before still have their table
    (void)listen(*a, {});
}
