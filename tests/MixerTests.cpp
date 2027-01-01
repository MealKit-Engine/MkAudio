// mkaudio tests: mixes without a device (Desc::noDevice) and pulls output with render(). Clips are WAV files made by the test.
#include "TestKit.h"

#include "mkaudio/Capture.h"
#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"
#include "mkaudio/Mixer.h"

#include <fstream>
#include <chrono>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace {

// Event files: read/write round trip, defaults aren't written, bad lines become messages
void testEventFile() {
    const char* text = "# comment\n@format audio-events 1\n\nmixbus music\nvolume 0.5\n\nmixbus ambience\nparent music\n\n"
                       "event hit\nclips a.wav  b.wav\ncontainer blend\nparam speed\nparamMax 15\nvolumeRandom 0.15\nspatial false\nbus ambience\n"
                       "steal quietest\nmaxInstances 3\nsubtitle sub.hit\nfuture 1\n\nevent hit\nvolume 2\n\nevent bad name\n\nevent quiet\nvolume x\n";
    mkaudio::EventFile f;
    std::vector<mkaudio::ParseMessage> messages;
    CHECK(mkaudio::parseEvents(text, f, &messages));
    CHECK(f.buses.size() == 2 && f.buses[0].name == "music" && f.buses[0].volume == 0.5f && f.buses[1].parent == "music");
    CHECK(f.events.size() == 2 && f.events[0].name == "hit" && f.events[1].name == "quiet");
    const mkaudio::EventDef& hit = f.events[0];
    CHECK(hit.clips.size() == 2 && hit.clips[1].name == "b.wav" && hit.clips[1].file.empty());
    CHECK(hit.container == mkaudio::Container::Blend && hit.param == "speed" && hit.paramMax == 15.0f && !hit.spatial);
    CHECK(hit.steal == mkaudio::Steal::Quietest && hit.maxInstances == 3 && hit.subtitle == "sub.hit" && hit.bus == "ambience");
    size_t errors = 0, warnings = 0;
    for (const auto& m : messages) (m.error ? errors : warnings)++;
    CHECK(errors == 3 && warnings == 1); // duplicate name, bad name, bad value / unknown key

    const std::string written = mkaudio::writeEvents(f);
    CHECK(written.find("\n@format audio-events 2\n") != std::string::npos);
    CHECK(written.find("pitch ") == std::string::npos); // defaults aren't written
    CHECK(written.find("volumeRandom 0.15\n") != std::string::npos && written.find("spatial false\n") != std::string::npos);
    mkaudio::EventFile back;
    CHECK(mkaudio::parseEvents(written, back) && mkaudio::writeEvents(back) == written);

    CHECK(!mkaudio::parseEvents("@format table 1\nrow x\n", back)); // a file of another kind
    CHECK(mkaudio::saveEventFile("mkaudio_test.events", f) && mkaudio::loadEventFile("mkaudio_test.events", back) && back.events.size() == 2);
    std::remove("mkaudio_test.events");

    // Saving over a file keeps its comments, also one above a line that is no longer written
    {
        std::ofstream out("mkaudio_test.events", std::ios::binary);
        out << "@format audio-events 2\n\n# the hit\nevent hit\n# loud on purpose\nvolume 1\nbus ambience\n\n# goes with it\nevent gone\n# the end\n";
    }
    mkaudio::EventFile commented;
    CHECK(mkaudio::loadEventFile("mkaudio_test.events", commented) && commented.events.size() == 2);
    commented.events.pop_back();
    CHECK(mkaudio::saveEventFile("mkaudio_test.events", commented));
    std::ifstream in("mkaudio_test.events", std::ios::binary);
    const std::string kept((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(kept.find("# the hit\nevent hit\n# loud on purpose\nbus ambience\n") != std::string::npos);
    CHECK(kept.find("goes with it") == std::string::npos);
    in.close();
    std::remove("mkaudio_test.events");
    mkaudio::resolveClips(back, [](const std::string& name) { return name == "a.wav" ? std::string("/x/a.wav") : std::string(); });
    CHECK(back.events[0].clips[0].file == "/x/a.wav" && back.events[0].clips[1].file.empty());
}

// Format 2: bus reverb/ducking, snapshots, music, occlusion keys (round trip)
void testEventFile2() {
    const char* text = "@format audio-events 2\n\nmixbus music\nduckBy voice\nduckVolume 0.3\n\nmixbus sfx\nreverb true\n\n"
                       "snapshot pause\nfade 0.5\nvolume music 0.5\nlowpass sfx 800\nlowpass music 600\nvolume x\n\n"
                       "music explore\nstems m/base.ogg m/drums.ogg\nbpm 96\nbeatsPerBar 3\ntransition beat\nstemParam tension\nbpm -1\n\n"
                       "event door\nocclusionVolume 0.2\nocclusionLowpass 500\n";
    mkaudio::EventFile f;
    std::vector<mkaudio::ParseMessage> messages;
    CHECK(mkaudio::parseEvents(text, f, &messages));
    CHECK(messages.size() == 2); // "volume x", "bpm -1"
    CHECK(f.buses.size() == 2 && f.buses[0].duckBy == "voice" && f.buses[0].duckVolume == 0.3f && f.buses[1].reverb);
    CHECK(f.snapshots.size() == 1 && f.snapshots[0].fade == 0.5f && f.snapshots[0].buses.size() == 2);
    CHECK(f.snapshots[0].buses[0].bus == "music" && f.snapshots[0].buses[0].volume == 0.5f && f.snapshots[0].buses[0].lowpass == 600.0f);
    CHECK(f.music.size() == 1 && f.music[0].stems.size() == 2 && f.music[0].bpm == 96.0f && f.music[0].beatsPerBar == 3);
    CHECK(f.music[0].transition == mkaudio::Quantize::Beat && f.music[0].stemParam == "tension");
    CHECK(f.events.size() == 1 && f.events[0].occlusionVolume == 0.2f && f.events[0].occlusionLowpass == 500.0f);
    const std::string written = mkaudio::writeEvents(f);
    CHECK(written.find("\n@format audio-events 2\n") != std::string::npos);
    mkaudio::EventFile back;
    CHECK(mkaudio::parseEvents(written, back) && mkaudio::writeEvents(back) == written);
    mkaudio::resolveClips(back, [](const std::string& name) { return "/x/" + name; });
    CHECK(back.music[0].stems[1].file == "/x/m/drums.ogg");
}

void testSpatialMixMusic() {
    const std::string tone = "mkaudio_test_tone.wav", high = "mkaudio_test_high.wav", silence = "mkaudio_test_silence.wav", blip = "mkaudio_test_blip.wav";
    CHECK(writeWav(tone, 2.0, 220.0));
    CHECK(writeWav(high, 2.0, 8000.0));
    CHECK(writeWav(silence, 2.0, 0.0));
    CHECK(writeWav(blip, 0.05, 440.0));
    mkaudio::Desc desc;
    desc.noDevice = true;
    desc.seed = 3;
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    Recorder rec{mixer, {}};

    std::vector<mkaudio::EventDef> events;
    events.push_back(event("hum", tone));
    events.back().loop = true;
    events.back().spatial = true;
    events.push_back(event("hiss", high));
    events.back().loop = true;
    events.push_back(event("blip", blip));
    events.back().bus = "voice";
    events.push_back(event("hum2d", tone));
    events.back().loop = true;
    events.back().bus = "music";
    mixer.setEvents(events);
    mixer.setListener({0, 0, 0}, {0, 0, 1});

    // Occlusion: quieter (and lowpassed), eased in
    mkaudio::Handle hum = mixer.play("hum", {0, 0, 1});
    rec.run(0.3);
    const float clear = rec.last(0.1);
    std::vector<mkaudio::Emitter> emitters;
    mixer.emitters(emitters);
    CHECK(emitters.size() == 1 && emitters[0].handle.index == hum.index && emitters[0].position.z == 1.0f);
    mixer.setOcclusion(hum, 1.0f);
    rec.run(0.4);
    const float blocked = rec.last(0.1);
    CHECK(clear > 0.1f && blocked < clear * 0.5f && blocked > clear * 0.1f);
    std::vector<mkaudio::VoiceInfo> voices;
    mixer.voices(voices);
    CHECK(voices.size() == 1 && voices[0].occlusion > 0.99f);
    mixer.stop(hum);

    // Reverb on a bus: a short sound leaves a tail; without reverb it's silent after the sound
    rec.run(0.2);
    mixer.play2D("blip");
    rec.run(0.3);
    CHECK(rec.last(0.1) < 0.0005f);
    mkaudio::BusDef voiceBus;
    voiceBus.name = "voice";
    voiceBus.reverb = true;
    mixer.setBuses({voiceBus});
    mixer.setReverb({0.8f, 0.3f, 0.8f, 1.0f}, 0.0f);
    rec.run(0.1);
    mixer.play2D("blip");
    rec.run(0.3);
    CHECK(rec.last(0.1) > 0.001f);
    CHECK(busInfo(mixer, "voice").reverb && mixer.reverb().wet == 0.8f);
    mixer.setReverb({}, 0.0f);
    rec.run(0.5);
    CHECK(rec.last(0.1) < 0.0005f);

    // Ducking: music goes down while voice sounds, then comes back
    mkaudio::BusDef musicBus;
    musicBus.name = "music";
    musicBus.duckBy = "voice";
    musicBus.duckVolume = 0.25f;
    musicBus.duckAttack = 0.0f;
    musicBus.duckRelease = 0.1f;
    mixer.setBuses({musicBus});
    mkaudio::Handle bed = mixer.play2D("hum2d");
    rec.run(0.2);
    CHECK(busInfo(mixer, "music").duck == 1.0f);
    mixer.play2D("blip");
    rec.run(1.0 / 30.0);
    CHECK(std::fabs(busInfo(mixer, "music").duck - 0.25f) < 0.01f);
    rec.run(0.4);
    CHECK(busInfo(mixer, "music").duck == 1.0f);
    mixer.stop(bed);

    // Snapshots: volume and lowpass, faded, several at once
    mkaudio::SnapshotDef pause;
    pause.name = "pause";
    pause.fade = 0.1f;
    pause.buses.push_back({"sfx", 1.0f, 300.0f});
    mkaudio::SnapshotDef mute;
    mute.name = "mute";
    mute.fade = 0.0f;
    mute.buses.push_back({"sfx", 0.0f, 0.0f});
    mixer.setSnapshot("pause", true); // before it's defined: kept by name
    mixer.setSnapshots({pause, mute});
    CHECK(mixer.snapshot("pause"));
    mixer.setSnapshot("pause", false);
    mkaudio::Handle hiss = mixer.play2D("hiss");
    rec.run(0.3);
    const float open = rec.last(0.1);
    mixer.setSnapshot("pause", true);
    rec.run(0.3);
    CHECK(open > 0.1f && rec.last(0.1) < open * 0.1f && busInfo(mixer, "sfx").lowpass > 0.0f);
    mixer.setSnapshot("pause", false);
    mixer.setSnapshot("mute", true);
    rec.run(0.3);
    CHECK(rec.last(0.1) < 0.001f && busInfo(mixer, "sfx").snapshot == 0.0f);
    mixer.setSnapshot("mute", false);
    rec.run(0.1);
    CHECK(busInfo(mixer, "sfx").snapshot == 1.0f && busInfo(mixer, "sfx").lowpass == 0.0f);
    mixer.stop(hiss);
    rec.run(0.1);

    // Music: the switch lands on the next bar, to the frame
    std::vector<mkaudio::MusicDef> music(3);
    music[0].name = "loud";
    music[0].stems = {{"tone", tone}};
    music[0].bpm = 600.0f; // a beat is 4800 frames, a bar 19200
    music[0].crossfade = 0.01f;
    music[1] = music[0];
    music[1].name = "quiet";
    music[1].stems = {{"silence", silence}};
    music[2] = music[0];
    music[2].name = "layers";
    music[2].stems = {{"silence", silence}, {"tone", tone}};
    music[2].stemParam = "tension";
    music[2].stemFade = 0.1f;
    mixer.setMusic(music);
    mixer.playMusic("missing");
    CHECK(culls(mixer, "missing", "missing music") == 1);
    const size_t base = rec.left.size();
    mixer.playMusic("loud");
    rec.run(0.15);
    CHECK(mixer.music().track == "loud" && mixer.music().bpm == 600.0f);
    mixer.playMusic("quiet");
    CHECK(mixer.music().track == "loud" && mixer.music().next == "quiet");
    rec.run(0.5);
    CHECK(mixer.music().track == "quiet" && mixer.music().next.empty());
    // "loud" started 50 ms (lookahead) after base, the next bar is 19200 frames later
    const size_t start = base + 2400, bar = start + 19200;
    CHECK(rec.peak(start + 2000, start + 4000) > 0.1f);
    CHECK(rec.peak(bar - 1500, bar - 1) > 0.1f);             // still the old track right before the bar
    CHECK(rec.peak(bar + 480 + 64, bar + 9000) < 0.0005f);  // gone after the crossfade
    const mkaudio::MusicInfo info = mixer.music();
    CHECK(info.beatsPerBar == 4 && info.beat >= 0.0f && info.beat < 4.0f);

    // Stinger on the next beat of the playing track ("quiet" starts at the bar)
    rec.run(0.03);
    const size_t before = rec.left.size();
    mixer.stinger("blip", mkaudio::Quantize::Beat);
    rec.run(0.3);
    size_t first = 0;
    for (size_t i = before; i < rec.left.size() && !first; ++i)
        if (std::fabs(rec.left[i]) > 0.001f) first = i;
    CHECK(first > 0 && (first - bar) % 4800 < 64);

    // Stems follow a parameter: the second stem comes in with tension
    mixer.playMusic("layers", mkaudio::Quantize::Immediate);
    rec.run(0.3);
    CHECK(mixer.music().track == "layers" && rec.last(0.1) < 0.0005f);
    mixer.setGlobalParam("tension", 1.0f);
    rec.run(0.3);
    CHECK(rec.last(0.1) > 0.1f);
    mixer.stopMusic(0.05f);
    rec.run(0.3);
    CHECK(mixer.music().track.empty() && rec.last(0.1) < 0.0005f);

    mixer.shutdown();
    for (const std::string& f : {tone, high, silence, blip}) std::remove(f.c_str());
}

} // namespace

// Desc::readFile: clips come from memory (MealKit pack files), not from disk
void testReadFile() {
    const std::string disk = "mkaudio_test_packed.wav";
    CHECK(writeWav(disk, 0.3, 440.0));
    std::vector<uint8_t> bytes;
    if (FILE* f = std::fopen(disk.c_str(), "rb")) {
        uint8_t buffer[4096];
        size_t n = 0;
        while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0) bytes.insert(bytes.end(), buffer, buffer + n);
        std::fclose(f);
    }
    std::remove(disk.c_str());
    CHECK(!bytes.empty());
    int reads = 0;
    mkaudio::Desc desc;
    desc.noDevice = true;
    desc.readFile = [&](const std::string& path, std::vector<uint8_t>& out) {
        if (path != "pack/beep.wav") return false;
        ++reads;
        out = bytes;
        return true;
    };
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    std::vector<mkaudio::EventDef> events;
    events.push_back(event("beep", "pack/beep.wav"));
    mkaudio::EventDef stream = event("stream", "pack/beep.wav");
    stream.stream = true;
    events.push_back(stream);
    events.push_back(event("gone", "pack/gone.wav"));
    mixer.setEvents(events);
    mixer.play2D("beep");
    CHECK(frame(mixer) > 0.05f);
    mixer.stopAll();
    for (int i = 0; i < 3; ++i) frame(mixer);
    mixer.play2D("stream");
    CHECK(frame(mixer) > 0.05f);
    CHECK(reads >= 2);
    mixer.stopAll();
}

// Audition: playFile plays a file without an event, replaces the previous one, stays hidden and survives setEvents; peaks reads a waveform
void testAudition() {
    const std::string file = "mkaudio_test_audition.wav";
    CHECK(writeWav(file, 0.5, 330.0));
    mkaudio::Desc desc;
    desc.noDevice = true;
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    std::vector<float> peaks;
    double seconds = 0.0;
    CHECK(mixer.peaks(file, 20, peaks, seconds) && peaks.size() == 20 && std::fabs(seconds - 0.5) < 0.01);
    CHECK(peaks[0] > 0.3f && peaks[19] > 0.3f && peaks[10] < 0.6f);
    CHECK(!mixer.peaks("mkaudio_missing.wav", 20, peaks, seconds) && peaks.empty());
    mkaudio::Handle first = mixer.playFile(file, 1.0f);
    CHECK(frame(mixer) > 0.05f);
    CHECK(mixer.playing(first));
    CHECK(mixer.eventNames().empty());
    mixer.setEvents({}); // the audition survives a definitions reload
    mkaudio::Handle second = mixer.playFile(file, 0.5f);
    frame(mixer);
    CHECK(!mixer.playing(first) && mixer.playing(second));
    mixer.shutdown();
    std::remove(file.c_str());
}

// Golden renders: the same event renders the same envelope, a text round trip keeps it, and a volume change is a difference
void testGolden() {
    const std::string file = "mkaudio_test_golden.wav";
    CHECK(writeWav(file, 0.4, 330.0));
    mkaudio::EventFile events;
    events.events.push_back(event("tone", file));
    mkaudio::EventDef loop = event("drone", file);
    loop.loop = true;
    events.events.push_back(loop);
    mkaudio::Envelope a, b;
    std::string error;
    CHECK(mkaudio::renderEnvelope(events, "tone", a, error));
    CHECK(mkaudio::renderEnvelope(events, "tone", b, error));
    // 0.4 s of tone = 40 blocks of 10 ms (a frame or two of start/stop slack)
    CHECK(a.rms.size() >= 38 && a.rms.size() <= 46 && a.rms[10] > -20.0f && a.rms[10] < -3.0f);
    CHECK(mkaudio::compareEnvelopes(a, b).same);
    mkaudio::Envelope parsed;
    CHECK(mkaudio::parseEnvelope(mkaudio::writeEnvelope(a), parsed, error) && parsed.event == "tone" && parsed.rms == a.rms &&
          parsed.peak == a.peak);
    CHECK(!mkaudio::parseEnvelope("rms 1 2\n", parsed, error)); // no format line

    events.events[0].volume = 0.5f; // -6 dB
    CHECK(mkaudio::renderEnvelope(events, "tone", b, error));
    const mkaudio::GoldenDiff quieter = mkaudio::compareEnvelopes(a, b);
    CHECK(!quieter.same && quieter.reason.find("rms at") == 0);
    b = a;
    b.rms.resize(a.rms.size() / 2);
    b.peak.resize(a.peak.size() / 2);
    CHECK(mkaudio::compareEnvelopes(a, b).reason.find("length") == 0);

    CHECK(mkaudio::renderEnvelope(events, "drone", b, error) && b.rms.size() >= 195 && b.rms.size() <= 230); // loops: 2 s (+ fade)
    CHECK(!mkaudio::renderEnvelope(events, "nope", b, error));
    std::remove(file.c_str());
}

// Files bigger than Desc::maxFileBytes are refused (disk and pack), and damaged or hostile Ogg/WAV files fail cleanly (the stb_vorbis review)
void testFileLimitAndBrokenFiles() {
    const std::string wav = "mkaudio_test_big.wav";
    CHECK(writeWav(wav, 1.0, 330.0)); // about 94 KB
    std::vector<std::string> log;
    mkaudio::Desc desc;
    desc.noDevice = true;
    desc.log = [&](mkaudio::LogLevel, const std::string& text) { log.push_back(text); };
    std::vector<float> bins;
    double seconds = 0.0;
    {
        desc.maxFileBytes = 1 << 20; // fits
        mkaudio::Mixer mixer;
        CHECK(mixer.init(desc) && mixer.peaks(wav, 16, bins, seconds));
    }
    {
        desc.maxFileBytes = 50000; // does not fit
        mkaudio::Mixer mixer;
        CHECK(mixer.init(desc) && !mixer.peaks(wav, 16, bins, seconds));
        bool warned = false;
        for (const auto& l : log) warned = warned || l.find("too big") != std::string::npos;
        CHECK(warned);
    }
    {
        desc.maxFileBytes = 50000; // the same limit for a file read from a pack
        desc.readFile = [&](const std::string&, std::vector<uint8_t>& out) {
            out.assign(100000, 0);
            return true;
        };
        mkaudio::Mixer mixer;
        CHECK(mixer.init(desc) && !mixer.peaks("pack/clip.wav", 16, bins, seconds));
    }
    std::remove(wav.c_str());

    // Fuzz: random bytes, an Ogg page header followed by random bytes, and a truncated or flipped real WAV. Only "does not crash" and
    // "returns false or sane numbers" are checked
    desc.maxFileBytes = 1 << 20;
    desc.readFile = nullptr;
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    unsigned rng = 12345u;
    auto next = [&] {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
    };
    const std::string fuzz = "mkaudio_test_fuzz.ogg";
    int opened = 0;
    for (int i = 0; i < 400; ++i) {
        std::vector<unsigned char> data;
        const unsigned kind = next() % 3;
        if (kind == 0) {
            data.resize(next() % 4000);
        } else if (kind == 1) {
            const unsigned char head[] = {'O', 'g', 'g', 'S', 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 30,
                                          1, 'v', 'o', 'r', 'b', 'i', 's', 0, 0, 0, 0, 1, 0x44, 0xAC, 0, 0};
            data.assign(head, head + sizeof(head));
            data.resize(sizeof(head) + next() % 3000);
        } else {
            data.assign(4096, 0);
            data[0] = 'R'; data[1] = 'I'; data[2] = 'F'; data[3] = 'F';
        }
        for (size_t k = (kind == 1 ? 44 : 0); k < data.size(); ++k)
            if (kind != 2 || (next() & 7) == 0) data[k] = static_cast<unsigned char>(next());
        FILE* f = std::fopen(fuzz.c_str(), "wb");
        CHECK(f != nullptr);
        if (!f) break;
        std::fwrite(data.data(), 1, data.size(), f);
        std::fclose(f);
        if (mixer.peaks(fuzz, 8, bins, seconds)) {
            ++opened;
            CHECK(seconds >= 0.0 && seconds < 3600.0);
        }
    }
    (void)opened;
    std::remove(fuzz.c_str());
}

// A file that can't be read is asked about once; after it was repaired it plays. Opening it again and again wrote to freed memory
void testUnreadable() {
    const std::string file = "mkaudio_t_unreadable.wav", good = "mkaudio_t_readable.wav";
    CHECK(writeWav(good, 0.3, 440.0));
    std::vector<uint8_t> bytes(static_cast<size_t>(std::filesystem::file_size(good)));
    if (FILE* f = std::fopen(good.c_str(), "rb")) {
        CHECK(std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size());
        std::fclose(f);
    }
    const std::string junk = "RIFFgarbage not a wav at all";
    for (const bool packed : {false, true}) {
        if (FILE* f = std::fopen(file.c_str(), "wb")) {
            std::fputs(junk.c_str(), f);
            std::fclose(f);
        }
        std::vector<uint8_t> pack(junk.begin(), junk.end());
        mkaudio::Desc desc;
        desc.noDevice = true;
        if (packed)
            desc.readFile = [&](const std::string&, std::vector<uint8_t>& out) {
                out = pack;
                return true;
            };
        mkaudio::Mixer mixer;
        CHECK(mixer.init(desc));
        const mkaudio::EventDef a = event("a", file), b = event("b", file);
        mkaudio::EventDef c = event("c", file);
        c.stream = true;
        mkaudio::MusicDef song;
        song.name = "song";
        song.stems = {{"stem", file}};
        mixer.setMusic({song});
        for (int i = 0; i < 3; ++i) {
            mixer.setEvents(i ? std::vector<mkaudio::EventDef>{a, b, c} : std::vector<mkaudio::EventDef>{a});
            for (const char* name : {"a", "b", "c"}) mixer.play2D(name);
            mixer.playMusic("song");
            CHECK(frame(mixer) == 0.0f);
        }
        if (packed) pack = bytes;
        else std::filesystem::copy_file(good, file, std::filesystem::copy_options::overwrite_existing);
        mixer.setEvents({a, b, c});
        for (const char* name : {"a", "b", "c"}) {
            mixer.stopAll();
            for (int i = 0; i < 4; ++i) frame(mixer);
            mixer.play2D(name);
            CHECK(frame(mixer) > 0.05f);
        }
    }
    for (const std::string& f : {file, good}) std::remove(f.c_str());
}

// PCM streams (voice chat) play on a bus and respect its volume; the microphone ring buffer works without a device
void testStreamAndCapture() {
    mkaudio::Desc desc;
    desc.noDevice = true;
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    const uint32_t stream = mixer.openStream("voice");
    CHECK(stream != 0);
    std::vector<float> tone(9600);
    for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.5f * std::sin(static_cast<float>(i) * 0.1f);
    CHECK(mixer.pushStream(stream, tone.data(), static_cast<uint32_t>(tone.size())) == tone.size());
    CHECK(mixer.streamBuffered(stream) == tone.size());
    std::vector<float> out(2 * 4800);
    auto peak = [&] {
        float p = 0.0f;
        for (float v : out) p = std::max(p, std::fabs(v));
        return p;
    };
    CHECK(mixer.render(out.data(), 4800) == 4800);
    CHECK(peak() > 0.2f); // heard on both channels
    CHECK(mixer.streamBuffered(stream) < tone.size());
    mixer.setBusVolume("voice", 0.0f);
    mixer.render(out.data(), 4800); // pull what is left with the bus off
    mixer.setBusVolume("voice", 1.0f);
    for (int i = 0; i < 4; ++i) mixer.render(out.data(), 4800); // whatever the pipeline had read ahead plays out
    CHECK(mixer.streamBuffered(stream) == 0 && peak() == 0.0f); // dry stream: silence
    CHECK(mixer.openStream("voice", 100) == 0);
    mixer.closeStream(stream);
    CHECK(mixer.pushStream(stream, tone.data(), 10) == 0);
    mixer.shutdown();

    mkaudio::Capture cap;
    mkaudio::CaptureDesc cd;
    cd.noDevice = true;
    CHECK(!cap.ready() && cap.available() == 0);
    CHECK(cap.open(cd) && cap.ready());
    cap.inject(tone.data(), 1000);
    CHECK(cap.available() == 1000);
    float buf[400];
    CHECK(cap.read(buf, 400) == 400 && buf[10] == tone[10]);
    CHECK(cap.available() == 600 && cap.read(buf, 400) == 400 && buf[0] == tone[400]);
    std::vector<float> many(70000, 0.25f);
    cap.inject(many.data(), 70000); // more than the ring holds: the oldest is dropped
    CHECK(cap.available() <= 65536);
    cap.close();
    CHECK(!cap.ready());
}

// A spatial stream is panned and attenuated through the listener: left of the listener is louder on the left, right on the right, far is quiet
void testSpatialStream() {
    mkaudio::Desc desc;
    desc.noDevice = true;
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    mixer.setListener({0, 0, 0}, {0, 0, -1});
    auto energy = [&](float x, float z, float& left, float& right) {
        const uint32_t stream = mixer.openStream("voice", 48000, true);
        CHECK(stream != 0);
        mixer.setStreamPosition(stream, {x, 0, z}, 1.0f, 20.0f);
        std::vector<float> tone(4800);
        for (size_t i = 0; i < tone.size(); ++i) tone[i] = 0.5f * std::sin(static_cast<float>(i) * 0.2f);
        mixer.pushStream(stream, tone.data(), static_cast<uint32_t>(tone.size()));
        std::vector<float> out(2 * 4800);
        mixer.render(out.data(), 4800);
        left = right = 0.0f;
        for (size_t i = 0; i + 1 < out.size(); i += 2) {
            left += out[i] * out[i];
            right += out[i + 1] * out[i + 1];
        }
        mixer.closeStream(stream);
    };
    float aL, aR, bL, bR, farL, farR;
    energy(-5.0f, -1.0f, aL, aR);
    energy(5.0f, -1.0f, bL, bR);
    energy(-5.0f, -15.0f, farL, farR);
    CHECK(aL > 0.0f && bR > 0.0f);
    CHECK((aL > aR * 1.5f) != (bL > bR * 1.5f)); // the two sides are opposite: one favours left, the other right
    CHECK(aL + aR > farL + farR); // a talker farther away is quieter
    mixer.shutdown();
}

// BS.1770 meter: a 1 kHz sine at -23 dBFS on both channels reads -23 LUFS (EBU Tech 3341 case 1) at any rate, quiet parts are gated out,
// and the true peak finds what lies between samples
void testLoudness() {
    for (const uint32_t rate : {44100u, 48000u, 96000u}) {
        mkaudio::LoudnessMeter meter(rate);
        std::vector<float> s(rate * 2);
        const auto fill = [&](double db, double hz, double phase) {
            for (uint32_t i = 0; i < rate; ++i)
                s[i * 2] = s[i * 2 + 1] = static_cast<float>(std::pow(10.0, db / 20.0) * std::sin(i * hz * 6.283185307179586 / rate + phase));
        };
        fill(-23.0, 1000.0, 0.0);
        for (int i = 0; i < 5; ++i) meter.process(s.data(), rate, 2);
        mkaudio::LoudnessInfo info = meter.info();
        CHECK(std::fabs(info.momentary + 23.0f) < 0.1f && std::fabs(info.shortTerm + 23.0f) < 0.1f && std::fabs(info.integrated + 23.0f) < 0.1f);
        CHECK(std::fabs(info.truePeak + 23.0f) < 0.2f && std::fabs(info.seconds - 5.0f) < 0.01f);
        fill(-50.0, 1000.0, 0.0); // more than 10 LU under the average: gated
        for (int i = 0; i < 5; ++i) meter.process(s.data(), rate, 2);
        info = meter.info();
        CHECK(std::fabs(info.integrated + 23.0f) < 0.3f && std::fabs(info.shortTerm + 50.0f) < 0.2f && std::fabs(info.maxMomentary + 23.0f) < 0.1f);
        meter.reset(rate);
        CHECK(meter.info().integrated == mkaudio::kLoudnessFloor && meter.info().truePeak == mkaudio::kLoudnessFloor);
        fill(-6.0, rate / 4.0, 0.785398); // every sample is 3 dB under the wave's top
        meter.process(s.data(), rate, 2);
        CHECK(std::fabs(meter.info().truePeak + 6.0f) < 0.3f);
    }
    // 5.1: the surrounds count 1.5 dB more, the LFE not at all
    const auto one = [](uint32_t channel) {
        mkaudio::LoudnessMeter meter(48000);
        std::vector<float> s(48000 * 6);
        for (uint32_t i = 0; i < 48000; ++i) s[i * 6 + channel] = 0.1f * static_cast<float>(std::sin(i * 1000.0 * 6.283185307179586 / 48000));
        meter.process(s.data(), 48000, 6);
        return meter.info().momentary;
    };
    CHECK(closeTo(one(0), one(2), 0.01) && closeTo(one(5) - one(0), 1.49, 0.02) && one(3) == mkaudio::kLoudnessFloor);
}

// Limiter: many loud sounds at once stay under the ceiling without it changing a quiet one, and the offline measures see it
void testLimiter() {
    const std::string file = "mkaudio_test_limiter.wav";
    CHECK(writeWav(file, 0.5, 440.0)); // peaks at -6.2 dB
    mkaudio::Desc desc;
    desc.noDevice = true;
    desc.seed = 1;
    const auto loudest = [&](bool limiter, int copies, float* gain = nullptr, mkaudio::LoudnessInfo* loudness = nullptr) {
        mkaudio::Mixer mixer;
        CHECK(mixer.init(desc));
        mkaudio::BusDef master;
        master.name = "master";
        master.limiter = limiter;
        master.ceiling = -3.0f;
        mixer.setBuses({master});
        std::vector<mkaudio::EventDef> events;
        for (int i = 0; i < copies; ++i) events.push_back(event(("e" + std::to_string(i)).c_str(), file));
        mixer.setEvents(events);
        mixer.setLoudnessMeter(loudness != nullptr);
        for (const mkaudio::EventDef& e : events) mixer.play2D(e.name);
        float peak = 0.0f, low = 1.0f;
        std::vector<mkaudio::BusInfo> buses;
        for (int i = 0; i < 36; ++i) {
            peak = std::fmax(peak, frame(mixer));
            mixer.buses(buses);
            low = std::fmin(low, buses[0].limiterGain);
        }
        CHECK(buses[0].limiter == limiter);
        if (gain) *gain = low;
        if (loudness) *loudness = mixer.loudness();
        else CHECK(mixer.loudness().seconds == 0.0f); // off: nothing measured
        return peak;
    };
    const float ceiling = std::pow(10.0f, -3.0f / 20.0f);
    float gain = 1.0f;
    mkaudio::LoudnessInfo loudness;
    CHECK(loudest(false, 4) > 1.5f);
    CHECK(loudest(true, 4, &gain, &loudness) <= ceiling + 1e-5f && gain < 0.5f);
    CHECK(loudness.seconds > 0.4f && loudness.truePeak < -2.5f && loudness.truePeak > -4.0f && loudness.maxMomentary > -12.0f);
    const float alone = loudest(true, 1, &gain);
    CHECK(gain == 1.0f && std::fabs(alone - loudest(false, 1)) < 1e-4f);

    mkaudio::EventFile f;
    std::vector<mkaudio::ParseMessage> messages;
    CHECK(mkaudio::parseEvents("@format audio-events 2\n\nmixbus master\nlimiter true\nceiling -2\n", f, &messages) && messages.empty());
    CHECK(f.buses[0].limiter && f.buses[0].ceiling == -2.0f);
    CHECK(mkaudio::writeEvents(f).find("limiter true\nceiling -2\n") != std::string::npos);
    f.events.push_back(event("tone", file));
    f.events[0].stream = true;
    mkaudio::MusicDef music;
    music.name = "song";
    music.stems = {{"a", file}, {"b", file}, {"c", file}};
    f.music.push_back(music);
    mkaudio::LoudnessInfo one, song;
    std::string error;
    CHECK(mkaudio::measureEvent(f, "tone", one, error) && std::fabs(one.truePeak + 6.2f) < 0.2f && one.maxMomentary > -12.0f);
    CHECK(mkaudio::measureMusic(f, "song", song, error) && song.seconds > 29.0f && song.integrated > one.maxMomentary + 1.0f && song.truePeak < -1.7f);
    CHECK(!mkaudio::measureEvent(f, "nope", one, error) && !mkaudio::measureMusic(f, "tone", one, error));
    std::remove(file.c_str());
}

// ---------------------------------------------------------------- 0.7

void testEventFile3() {
    const char* text = "@format audio-events 2\n\nmixbus sfx\ncompressor true\nsidechain voice\nhighpass 80\neqLow -3\neqMidHz 800\ncompRatio 8\nechoTime 0.25\n\n"
                       "music song\nstems a.ogg\nloopStart 4\nloopEnd 12.5\n\n"
                       "event birds\nclips a.wav b.wav\nweights 2 0.5\ndelay 0.1\ndelayRandom 0.2\nfadeIn 0.3\nfadeOut 0.4\nrepeatMin 2\nrepeatMax 5\n"
                       "falloff inverse\ndoppler 1\nbank forest\nlineWait 3\n\nevent steps\nclips a.wav\ncontainer sequence\nweights 1 x\nfalloff round\n";
    mkaudio::EventFile f;
    std::vector<mkaudio::ParseMessage> messages;
    CHECK(mkaudio::parseEvents(text, f, &messages));
    CHECK(messages.size() == 2 && messages[0].error && messages[1].error); // "weights 1 x", "falloff round"
    const mkaudio::BusDef& b = f.buses[0];
    CHECK(b.compressor && b.sidechain == "voice" && b.highpass == 80.0f && b.eqLow == -3.0f && b.eqMidHz == 800.0f && b.compRatio == 8.0f && b.echoTime == 0.25f);
    CHECK(f.music[0].loopStart == 4.0f && f.music[0].loopEnd == 12.5f);
    const mkaudio::EventDef& e = f.events[0];
    CHECK(e.weights == std::vector<float>({2.0f, 0.5f}) && e.delay == 0.1f && e.delayRandom == 0.2f && e.fadeIn == 0.3f && e.fadeOut == 0.4f);
    CHECK(e.repeatMin == 2.0f && e.repeatMax == 5.0f && e.falloff == mkaudio::Falloff::Inverse && e.doppler == 1.0f && e.bank == "forest" && e.lineWait == 3.0f);
    CHECK(f.events[1].container == mkaudio::Container::Sequence && f.events[1].weights.empty() && f.events[1].falloff == mkaudio::Falloff::Linear);
    const std::string written = mkaudio::writeEvents(f);
    mkaudio::EventFile back;
    messages.clear();
    CHECK(mkaudio::parseEvents(written, back, &messages) && messages.empty() && mkaudio::writeEvents(back) == written);
    CHECK(back.events[0].weights == e.weights && back.buses[0].sidechain == "voice" && back.music[0].loopEnd == 12.5f);
}

void testContainersAndTiming() {
    const std::string files[3] = {"mkaudio_t_200.wav", "mkaudio_t_400.wav", "mkaudio_t_800.wav"};
    for (int i = 0; i < 3; ++i) CHECK(writeWav(files[i], 0.2, 200.0 * (1 << i)));
    Quiet q;
    mkaudio::EventDef e = event("steps", files[0]);
    e.clips.push_back({"b", files[1]});
    e.clips.push_back({"c", files[2]});
    e.container = mkaudio::Container::Sequence;
    mkaudio::EventDef only = e, never = e;
    only.name = "only";
    only.container = never.container = mkaudio::Container::Random;
    only.weights = {0.0f, 1.0f, 0.0f};
    never.name = "never";
    never.weights = {1.0f, 0.0f}; // the third has no number: 1
    mkaudio::EventDef late = event("late", files[1]);
    late.delay = 0.1f;
    late.fadeIn = 0.1f;
    mkaudio::EventDef hum = event("hum", files[1]);
    hum.loop = true;
    hum.fadeOut = 0.2f;
    mkaudio::EventDef birds = event("birds", files[0]);
    birds.clips.push_back({"b", files[2]});
    birds.repeatMin = birds.repeatMax = 0.3f;
    q.mixer.setEvents({e, only, never, late, hum, birds});

    const auto hz = [&](const char* name) {
        q.mixer.play2D(name);
        return hzOf(renderLeft(q.mixer, 0.3), 0.02, 0.15);
    };
    for (const double expected : {200.0, 400.0, 800.0, 200.0}) CHECK(closeTo(hz("steps"), expected, 8.0));
    int other = 0;
    for (int i = 0; i < 8; ++i) {
        CHECK(closeTo(hz("only"), 400.0, 8.0));
        other += closeTo(hz("never"), 400.0, 8.0) ? 1 : 0;
    }
    CHECK(other == 0);

    q.mixer.play2D("late");
    std::vector<float> s = renderLeft(q.mixer, 0.4);
    CHECK(peakOf(s, 0.0, 0.099) < 0.001f && peakOf(s, 0.1, 0.125) > 0.02f && peakOf(s, 0.1, 0.125) < 0.2f && peakOf(s, 0.21, 0.28) > 0.45f);

    const mkaudio::Handle h = q.mixer.play2D("hum");
    renderLeft(q.mixer, 0.3);
    q.mixer.stop(h); // no fade asked for: the event's
    s = renderLeft(q.mixer, 0.3);
    CHECK(peakOf(s, 0.08, 0.12) > 0.1f && peakOf(s, 0.08, 0.12) < 0.4f && peakOf(s, 0.25, 0.3) < 0.001f && !q.mixer.playing(h));

    const mkaudio::Handle bird = q.mixer.play2D("birds");
    s = renderLeft(q.mixer, 2.4); // 0.2 s of sound, 0.3 s of silence
    int bursts = 0;
    bool on = false;
    for (double t = 0.0; t < 2.4; t += 0.02) {
        const bool now = peakOf(s, t, t + 0.02) > 0.05f;
        bursts += now && !on;
        on = now;
    }
    CHECK(bursts >= 4 && bursts <= 5 && q.mixer.playing(bird));
    std::vector<mkaudio::VoiceInfo> voices;
    bool waited = false;
    renderLeft(q.mixer, 0.6, [&](int) {
        q.mixer.voices(voices);
        waited = waited || (voices.size() == 1 && voices[0].waiting);
    });
    CHECK(waited);
    q.mixer.stop(bird);
    renderLeft(q.mixer, 0.1);
    CHECK(peakOf(renderLeft(q.mixer, 1.0), 0.0, 1.0) < 0.001f && !q.mixer.playing(bird));
    for (const std::string& f : files) std::remove(f.c_str());
}

void testDistance() {
    using mkaudio::Falloff;
    for (const Falloff f : {Falloff::Linear, Falloff::Inverse, Falloff::Squared}) {
        CHECK(mkaudio::attenuation(f, 2.0f, 40.0f, 1.0f) == 1.0f && mkaudio::attenuation(f, 2.0f, 40.0f, 2.0f) == 1.0f);
        CHECK(mkaudio::attenuation(f, 2.0f, 40.0f, 40.0f) == 0.0f && mkaudio::attenuation(f, 2.0f, 40.0f, 90.0f) == 0.0f);
        for (float d = 2.0f; d < 40.0f; d += 1.0f) CHECK(mkaudio::attenuation(f, 2.0f, 40.0f, d) >= mkaudio::attenuation(f, 2.0f, 40.0f, d + 1.0f));
    }
    const std::string file = "mkaudio_t_far.wav";
    CHECK(writeWav(file, 1.5, 500.0));
    const auto make = [&](const char* name, Falloff falloff, float doppler) {
        mkaudio::EventDef e = event(name, file);
        e.spatial = true;
        e.minDistance = 2.0f;
        e.maxDistance = 42.0f;
        e.falloff = falloff;
        e.doppler = doppler;
        e.occlusionLowpass = 0.0f;
        return e;
    };
    const auto played = [&](const mkaudio::EventDef& e, float z, float speed, bool flat = false, float listener = 0.0f) {
        Quiet q;
        q.mixer.setEvents({e});
        q.mixer.setListener({0, 0, listener}, {0, 0, 1});
        const mkaudio::Handle h = flat ? q.mixer.play2D(e.name) : q.mixer.play(e.name, {0, 0, z});
        return renderLeft(q.mixer, 1.0, [&](int i) {
            if (speed != 0.0f) q.mixer.setPosition(h, {0, 0, z + speed * static_cast<float>(i) / 60.0f});
        });
    };
    const float full = peakOf(played(make("e", Falloff::Linear, 0.0f), 2.0f, 0.0f), 0.2, 0.9);
    CHECK(closeTo(peakOf(played(make("e", Falloff::Linear, 0.0f), 22.0f, 0.0f), 0.2, 0.9) / full, 0.5, 0.02));
    CHECK(closeTo(peakOf(played(make("e", Falloff::Squared, 0.0f), 22.0f, 0.0f), 0.2, 0.9) / full, 0.25, 0.02));
    CHECK(closeTo(peakOf(played(make("e", Falloff::Inverse, 0.0f), 22.0f, 0.0f), 0.2, 0.9) / full,
               mkaudio::attenuation(Falloff::Inverse, 2.0f, 42.0f, 22.0f), 0.01));
    // 34.3 m/s is a tenth of the speed of sound: 1/0.9 coming closer, 1/1.1 going away
    CHECK(closeTo(hzOf(played(make("e", Falloff::Linear, 1.0f), 40.0f, -34.3f), 0.4, 0.9), 555.6, 6.0));
    CHECK(closeTo(hzOf(played(make("e", Falloff::Linear, 1.0f), 3.0f, 34.3f), 0.4, 0.9), 454.5, 6.0));
    CHECK(closeTo(hzOf(played(make("e", Falloff::Linear, 0.0f), 40.0f, -34.3f), 0.4, 0.9), 500.0, 2.0));
    // play2D of a 3D event is heard wherever the listener is
    CHECK(peakOf(played(make("e", Falloff::Linear, 0.0f), 0.0f, 0.0f, true, 500.0f), 0.2, 0.9) > 0.4f);
    std::remove(file.c_str());
}

void testBusEffects() {
    const std::string low = "mkaudio_t_low.wav", high = "mkaudio_t_high.wav", click = "mkaudio_t_click.wav";
    CHECK(writeWav(low, 1.5, 100.0) && writeWav(high, 1.5, 7000.0) && writeWav(click, 0.01, 1000.0));
    mkaudio::EventDef voice = event("voice", high);
    voice.bus = "voice";
    voice.volume = 0.8f;
    const std::vector<mkaudio::EventDef> events = {event("low", low), event("high", high), event("click", click), voice};
    const auto peak = [&](const mkaudio::BusDef& bus, const char* name) {
        Quiet q;
        q.mixer.setBuses({bus});
        q.mixer.setEvents(events);
        q.mixer.play2D(name);
        return peakOf(renderLeft(q.mixer, 1.0), 0.5, 0.95);
    };
    const mkaudio::BusDef plain{"sfx"};
    const float flat = peak(plain, "low");
    CHECK(closeTo(flat, 16000.0 / 32768.0, 0.01) && closeTo(peak(plain, "high"), flat, 0.01));
    mkaudio::BusDef b = plain;
    b.highpass = 400.0f; // two octaves under it: 24 dB
    CHECK(closeTo(20.0 * std::log10(peak(b, "low") / flat), -24.0, 1.0) && closeTo(peak(b, "high"), flat, 0.02));
    b = plain;
    b.eqLow = -12.0f;
    b.eqLowHz = 800.0f;
    CHECK(closeTo(20.0 * std::log10(peak(b, "low") / flat), -12.0, 0.5) && closeTo(peak(b, "high"), flat, 0.02));
    b = plain;
    b.eqHigh = 6.0f;
    b.eqHighHz = 2000.0f;
    CHECK(closeTo(20.0 * std::log10(peak(b, "high") / flat), 6.0, 0.5) && closeTo(peak(b, "low"), flat, 0.02));
    b = plain;
    b.eqMid = -9.0f;
    b.eqMidHz = 7000.0f;
    CHECK(closeTo(20.0 * std::log10(peak(b, "high") / flat), -9.0, 0.3) && closeTo(peak(b, "low"), flat, 0.02));
    b = plain;
    b.compressor = true;
    b.compThreshold = -18.2f; // 12 dB under the tone's peak: 4:1 leaves 3 of them
    CHECK(closeTo(20.0 * std::log10(peak(b, "low") / flat), -9.0, 0.7));
    b.compMakeup = 9.0f;
    CHECK(closeTo(20.0 * std::log10(peak(b, "low") / flat), 0.0, 0.7));

    // Sidechain: the low tone goes down only while the voice bus sounds
    Quiet q;
    b.compMakeup = 0.0f;
    b.sidechain = "voice";
    q.mixer.setBuses({b});
    q.mixer.setEvents(events);
    q.mixer.setBusVolume("master", 1.0f);
    q.mixer.play2D("low");
    CHECK(closeTo(peakOf(renderLeft(q.mixer, 0.4), 0.2, 0.4), flat, 0.01));
    q.mixer.play2D("voice");
    renderLeft(q.mixer, 0.4);
    std::vector<mkaudio::BusInfo> buses;
    q.mixer.buses(buses);
    for (const mkaudio::BusInfo& i : buses) {
        CHECK(i.compressor == (i.name == "sfx"));
        if (i.name == "sfx") CHECK(closeTo(20.0 * std::log10(i.compressorGain), -7.5, 1.0)); // the voice is 10 dB over the threshold
    }
    q.mixer.setBuses({}); // no definitions any more: the effects go too
    q.mixer.buses(buses);
    for (const mkaudio::BusInfo& i : buses) CHECK(!i.compressor && i.mix == 1.0f);

    Quiet e;
    b = plain;
    b.echoTime = 0.25f;
    b.echoFeedback = 0.5f;
    b.echoMix = 0.5f;
    e.mixer.setBuses({b});
    e.mixer.setEvents(events);
    e.mixer.play2D("click");
    const std::vector<float> s = renderLeft(e.mixer, 0.9);
    const float first = peakOf(s, 0.24, 0.29), second = peakOf(s, 0.49, 0.54);
    CHECK(peakOf(s, 0.05, 0.24) < 0.001f && closeTo(first / flat, 0.5, 0.06) && closeTo(second / first, 0.5, 0.06) && peakOf(s, 0.35, 0.49) < 0.001f);
    for (const std::string& f : {low, high, click}) std::remove(f.c_str());
}

void testBanks() {
    const std::string a = "mkaudio_t_a.wav", b = "mkaudio_t_b.wav", c = "mkaudio_t_c.wav";
    CHECK(writeWav(a, 0.5, 300.0) && writeWav(b, 1.0, 300.0) && writeWav(c, 0.25, 300.0));
    const uint64_t second = 48000 * sizeof(float);
    Quiet q(second + second / 2);
    mkaudio::EventDef always = event("always", a), wood = event("wood", b), bird = event("bird", c);
    wood.bank = bird.bank = "forest";
    bird.clips.push_back({"a", a}); // shared with the one that is always there
    q.mixer.setEvents({always, wood, bird});
    q.mixer.update(1.0 / 60.0);
    CHECK(q.mixer.stats().clipBytes == second / 2 && !q.mixer.bankLoaded("forest") && q.mixer.bankLoaded("") && q.log.empty());
    CHECK(q.mixer.play2D("wood").valid());
    q.mixer.update(1.0 / 60.0);
    CHECK(q.log.size() == 1 && q.log[0].find("forest") != std::string::npos && q.mixer.stats().realVoices == 1); // from disk, with a warning
    q.mixer.stopAll();

    q.mixer.loadBank("forest");
    q.mixer.update(1.0 / 60.0);
    CHECK(q.mixer.stats().clipBytes == second / 2 + second + second / 4);
    CHECK(q.log.size() == 2 && q.log[1].find("budget") != std::string::npos);
    std::vector<mkaudio::BankInfo> banks;
    q.mixer.banks(banks);
    CHECK(banks.size() == 2 && banks[0].name.empty() && banks[0].bytes == second / 2 && banks[1].name == "forest" && banks[1].loaded && banks[1].events == 2);
    CHECK(banks[1].bytes == second + second / 4 + second / 2);

    const mkaudio::Handle h = q.mixer.play2D("wood");
    renderLeft(q.mixer, 0.2);
    q.mixer.unloadBank("forest"); // what plays goes on
    q.mixer.setEvents({always, wood, bird});
    CHECK(q.mixer.playing(h) && peakOf(renderLeft(q.mixer, 0.5), 0.1, 0.5) > 0.4f);
    CHECK(q.mixer.stats().clipBytes == second / 2);
    q.mixer.setEvents({wood});
    q.mixer.update(1.0 / 60.0);
    CHECK(q.mixer.stats().clipBytes == 0);
    for (const std::string& f : {a, b, c}) std::remove(f.c_str());
}

void testLines() {
    const std::string file = "mkaudio_t_line.wav";
    CHECK(writeWav(file, 1.0, 300.0));
    Quiet q;
    const auto line = [&](const char* name, uint32_t priority) {
        mkaudio::EventDef e = event(name, file);
        e.priority = priority;
        e.bus = "voice";
        e.subtitle = std::string("sub.") + name;
        e.subtitleSeconds = 9.0f;
        e.lineWait = 1.8f;
        return e;
    };
    q.mixer.setEvents({line("a", 50), line("b", 50), line("c", 60), line("shout", 90)});
    std::vector<mkaudio::LineInfo> lines;
    const auto now = [&]() {
        q.mixer.lines(lines);
        return !lines.empty() && lines[0].playing ? lines[0].event : std::string();
    };
    q.mixer.say2D("a");
    renderLeft(q.mixer, 0.1);
    CHECK(now() == "a" && q.mixer.subtitles().size() == 1 && closeTo(q.mixer.subtitles()[0].secondsLeft, 0.9, 0.05)); // the line's length, not 9 s
    q.mixer.say2D("b");
    q.mixer.say2D("b"); // waits only once
    q.mixer.say2D("c"); // higher than a and b...
    renderLeft(q.mixer, 0.05);
    CHECK(now() == "c" && lines.size() == 2 && lines[1].event == "b" && culls(q.mixer, "a", "line interrupted") == 1);
    CHECK(q.mixer.subtitles().size() == 1 && q.mixer.subtitles()[0].key == "sub.c");
    renderLeft(q.mixer, 1.05);
    CHECK(now().empty() && lines.size() == 1 && q.mixer.stats().realVoices == 0); // the pause between two lines
    renderLeft(q.mixer, 0.3);
    CHECK(now() == "b" && lines.size() == 1);
    q.mixer.say2D("shout");
    renderLeft(q.mixer, 0.05);
    CHECK(now() == "shout");
    q.mixer.say2D("a");
    q.mixer.say2D("nobody");
    CHECK(culls(q.mixer, "nobody", "missing event") == 1);
    q.mixer.stopLines();
    renderLeft(q.mixer, 0.3);
    CHECK(now().empty() && lines.empty() && q.mixer.subtitles().empty() && q.mixer.stats().realVoices == 0);

    mkaudio::EventDef hurry = line("hurry", 10);
    hurry.lineWait = 0.5f;
    q.mixer.setEvents({line("a", 50), hurry});
    q.mixer.say2D("a");
    renderLeft(q.mixer, 0.1);
    q.mixer.say2D("hurry");
    renderLeft(q.mixer, 1.5);
    CHECK(culls(q.mixer, "hurry", "line waited too long") == 1 && now().empty());
    std::remove(file.c_str());
}

void testMusicLoop() {
    // Half a second at 300 Hz, then a second at 900 Hz, at another rate than the mixer's
    const std::string file = "mkaudio_t_intro.wav";
    mkaudio::Rendered sound;
    sound.sampleRate = 24000;
    sound.channels = 1;
    for (int i = 0; i < 36000; ++i) sound.samples.push_back(0.5f * std::sin(6.2831853f * static_cast<float>((i < 12000 ? 300 : 900) * i % 24000) / 24000.0f));
    FILE* out = std::fopen(file.c_str(), "wb");
    const std::string bytes = mkaudio::writeWav(sound);
    CHECK(out && std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size());
    if (out) std::fclose(out);
    mkaudio::MusicDef d;
    d.name = "song";
    d.stems = {{"intro", file}};
    d.crossfade = 0.0f;
    d.loopStart = 0.5f;
    const auto play = [&](const mkaudio::MusicDef& def) {
        return steady(0.07, [&](std::chrono::milliseconds wait) {
            Quiet q;
            q.mixer.setMusic({def});
            q.mixer.playMusic("song"); // starts 50 ms ahead
            return renderLeft(q.mixer, 4.0, [](int) {}, wait);
        });
    };
    std::vector<float> s = play(d);
    CHECK(closeTo(hzOf(s, 0.1, 0.5), 300.0, 4.0));
    for (const double t : {0.6, 1.6, 2.1, 2.6, 3.1}) CHECK(closeTo(hzOf(s, t, t + 0.4), 900.0, 6.0));
    d.loopEnd = 0.0f;
    d.loopStart = 0.0f;
    CHECK(closeTo(hzOf(play(d), 1.6, 2.0), 300.0, 4.0)); // no region: from the start
    d.loopEnd = 0.5f;
    s = play(d);
    for (const double t : {0.6, 1.6, 2.6}) CHECK(closeTo(hzOf(s, t, t + 0.4), 300.0, 4.0));
    std::remove(file.c_str());
}

void testCheckAndRender() {
    const std::string one = "mkaudio_t_one.wav", two = "mkaudio_t_two.wav", junk = "mkaudio_t_junk.wav";
    CHECK(writeWav(one, 1.0, 300.0) && writeWav(two, 1.5, 300.0));
    if (FILE* f = std::fopen(junk.c_str(), "wb")) {
        std::fputs("not a sound", f);
        std::fclose(f);
    }
    mkaudio::EventFile f;
    CHECK(mkaudio::parseEvents("@format audio-events 2\n\nmixbus music\nduckBy pad\n\nmixbus pad\nparent music\n\nsnapshot pause\nvolume nowhere 0.5\n\n"
                               "music song\nstems one two\nbpm 60\nloopStart 0.3\n\nmusic wrong\nstems one\nloopStart 3\n\n"
                               "event fine\nclips one\n\nevent empty\n\nevent lost\nclips gone junk\nbus nobus\n\n"
                               "event odd\nclips one two\ncontainer switch\nweights 1 2\nloop true\nrepeatMax 1\nminDistance 5\nmaxDistance 5\n",
                               f));
    mkaudio::resolveClips(f, [&](const std::string& n) { return n == "one" ? one : n == "two" ? two : n == "junk" ? junk : std::string(); });
    mkaudio::CheckOptions options;
    options.audioFiles = {"one", "two", "spare"};
    options.maxClipBytes = 1000;
    options.longSeconds = 1.2;
    const std::vector<mkaudio::Problem> problems = mkaudio::checkEvents(f, options);
    const auto has = [&](mkaudio::Issue issue, const char* name) {
        int n = 0;
        for (const mkaudio::Problem& p : problems) n += p.issue == issue && p.name == name;
        return n == 1;
    };
    using mkaudio::Issue;
    CHECK(has(Issue::DucksItself, "music") && has(Issue::UnknownBus, "pause") && has(Issue::StemLength, "song") && has(Issue::LoopBars, "song"));
    CHECK(has(Issue::LoopRegion, "wrong") && has(Issue::NoClips, "empty") && has(Issue::MissingClip, "lost") && has(Issue::UnreadableClip, "lost"));
    CHECK(has(Issue::UnknownBus, "lost") && has(Issue::NoParam, "odd") && has(Issue::WeightsIgnored, "odd") && has(Issue::RepeatIgnored, "odd"));
    CHECK(has(Issue::Distances, "odd") && has(Issue::LongInMemory, "odd") && has(Issue::Memory, "") && has(Issue::UnusedClip, "spare"));
    CHECK(problems.size() == 16);
    for (const mkaudio::Problem& p : problems) CHECK(p.name != "fine" && std::strstr(mkaudio::issueText(p.issue), "%s"));

    mkaudio::Rendered sound;
    std::string error;
    f.events[0].bank = "level"; // rendering needs no loadBank
    CHECK(mkaudio::renderEvent(f, "fine", sound, error) && closeTo(static_cast<double>(sound.samples.size()) / 2.0 / 48000.0, 1.0, 0.03));
    const std::string wav = mkaudio::writeWav(sound);
    if (FILE* w = std::fopen(junk.c_str(), "wb")) {
        std::fwrite(wav.data(), 1, wav.size(), w);
        std::fclose(w);
    }
    mkaudio::ClipInfo info;
    CHECK(mkaudio::readClipInfo(junk, info) && info.channels == 2 && info.sampleRate == 48000 && closeTo(info.seconds, sound.samples.size() / 96000.0, 1e-6));
    CHECK(!mkaudio::renderEvent(f, "nope", sound, error) && !error.empty());

    mkaudio::LoudnessInfo loud;
    CHECK(mkaudio::measureEvent(f, "fine", loud, error));
    f.events[0].volume = mkaudio::matchedVolume(f.events[0].volume, loud.maxMomentary, -20.0f);
    CHECK(mkaudio::measureEvent(f, "fine", loud, error) && closeTo(loud.maxMomentary, -20.0, 0.1));
    CHECK(mkaudio::matchedVolume(0.5f, -40.0f, 0.0f) == 2.0f && mkaudio::matchedVolume(0.5f, mkaudio::kLoudnessFloor, -20.0f) == 0.5f);
    for (const std::string& n : {one, two, junk}) std::remove(n.c_str());
}

// Transport: pausing, going to a point, starting from one, looping an audition. The file is half a second at 300 Hz, then one at 900 Hz
void testTransport() {
    const std::string file = "mkaudio_t_seek.wav";
    mkaudio::Rendered sound;
    sound.sampleRate = 48000;
    sound.channels = 1;
    for (int i = 0; i < 72000; ++i) sound.samples.push_back(0.5f * std::sin(6.2831853f * static_cast<float>((i < 24000 ? 300 : 900) * i % 48000) / 48000.0f));
    FILE* out = std::fopen(file.c_str(), "wb");
    const std::string bytes = mkaudio::writeWav(sound);
    CHECK(out && std::fwrite(bytes.data(), 1, bytes.size(), out) == bytes.size());
    if (out) std::fclose(out);
    const auto sleep = [](int) { std::this_thread::sleep_for(std::chrono::milliseconds(2)); };
    {
        Quiet q;
        mkaudio::Mixer& mixer = q.mixer;
        CHECK(!mixer.playhead({}).valid && !mixer.paused({}));
        const mkaudio::Handle h = mixer.playFile(file);
        std::vector<float> s = renderLeft(mixer, 0.2);
        CHECK(closeTo(hzOf(s, 0.05, 0.2), 300.0, 10.0));
        mkaudio::Playhead at = mixer.playhead(h);
        CHECK(at.valid && !at.paused && closeTo(at.seconds, 0.2, 0.03) && closeTo(at.length, 1.5, 0.001));
        // Paused: silent, still there after longer than the clip lasts, at the same point
        mixer.pause(h);
        s = renderLeft(mixer, 2.0);
        CHECK(mixer.playing(h) && mixer.paused(h) && peakOf(s, 0.05, 2.0) < 0.001f);
        CHECK(closeTo(mixer.playhead(h).seconds, at.seconds, 0.001) && mixer.stats().realVoices == 0 && mixer.stats().virtualVoices == 1);
        // Moved while paused, it goes on from there
        mixer.seek(h, 0.6);
        mixer.pause(h, false);
        s = renderLeft(mixer, 0.3);
        CHECK(closeTo(hzOf(s, 0.05, 0.3), 900.0, 10.0) && closeTo(mixer.playhead(h).seconds, 0.9, 0.03));
        // Moved while playing; past the end it ends
        mixer.seek(h, 0.0);
        s = renderLeft(mixer, 0.3);
        CHECK(closeTo(hzOf(s, 0.05, 0.3), 300.0, 10.0));
        mixer.seek(h, 99.0);
        renderLeft(mixer, 0.1);
        CHECK(!mixer.playing(h) && !mixer.playhead(h).valid);
        // From a point
        const mkaudio::Handle late = mixer.playFile(file, 1.0f, 1.0);
        s = renderLeft(mixer, 0.4);
        CHECK(closeTo(hzOf(s, 0.02, 0.4), 900.0, 10.0));
        renderLeft(mixer, 0.2);
        CHECK(!mixer.playing(late)); // only the half second that was left
        // Around, also from a point; the next audition is a plain one again
        const mkaudio::Handle loop = mixer.playFile(file, 1.0f, 1.4, true);
        s = renderLeft(mixer, 2.0);
        CHECK(mixer.playing(loop) && closeTo(hzOf(s, 0.15, 0.55), 300.0, 10.0) && closeTo(hzOf(s, 0.7, 1.5), 900.0, 10.0));
        mixer.pause(loop);
        mixer.stop(loop, 1.0f); // a paused sound has nothing to fade
        CHECK(!mixer.playing(loop));
        const mkaudio::Handle once = mixer.playFile(file);
        renderLeft(mixer, 1.7);
        CHECK(!mixer.playing(once));
    }
    { // Events: a start from a point, the rest of a delay after a pause, and which clip plays
        Quiet q;
        mkaudio::EventDef e = event("e", file);
        e.container = mkaudio::Container::Sequence;
        e.clips.push_back({"two", file});
        mkaudio::EventDef slow = event("slow", file);
        slow.delay = 0.3f;
        q.mixer.setEvents({e, slow});
        mkaudio::Handle h = q.mixer.play2D("e");
        q.mixer.seek(h, 0.7);
        std::vector<float> s = renderLeft(q.mixer, 0.3);
        CHECK(closeTo(hzOf(s, 0.02, 0.3), 900.0, 10.0) && q.mixer.playhead(h).clip == 0);
        h = q.mixer.play2D("e");
        renderLeft(q.mixer, 0.1);
        CHECK(q.mixer.playhead(h).clip == 1);
        q.mixer.stopAll();
        h = q.mixer.play2D("slow");
        renderLeft(q.mixer, 0.1);
        CHECK(q.mixer.playhead(h).waiting);
        q.mixer.pause(h);
        renderLeft(q.mixer, 1.0);
        q.mixer.pause(h, false);
        s = renderLeft(q.mixer, 0.4);
        CHECK(peakOf(s, 0.0, 0.15) < 0.001f && peakOf(s, 0.25, 0.4) > 0.3f);
    }
    { // Music from a point: the sound and the bars are those of that point
        Quiet q;
        mkaudio::MusicDef d;
        d.name = "song";
        d.stems = {{"a", file}, {"b", file}};
        d.bpm = 120.0f; // a beat is half a second
        d.beatsPerBar = 2;
        d.crossfade = 0.0f;
        q.mixer.setMusic({d});
        q.mixer.playMusicFrom("song", 0.6);
        std::vector<float> s = renderLeft(q.mixer, 0.5, sleep);
        CHECK(closeTo(hzOf(s, 0.1, 0.5), 900.0, 10.0));
        mkaudio::MusicInfo m = q.mixer.music();
        CHECK(m.track == "song" && m.bar == 1 && closeTo(m.seconds, 1.05, 0.03) && closeTo(m.length, 1.5, 0.01));
        CHECK(peakOf(s, 0.1, 0.5) > 0.9f); // two stems in step: twice one of them
        q.mixer.playMusicFrom("song", 0.0); // the same track again
        s = renderLeft(q.mixer, 0.4, sleep);
        CHECK(closeTo(hzOf(s, 0.1, 0.4), 300.0, 10.0));
        renderLeft(q.mixer, 1.5, sleep); // around
        m = q.mixer.music();
        CHECK(closeTo(m.seconds, 0.35, 0.03));
    }
    std::remove(file.c_str());
}

// Drops are numbered, so a poller that reads culls() now and then neither misses nor repeats one
void testDropNumbers() {
    mkaudio::Mixer mixer;
    mkaudio::Desc desc;
    desc.noDevice = true;
    CHECK(mixer.init(desc));
    for (int i = 0; i < 300; ++i) mixer.play2D("nobody");
    const auto& culls = mixer.culls();
    CHECK(culls.size() == 256 && culls.front().number == 45 && culls.back().number == 300);
    for (size_t i = 1; i < culls.size(); ++i) CHECK(culls[i].number == culls[i - 1].number + 1);
}

void formatTests(); // FormatTests.cpp
void actionTests(); // ActionTests.cpp
void paramTests();  // ParamTests.cpp
void structureTests(); // StructureTests.cpp
void workflowTests(); // WorkflowTests.cpp
void editTests();     // EditTests.cpp
void toolStateTests(); // ToolStateTests.cpp
void tapTests();       // TapTests.cpp
void effectTests();    // EffectTests.cpp
void mixingTests();    // MixingTests.cpp
void noticeTests();    // NoticeTests.cpp
void namesTests();     // NamesTests.cpp
void musicGraphTests(); // MusicGraphTests.cpp
void musicTests();     // MusicTests.cpp
void spatialTests();   // SpatialTests.cpp
void dialogueTests();  // DialogueTests.cpp
void csvTests();       // CsvTests.cpp
void roomsTests();     // RoomsTests.cpp
void bankTests();      // BankTests.cpp
void sessionTests();   // SessionTests.cpp
void playedNamesTests(); // PlayedNamesTests.cpp
void synthTests();     // SynthTests.cpp
void synthMixTests();  // SynthMixTests.cpp
#ifdef MKAUDIO_TESTS_OPUS
void opusTests(); // OpusTests.cpp
#endif
#ifdef MKAUDIO_TESTS_STEAM
void steamTests(); // SteamTests.cpp
#endif
int updateGolden();
int updateWorkflowGolden();
int updateMixingGolden();
int updateNoticeGolden();
int updateNamesGolden();
int updateMusicGolden();
int updateSpatialGolden();
int updateDialogueGolden();
int updateSynthGolden();

// --update-golden: records tests/golden/format3.golden, workflow.golden, mixing.golden, callbacks.golden, music.golden, spatial.golden, dialogue.golden, synth.golden and names_sounds.h again (never format 2's, that is how existing projects sound)
// --mixing: only the tests of effects, sends and what comes with them
void testValueMix(); // ValueMixTests.cpp

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--update-golden") == 0)
        return updateGolden() || updateWorkflowGolden() || updateMixingGolden() || updateNoticeGolden() || updateNamesGolden() || updateMusicGolden() || updateSpatialGolden() || updateDialogueGolden() || updateSynthGolden() ? 1 : 0;
    tapTests();
    effectTests();
    mixingTests();
    if (argc > 1 && std::strcmp(argv[1], "--mixing") == 0) {
        std::printf("%s: %d check(s), %d failed\n", g_failed ? "FAIL" : "PASS", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    formatTests();
    paramTests();
    structureTests();
    workflowTests();
    editTests();
    toolStateTests();
    noticeTests();
    namesTests();
    musicGraphTests();
    musicTests();
    spatialTests();
    dialogueTests();
    csvTests();
    roomsTests();
    bankTests();
    sessionTests();
    playedNamesTests();
    synthTests();
    synthMixTests();
#ifdef MKAUDIO_TESTS_OPUS
    opusTests();
#endif
#ifdef MKAUDIO_TESTS_STEAM
    steamTests();
#endif
    testDropNumbers();
    actionTests();
    testEventFile3();
    testContainersAndTiming();
    testDistance();
    testBusEffects();
    testBanks();
    testLines();
    testMusicLoop();
    testCheckAndRender();
    testLoudness();
    testLimiter();
    testGolden();
    testEventFile();
    testEventFile2();
    testSpatialMixMusic();
    testReadFile();
    testFileLimitAndBrokenFiles();
    testUnreadable();
    testStreamAndCapture();
    testSpatialStream();
    testAudition();
    testTransport();
    const std::string beepFile = "mkaudio_test_beep.wav", humFile = "mkaudio_test_hum.wav";
    CHECK(writeWav(beepFile, 0.3, 440.0));
    CHECK(writeWav(humFile, 0.5, 220.0));

    std::vector<std::string> log;
    mkaudio::Desc desc;
    desc.noDevice = true;
    desc.seed = 7;
    desc.maxVoices = 4;
    desc.log = [&](mkaudio::LogLevel, const std::string& text) { log.push_back(text); };
    mkaudio::Mixer mixer;
    CHECK(mixer.init(desc));
    CHECK(mixer.ready() && mixer.sampleRate() == 48000 && mixer.channels() == 2 && mixer.maxVoices() == 4);

    std::vector<mkaudio::EventDef> events;
    events.push_back(event("beep", beepFile));
    mkaudio::EventDef cool = event("cool", beepFile);
    cool.cooldown = 10.0f;
    events.push_back(cool);
    mkaudio::EventDef cap = event("cap", beepFile);
    cap.maxInstances = 1;
    cap.steal = mkaudio::Steal::None;
    events.push_back(cap);
    mkaudio::EventDef hum = event("hum", humFile);
    hum.loop = true;
    hum.spatial = true;
    hum.minDistance = 1.0f;
    hum.maxDistance = 10.0f;
    events.push_back(hum);
    events.push_back(event("missing", ""));
    mkaudio::EventDef sub = event("sub", beepFile);
    sub.subtitle = "subtitle.beep";
    events.push_back(sub);
    mixer.setEvents(events);
    CHECK(mixer.eventNames().size() == 6 && mixer.event("cool") && mixer.event("cool")->cooldown == 10.0f);

    // Playing is audible, stopping invalidates it
    mkaudio::Handle h = mixer.play2D("beep");
    CHECK(h.valid() && mixer.playing(h));
    CHECK(frame(mixer) > 0.05f && mixer.stats().realVoices == 1 && mixer.stats().playsThisFrame == 1);
    mixer.stop(h);
    CHECK(!mixer.playing(h));
    frame(mixer); // one chunk left in the node graph
    CHECK(frame(mixer) < 0.01f);

    // Missing events, missing clips
    CHECK(!mixer.play2D("nope").valid() && culls(mixer, "nope", "missing event") == 1);
    mixer.play2D("missing");
    frame(mixer);
    CHECK(culls(mixer, "missing", "missing clip") == 1);

    // Cooldown
    mixer.play2D("cool");
    frame(mixer);
    mixer.play2D("cool");
    frame(mixer);
    CHECK(culls(mixer, "cool", "cooldown") == 1);

    // Same-frame grouping, concurrency limit (no cutting)
    for (int i = 0; i < 3; ++i) mixer.play2D("cap");
    frame(mixer);
    CHECK(culls(mixer, "cap", "same frame") == 2);
    mixer.play2D("cap");
    frame(mixer);
    CHECK(culls(mixer, "cap", "max instances") == 1);
    mixer.stopAll();

    // Distant loops become virtual voices, and are mixed again when approached
    mixer.setListener({0, 0, 0}, {0, 0, 1});
    mkaudio::Handle loop = mixer.play("hum", {0, 0, 50});
    frame(mixer);
    CHECK(mixer.playing(loop) && mixer.stats().virtualVoices == 1 && mixer.stats().realVoices == 0);
    mixer.setPosition(loop, {0, 0, 2});
    CHECK(frame(mixer) > 0.01f && mixer.stats().realVoices == 1);
    std::vector<mkaudio::VoiceInfo> voices;
    mixer.voices(voices);
    CHECK(voices.size() == 1 && voices[0].event == "hum" && voices[0].loop && !voices[0].virtualVoice);
    mixer.stop(loop, 0.1f); // fade
    for (int i = 0; i < 10; ++i) frame(mixer);
    CHECK(!mixer.playing(loop));

    // Subtitles: shown regardless of whether the sound is audible
    mixer.setMuted(true);
    mixer.play2D("sub");
    CHECK(frame(mixer) == 0.0f);
    CHECK(mixer.subtitles().size() == 1 && mixer.subtitles()[0].key == "subtitle.beep");
    mixer.setMuted(false);

    // Buses
    std::vector<mkaudio::BusInfo> buses;
    mixer.buses(buses);
    CHECK(buses.size() == 5 && buses[0].name == "master" && buses[2].name == "sfx");
    mixer.setBusVolume("sfx", 0.0f);
    CHECK(mixer.busVolume("sfx") == 0.0f);
    mixer.play2D("beep");
    frame(mixer); // volume changes take effect from the next chunk
    CHECK(frame(mixer) < 0.001f);
    // Bus definitions: parent/mix volume, cyclic parents go to master
    mixer.setBuses({{"ambience", "music", 0.5f}, {"music", "ambience", 1.0f}});
    mixer.buses(buses);
    const auto busNamed = [&](const char* name) {
        for (const mkaudio::BusInfo& b : buses)
            if (b.name == name) return b;
        return mkaudio::BusInfo{};
    };
    CHECK(busNamed("ambience").parent == "music" && busNamed("ambience").mix == 0.5f);
    CHECK(busNamed("music").parent == "master"); // music → ambience → music cycle

    // Changing definitions keeps playing sounds by name, and vanished events stop
    mixer.setBusVolume("sfx", 1.0f);
    mkaudio::Handle keep = mixer.play2D("beep"), gone = mixer.play2D("sub");
    frame(mixer);
    events.erase(events.end() - 1);
    mixer.setEvents(events);
    CHECK(mixer.playing(keep) && !mixer.playing(gone));

    mixer.shutdown();
    CHECK(!mixer.ready());
    std::remove(beepFile.c_str());
    std::remove(humFile.c_str());

    testValueMix();
    std::printf("%s: %d check(s), %d failed\n", g_failed ? "FAIL" : "PASS", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
