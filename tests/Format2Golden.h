#pragma once

// What format 2 files sound like: tests/golden/format2.golden and the picks in FormatTests.cpp were recorded with this header and the library of
// mkaudio 0.7.0, before format 3. They are never updated: a difference is a change to how existing projects sound.
#include "TestKit.h"

#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"

#include <fstream>
#include <sstream>
#include <string>
#include <vector>

inline std::string readText(const std::string& path) { // without the \r of a Windows checkout
    std::ifstream in(path, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    std::string out = text.str();
    std::erase(out, '\r');
    return out;
}

// The clips of tests/golden/format2.events, written beside the test
inline const std::vector<std::string>& format2Clips() {
    static const std::vector<std::string> names = {"low.wav", "mid.wav", "high.wav", "long.wav"};
    return names;
}
inline std::string format2Clip(const std::string& name) { return "mkaudio_g2_" + name; }
inline void writeFormat2Clips() {
    CHECK(writeWav(format2Clip("low.wav"), 0.21, 220.0) && writeWav(format2Clip("mid.wav"), 0.15, 660.0));
    CHECK(writeWav(format2Clip("high.wav"), 0.1, 1980.0, 44100) && writeWav(format2Clip("long.wav"), 0.9, 330.0));
}
inline void removeFormat2Clips() {
    for (const std::string& n : format2Clips()) std::remove(format2Clip(n).c_str());
}

// The envelopes of every event that isn't streamed, one after another
inline std::string renderFormat2(const std::string& events, std::vector<mkaudio::Envelope>* out = nullptr) {
    mkaudio::EventFile file;
    CHECK(mkaudio::parseEvents(events, file));
    mkaudio::resolveClips(file, format2Clip);
    std::string text;
    for (const mkaudio::EventDef& e : file.events) {
        if (e.stream) continue; // rendering runs faster than a stream is read
        mkaudio::Envelope envelope;
        std::string error;
        CHECK(mkaudio::renderEnvelope(file, e.name, envelope, error));
        text += mkaudio::writeEnvelope(envelope);
        if (out) out->push_back(std::move(envelope));
    }
    return text;
}

// The clips a seeded mixer picks, a digit per play
inline std::string format2Picks() {
    mkaudio::EventDef random;
    random.name = "random";
    random.spatial = false;
    random.volumeRandom = 0.2f;
    for (const std::string& n : format2Clips()) random.clips.push_back({n, format2Clip(n)});
    mkaudio::EventDef weighted = random, blend = random, repeating = random, late = random;
    weighted.name = "weighted";
    weighted.pitchRandom = 0.1f;
    weighted.weights = {1.0f, 3.0f, 0.5f};
    blend.name = "blend";
    blend.container = mkaudio::Container::Blend;
    blend.param = "mix";
    late.name = "late";
    late.delayRandom = 0.02f;
    repeating.name = "repeating";
    repeating.clips.pop_back();
    repeating.repeatMin = 0.01f;
    repeating.repeatMax = 0.05f;

    Quiet q; // seed 5
    q.mixer.setEvents({random, weighted, blend, late, repeating});
    std::string out;
    for (const char* name : {"random", "weighted", "late"}) {
        for (int i = 0; i < 40; ++i) {
            q.mixer.play2D("blend"); // a blend draws a number too
            const mkaudio::Handle h = q.mixer.play2D(name);
            frame(q.mixer);
            out += static_cast<char>('0' + q.mixer.playhead(h).clip);
            q.mixer.stopAll();
        }
        out += ' ';
    }
    const mkaudio::Handle h = q.mixer.play2D("repeating");
    bool waiting = true;
    for (int i = 0; i < 400; ++i) {
        frame(q.mixer);
        const mkaudio::Playhead p = q.mixer.playhead(h);
        if (waiting && !p.waiting) out += static_cast<char>('0' + p.clip);
        waiting = p.waiting;
    }
    return out;
}
