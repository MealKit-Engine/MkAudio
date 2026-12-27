// A small program that plays one sound from the right on headphones, built twice: mkaudio_probe pans, mkaudio_probe_steam has Steam Audio (MKAUDIO_PROBE_STEAM).
// The second minus the first is what the directions add to a game; CI prints both. Run, the second also says whether they work on that system:
//   mkaudio_probe_steam <a SOFA file>
#include "mkaudio/Mixer.h"

#ifdef MKAUDIO_PROBE_STEAM
#include "mkaudio/SteamSpatializer.h"
#endif

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kRate = 48000;

std::vector<uint8_t> wavOfNoise(uint32_t frames) { // 16-bit mono
    std::vector<uint8_t> out;
    const auto little = [&out](uint32_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
    };
    const auto text = [&out](const char* s) {
        while (*s) out.push_back(static_cast<uint8_t>(*s++));
    };
    text("RIFF");
    little(36 + frames * 2, 4);
    text("WAVEfmt ");
    little(16, 4);
    little(1, 2);
    little(1, 2);
    little(kRate, 4);
    little(kRate * 2, 4);
    little(2, 2);
    little(16, 2);
    text("data");
    little(frames * 2, 4);
    uint32_t seed = 1;
    for (uint32_t i = 0; i < frames; ++i) {
        seed = seed * 1664525u + 1013904223u;
        little((seed >> 16) % 16000u - 8000u, 2);
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    mkaudio::Desc desc;
    desc.noDevice = true;
    desc.seed = 1;
    desc.readFile = [](const std::string&, std::vector<uint8_t>& out) {
        out = wavOfNoise(kRate);
        return true;
    };
    desc.log = [](mkaudio::LogLevel, const std::string& line) { std::printf("%s\n", line.c_str()); };
#ifdef MKAUDIO_PROBE_STEAM
    if (argc < 2) {
        std::printf("usage: mkaudio_probe_steam <a SOFA file>\n");
        return 2;
    }
    std::ifstream in(argv[1], std::ios::binary);
    desc.spatializer = mkaudio::steamSpatializer(std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
#else
    (void)argc;
    (void)argv;
#endif
    mkaudio::Mixer mixer;
    if (!mixer.init(desc)) return 1;
    const bool on = mixer.setHeadphones(true);
    mkaudio::EventDef noise;
    noise.name = "noise";
    noise.clips.push_back({"noise", "noise.wav"});
    mixer.setEvents({noise});
    mixer.setListener({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    mixer.play("noise", {2.0f, 0.0f, 0.0f});
    double left = 0.0, right = 0.0;
    std::vector<float> out(800 * 2);
    for (int i = 0; i < 30; ++i) {
        mixer.update(1.0 / 60.0);
        const uint64_t got = mixer.render(out.data(), 800);
        for (uint64_t f = 0; f < got; ++f) {
            left += static_cast<double>(out[f * 2]) * static_cast<double>(out[f * 2]);
            right += static_cast<double>(out[f * 2 + 1]) * static_cast<double>(out[f * 2 + 1]);
        }
    }
    std::printf("headphones %s, left %.6f, right %.6f\n", on ? "on" : "off", left, right);
#ifdef MKAUDIO_PROBE_STEAM
    return on && left > 0.0 && right > left * 2.0 ? 0 : 1; // the far ear hears it too, more quietly
#else
    return !on && right > left ? 0 : 1;
#endif
}
