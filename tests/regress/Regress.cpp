// Plays a fixed script of format 2 features and prints a hash per 100 ms. Same source against the 0.7.0 library and the new one.
#include "mkaudio/Events.h"
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <chrono>
#include <cmath>
#include <cstdlib>
using namespace mkaudio;
static const char* extra = R"(
event t_random
clips sounds/hit_1.wav sounds/hit_2.wav sounds/hit_3.wav
weights 1 2 3
volumeRandom 0.3
pitchRandom 0.2
delayRandom 0.05
fadeIn 0.02
falloff inverse
doppler 1
event t_seq
clips sounds/hit_1.wav sounds/hit_2.wav sounds/hit_3.wav
container sequence
falloff squared
event t_blend
clips sounds/music_bass.wav sounds/music_drums.wav sounds/music_arp.wav
container blend
param mix
loop true
lowpassAtMin 400
lowpassAtMax 9000
fadeOut 0.2
maxDistance 60
event t_switch
clips sounds/hit_1.wav sounds/jump.wav sounds/bounce.wav
container switch
param surface
event t_repeat
clips sounds/hit_1.wav sounds/hit_2.wav
repeatMin 0.1
repeatMax 0.4
event t_loop
clips sounds/music_bass.wav
loop true
pitchAtMin 0.5
pitchAtMax 2
param rpm
paramMax 100
bus fxbus
event t_line
clips sounds/stinger.wav
bus voice
subtitle s
event t_bank
clips sounds/jump.wav
bank b
)";
int main(int argc, char** argv) {
    const std::string root = argv[1]; const bool music = argc > 2 && !std::strcmp(argv[2], "music");
    EventFile f; std::FILE* in = std::fopen((root + "/assets/sounds.events").c_str(), "rb"); std::string text; char b[4096]; size_t n;
    while ((n = std::fread(b, 1, sizeof b, in)) > 0) text.append(b, n); std::fclose(in);
    text += "\nmixbus fxbus\nparent sfx\nhighpass 90\neqLow 4\neqMid -3\neqHigh 2\ncompressor true\nsidechain voice\nechoTime 0.21\nlimiter true\nreverb true\n";
    text += extra;
    if (!parseEvents(text, f)) return 2;
    std::printf("write %zu\n", std::hash<std::string>{}(writeEvents(f)));
    resolveClips(f, [&](const std::string& c) { return root + "/assets/" + c; });
    Mixer m; Desc d; d.noDevice = true; d.seed = 77; d.maxVoices = 12; if (!m.init(d)) return 3;
    m.setBuses(f.buses); m.setEvents(f.events); m.setSnapshots(f.snapshots); m.setMusic(f.music);
    m.loadBank("b");
    uint64_t h = 1469598103934665603ull; std::vector<float> out(480 * 2);
    Handle blend{}, loop{}, rep{}; 
    if (music) m.playMusic(f.music.at(0).name);
    m.setReverb({0.8f, 0.4f, 0.4f, 1.0f}, 0.5f);
    for (int i = 0; i < 1500; ++i) { // 15 s
        const float t = i * 0.01f;
        m.setListener({std::sin(t) * 3, 0, 0}, {0, 0, 1});
        if (!music) {
            const auto& ev = f.events;
            if (i % 17 == 0) m.play(ev[(i / 17) % ev.size()].name, {std::cos(t * 3) * 8, 1, std::sin(t * 2) * 12}, {{"speed", float(i % 15)}, {"surface", float(i % 3)}});
            if (i == 10) blend = m.play("t_blend", {5, 0, 5}, {{"mix", 0.2f}});
            if (i == 20) loop = m.play("t_loop", {-5, 0, 5});
            if (i == 30) rep = m.play("t_repeat", {0, 0, 5});
            m.setParam(blend, "mix", 0.5f + 0.5f * std::sin(t)); m.setParam(loop, "rpm", 50 + 50 * std::cos(t)); m.setPosition(loop, {std::sin(t * 2) * 40, 0, 5});
            if (i == 400) m.setPosition(blend, {500, 0, 0}); if (i == 600) m.setPosition(blend, {3, 0, 0});
            if (i == 700) m.pause(loop); if (i == 760) m.pause(loop, false); if (i == 800) m.seek(loop, 0.7);
            if (i == 1000) m.stop(blend); if (i == 1100) m.stop(rep, 0.1f);
            if (i % 210 == 0) m.say("t_line", {1, 0, 1});
            std::vector<Emitter> e; m.emitters(e); for (size_t k = 0; k < e.size(); ++k) m.setOcclusion(e[k].handle, k % 3 == 0 ? 1.0f : 0.0f);
        } else { m.setGlobalParam("tension", t / 10); if (i == 900) m.stinger("t_line", Quantize::Bar); }
        if (i == 500) m.setSnapshot("pause", true); if (i == 650) m.setSnapshot("pause", false);
        m.update(0.01); if (m.render(out.data(), 480) != 480) return 4;
        for (float s : out) { uint32_t u; std::memcpy(&u, &s, 4); h = (h ^ u) * 1099511628211ull; }
        if (i % 10 == 9) std::printf("%d %016llx\n", i, (unsigned long long)h);
        if (music) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::printf("culls %zu\n", m.culls().size());
}
