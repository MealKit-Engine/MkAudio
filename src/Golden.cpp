#include "mkaudio/Golden.h"

#include "EventText.h"
#include "Program.h"
#include "mkaudio/Check.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>

namespace mkaudio {
namespace {

float toDb(double value) { return value <= 0.0 ? kGoldenFloorDb : std::max(kGoldenFloorDb, static_cast<float>(20.0 * std::log10(value))); }

// One decimal is enough for dB and keeps the files stable
float round1(float v) { return std::round(v * 10.0f) / 10.0f; }

void writeList(std::string& out, const char* key, const std::vector<float>& values) {
    out += key;
    char buffer[16];
    for (float v : values) {
        std::snprintf(buffer, sizeof(buffer), " %.1f", static_cast<double>(v));
        out += buffer;
    }
    out += "\n";
}

constexpr double kLongestEnd = 30.0; // seconds a stopped sound may go on

// Plays events of a file together on a mixer without a device, at 60 updates a second like a game, and hands every rendered chunk to sink
// (interleaved samples, frames, channels). Loops and sounds longer than limit seconds are stopped there; tail seconds follow the end
template <class Sink>
bool playAlone(const EventFile& file, const std::vector<std::string>& names, uint32_t rate, uint64_t seed, double limit, double tail, std::string& error,
               Sink&& sink) {
    Desc desc;
    desc.noDevice = true;
    desc.sampleRate = rate;
    desc.seed = seed;
    Mixer mixer;
    if (!mixer.init(desc)) {
        error = "cannot start the mixer";
        return false;
    }
    for (const EventDef& e : file.events) mixer.loadBank(e.bank); // all clips from memory: rendering runs faster than a stream is read
    mixer.setBuses(file.buses);
    std::vector<EventDef> events = file.events;
    for (EventDef& e : events) // what is asked for sounds. Between the clips of a repeating event its chance stays
        if (!(e.repeatMin > 0.0f || e.repeatMax > 0.0f) || e.loop) e.chance = 1.0f;
    mixer.setEvents(std::move(events));
    std::vector<Handle> handles;
    for (const std::string& name : names) handles.push_back(mixer.play2D(name));

    const uint32_t channels = mixer.channels();
    const uint32_t frameFrames = rate / 60;
    std::vector<float> buffer(static_cast<size_t>(frameFrames) * channels);
    // An adsr or an end part goes on after stop(). Events without parameters or parts keep the end their goldens were recorded with
    const bool rings = std::any_of(file.events.begin(), file.events.end(), [&](const EventDef& e) {
        return needsProgram(e) && std::find(names.begin(), names.end(), e.name) != names.end();
    });
    // Effects of an event ring on after it
    const bool tails = std::any_of(file.events.begin(), file.events.end(), [&](const EventDef& e) {
        return (!e.effects.empty() || !e.sends.empty()) && std::find(names.begin(), names.end(), e.name) != names.end();
    });
    double time = 0.0, endedAt = -1.0;
    bool started = false, stopped = false;
    while (time < limit + tail || ((rings || tails) && time < limit + kLongestEnd)) {
        if (endedAt < 0.0 && time >= limit) {
            for (const Handle& h : handles) mixer.stop(h);
            endedAt = time;
            stopped = true;
        }
        mixer.update(1.0 / 60.0);
        const bool playing = std::any_of(handles.begin(), handles.end(), [&](const Handle& h) { return mixer.playing(h); });
        started = started || playing;
        if (started && !playing && endedAt < 0.0) endedAt = time;
        if (stopped && playing && rings) endedAt = time;
        if (endedAt >= 0.0 && time >= endedAt + tail) break;
        const uint64_t got = mixer.render(buffer.data(), frameFrames);
        sink(buffer.data(), got, channels);
        if (tails && endedAt >= 0.0 && std::any_of(buffer.begin(), buffer.end(), [](float v) { return std::fabs(v) > 0.0003f; })) endedAt = time; // -70 dB
        time += static_cast<double>(frameFrames) / rate;
    }
    if (!started) error = "the event didn't play (missing clip, or culled)";
    return started;
}

// Goes on until it is stopped: the event loops, or a clip in it
bool endless(const EventDef& d) {
    if (d.loop) return true;
    if (d.length > 0.0f) return false; // it cuts them
    return std::any_of(d.nodes.begin(), d.nodes.end(), [&](const NodeDef& n) {
        const NodeDef* top = &n;
        for (uint32_t depth = 0; !top->in.empty() && depth <= kMaxNesting; ++depth) {
            const auto in = std::find_if(d.nodes.begin(), d.nodes.end(), [&](const NodeDef& other) { return other.id == top->in; });
            if (in == d.nodes.end()) return false;
            top = &*in;
        }
        return n.kind == NodeKind::Clip && n.loop && top->part == Part::Body; // start and end parts have an end
    });
}

const EventDef* findEvent(const EventFile& file, const std::string& name, std::string& error) {
    for (const EventDef& e : file.events)
        if (e.name == name) return &e;
    error = "no event named " + name;
    return nullptr;
}

bool measure(const EventFile& file, const std::vector<std::string>& names, double limit, LoudnessInfo& out, std::string& error) {
    constexpr uint32_t kRate = 48000;
    LoudnessMeter meter(kRate);
    if (!playAlone(file, names, kRate, 1, limit, 0.25, error, [&](const float* s, uint64_t frames, uint32_t channels) { meter.process(s, frames, channels); }))
        return false;
    const std::vector<float> silence(kRate / 2 * 2, 0.0f); // the first loudness value needs 400 ms, and many effects are shorter
    meter.process(silence.data(), kRate / 2, 2);
    out = meter.info();
    return true;
}

} // namespace

namespace {

// Interleaved samples to blocks
struct EnvelopeWriter {
    Envelope& out;
    double sumSquares = 0.0, peak = 0.0;
    uint32_t inBlock = 0;
    void add(const float* samples, uint64_t frames, uint32_t channels) {
        for (uint64_t f = 0; f < frames; ++f) {
            for (uint32_t c = 0; c < channels; ++c) {
                const double s = samples[f * channels + c];
                sumSquares += s * s;
                peak = std::max(peak, std::fabs(s));
            }
            if (++inBlock == out.blockFrames) {
                out.rms.push_back(round1(toDb(std::sqrt(sumSquares / (static_cast<double>(inBlock) * channels)))));
                out.peak.push_back(round1(toDb(peak)));
                sumSquares = peak = 0.0;
                inBlock = 0;
            }
        }
    }
    void trim() { // trailing silence is not part of the sound
        while (!out.rms.empty() && out.rms.back() <= kGoldenFloorDb && out.peak.back() <= kGoldenFloorDb) {
            out.rms.pop_back();
            out.peak.pop_back();
        }
    }
};

struct ScriptLine {
    double at = 0.0;
    std::string what, name, value;
};
bool parseScript(const std::string& text, std::vector<ScriptLine>& out, std::string& error) {
    std::istringstream in(text);
    std::string row;
    for (int number = 1; std::getline(in, row); ++number) {
        std::istringstream words(row);
        std::string at, more;
        if (!(words >> at) || at[0] == '#') continue;
        ScriptLine l;
        float seconds = 0.0f;
        const bool known = parseFinite(at, seconds) && seconds >= 0.0f && words >> l.what >> l.name &&
                           (l.what == "play" || l.what == "goto" || l.what == "stinger" || (l.what == "param" && words >> l.value));
        if (!known || words >> more || (!out.empty() && static_cast<double>(seconds) < out.back().at)) {
            error = "line " + std::to_string(number) + " of the script isn't SECONDS param NAME VALUE | play TRACK | goto SECTION | stinger EVENT, by time: " + row;
            return false;
        }
        l.at = static_cast<double>(seconds);
        out.push_back(std::move(l));
    }
    return true;
}

} // namespace

bool renderMusicEnvelope(const EventFile& file, const std::string& track, const std::string& script, Envelope& out, std::string& error) {
    out = {};
    out.event = track;
    if (std::none_of(file.music.begin(), file.music.end(), [&](const MusicDef& m) { return m.name == track; })) {
        error = "no music named " + track;
        return false;
    }
    std::vector<ScriptLine> lines;
    if (!parseScript(script, lines, error)) return false;
    Desc desc;
    desc.noDevice = true;
    desc.sampleRate = out.sampleRate;
    desc.seed = 1;
    desc.decodeMusic = true; // rendering runs faster than a stream is read
    Mixer mixer;
    if (!mixer.init(desc)) {
        error = "cannot start the mixer";
        return false;
    }
    for (const EventDef& e : file.events) mixer.loadBank(e.bank);
    mixer.setBuses(file.buses);
    std::vector<EventDef> events = file.events;
    for (EventDef& e : events) e.stream = false;
    mixer.setEvents(std::move(events));
    mixer.setMusic(file.music);

    EnvelopeWriter writer{out};
    const uint32_t channels = mixer.channels(), each = out.sampleRate / 60;
    std::vector<float> buffer(static_cast<size_t>(each) * channels);
    const double end = (lines.empty() ? 0.0 : lines.back().at) + 8.0;
    size_t next = 0;
    bool played = false;
    for (int i = 0; static_cast<double>(i) / 60.0 < end; ++i) {
        for (; next < lines.size() && lines[next].at <= static_cast<double>(i) / 60.0; ++next) {
            const ScriptLine& l = lines[next];
            float value = 0.0f;
            if (l.what == "play") mixer.playMusic(l.name);
            else if (l.what == "goto") mixer.musicGoTo(l.name);
            else if (l.what == "stinger") mixer.stinger(l.name);
            else if (parseFinite(l.value, value)) mixer.setGlobalParam(l.name, value);
            else mixer.setGlobalParam(l.name, std::string_view(l.value));
        }
        if (i == 0 && mixer.music().track.empty()) mixer.playMusic(track); // a script may start with another one
        mixer.update(1.0 / 60.0);
        const uint64_t got = mixer.render(buffer.data(), each);
        writer.add(buffer.data(), got, channels);
        played = played || std::any_of(buffer.begin(), buffer.end(), [](float v) { return v != 0.0f; });
    }
    writer.trim();
    if (!played) error = "the track didn't play (missing clip)";
    return played;
}

bool renderEnvelope(const EventFile& file, const std::string& event, Envelope& out, std::string& error, const GoldenOptions& options) {
    out = {};
    out.event = event;
    const EventDef* def = findEvent(file, event, error);
    if (!def) return false;
    EnvelopeWriter writer{out};
    const double limit = endless(*def) ? std::min(options.loopSeconds, options.maxSeconds) : options.maxSeconds;
    const bool started = playAlone(file, {event}, out.sampleRate, options.seed, limit, options.tailSeconds, error,
                                   [&](const float* samples, uint64_t frames, uint32_t channels) { writer.add(samples, frames, channels); });
    if (!started) return false;
    writer.trim();
    return true;
}

bool measureEvent(const EventFile& file, const std::string& event, LoudnessInfo& out, std::string& error) {
    const EventDef* def = findEvent(file, event, error);
    if (!def) return false;
    EventFile alone;
    alone.buses = file.buses;
    alone.events.push_back(*def);
    alone.events[0].stream = false; // rendering runs faster than a stream is read
    return measure(alone, {event}, 10.0, out, error);
}

bool measureMusic(const EventFile& file, const std::string& track, LoudnessInfo& out, std::string& error) {
    const auto def = std::find_if(file.music.begin(), file.music.end(), [&](const MusicDef& d) { return d.name == track; });
    if (def == file.music.end()) {
        error = "no music named " + track;
        return false;
    }
    EventFile alone;
    alone.buses = file.buses;
    std::vector<std::string> names;
    std::vector<std::pair<ClipRef, float>> stems;
    for (const ClipRef& stem : def->stems) stems.push_back({stem, 1.0f});
    std::set<std::string> groups; // of a group the first one: they take turns
    for (const StemDef& s : def->stemItems)
        if (s.in.empty() || groups.insert(s.in).second) stems.push_back({s.clip, s.volume});
    for (const auto& [stem, volume] : stems) { // each stem as an event, started together
        EventDef e;
        e.name = "stem" + std::to_string(names.size());
        e.clips = {stem};
        e.volume = def->volume * volume;
        e.bus = def->bus.empty() ? "music" : def->bus;
        e.loop = def->loop;
        e.spatial = false;
        names.push_back(e.name);
        alone.events.push_back(std::move(e));
    }
    if (names.empty()) {
        error = "no stems";
        return false;
    }
    return measure(alone, names, 30.0, out, error);
}

float matchedVolume(float volume, float measured, float target, float maxVolume) {
    if (measured <= kLoudnessFloor) return volume;
    return std::clamp(volume * std::pow(10.0f, (target - measured) / 20.0f), 0.0f, maxVolume);
}

bool renderEvent(const EventFile& file, const std::string& event, Rendered& out, std::string& error, const GoldenOptions& options) {
    out = {};
    const EventDef* def = findEvent(file, event, error);
    if (!def) return false;
    EventFile alone;
    alone.buses = file.buses;
    alone.events.push_back(*def);
    alone.events[0].stream = false; // rendering runs faster than a stream is read
    const double limit = endless(*def) ? std::min(options.loopSeconds, options.maxSeconds) : options.maxSeconds;
    if (!playAlone(alone, {event}, out.sampleRate, options.seed, limit, options.tailSeconds, error, [&](const float* s, uint64_t frames, uint32_t channels) {
            out.channels = channels;
            out.samples.insert(out.samples.end(), s, s + frames * channels);
        }))
        return false;
    size_t frames = out.samples.size() / out.channels; // without the silence at the end
    const auto silent = [&](size_t f) {
        for (uint32_t c = 0; c < out.channels; ++c)
            if (std::fabs(out.samples[f * out.channels + c]) > 1e-5f) return false;
        return true;
    };
    while (frames > 1 && silent(frames - 1)) --frames;
    out.samples.resize(frames * out.channels);
    return true;
}

std::string writeWav(const Rendered& sound) {
    std::string out;
    const auto put = [&](uint64_t value, int bytes) {
        for (int i = 0; i < bytes; ++i) out += static_cast<char>((value >> (8 * i)) & 0xFF);
    };
    const uint64_t data = sound.samples.size() * 3;
    out.reserve(static_cast<size_t>(data) + 45);
    out += "RIFF";
    put(36 + data + (data & 1), 4);
    out += "WAVEfmt ";
    put(16, 4);
    put(1, 2); // PCM
    put(sound.channels, 2);
    put(sound.sampleRate, 4);
    put(static_cast<uint64_t>(sound.sampleRate) * sound.channels * 3, 4);
    put(static_cast<uint64_t>(sound.channels) * 3, 2);
    put(24, 2);
    out += "data";
    put(data, 4);
    for (const float s : sound.samples) put(static_cast<uint32_t>(std::lround(std::clamp(s, -1.0f, 1.0f) * 8388607.0f)), 3);
    if (data & 1) out += '\0';
    return out;
}

std::string writeEnvelope(const Envelope& envelope) {
    std::string out = "# Golden render of a sound event (mkaudio/Golden.h). Rewrite with MkAudio --golden --update\n";
    out += "@format audio-golden 1\n";
    out += "event " + envelope.event + "\n";
    out += "rate " + std::to_string(envelope.sampleRate) + "\n";
    out += "block " + std::to_string(envelope.blockFrames) + "\n";
    writeList(out, "rms", envelope.rms);
    writeList(out, "peak", envelope.peak);
    return out;
}

bool parseEnvelope(const std::string& text, Envelope& out, std::string& error) {
    out = {};
    std::istringstream in(text);
    std::string line;
    bool format = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream words(line);
        std::string key;
        words >> key;
        if (key == "@format") {
            std::string kind;
            uint32_t version = 0;
            words >> kind >> version;
            if (kind != "audio-golden" || version != 1) {
                error = "not an audio-golden 1 file";
                return false;
            }
            format = true;
        } else if (key == "event") words >> out.event;
        else if (key == "rate") words >> out.sampleRate;
        else if (key == "block") words >> out.blockFrames;
        else if (key == "rms" || key == "peak") {
            std::vector<float>& list = key == "rms" ? out.rms : out.peak;
            for (float v; words >> v;) list.push_back(v);
        }
    }
    if (!format) {
        error = "missing @format line";
        return false;
    }
    if (out.rms.size() != out.peak.size() || out.blockFrames == 0 || out.sampleRate == 0) {
        error = "rms and peak differ in length, or no rate/block";
        return false;
    }
    return true;
}

GoldenDiff compareEnvelopes(const Envelope& expected, const Envelope& actual, float toleranceDb, float floorDb, uint32_t lengthTolerance) {
    GoldenDiff diff;
    char buffer[200];
    if (expected.sampleRate != actual.sampleRate || expected.blockFrames != actual.blockFrames) {
        diff.same = false;
        diff.reason = "rate or block size differs";
        return diff;
    }
    const double blockSeconds = static_cast<double>(expected.blockFrames) / expected.sampleRate;
    const size_t a = expected.rms.size(), b = actual.rms.size();
    if ((a > b ? a - b : b - a) > lengthTolerance) {
        std::snprintf(buffer, sizeof(buffer), "length %.2f s, expected %.2f s", b * blockSeconds, a * blockSeconds);
        diff.same = false;
        diff.reason = buffer;
        return diff;
    }
    const auto at = [&](const std::vector<float>& list, size_t i) { return std::max(floorDb, i < list.size() ? list[i] : kGoldenFloorDb); };
    for (size_t i = 0; i < std::max(a, b); ++i) {
        for (int k = 0; k < 2; ++k) {
            const std::vector<float>& e = k == 0 ? expected.rms : expected.peak;
            const std::vector<float>& g = k == 0 ? actual.rms : actual.peak;
            const float x = at(e, i), y = at(g, i);
            if (std::fabs(x - y) <= toleranceDb) continue;
            std::snprintf(buffer, sizeof(buffer), "%s at %.2f s: %.1f dB, expected %.1f dB", k == 0 ? "rms" : "peak", i * blockSeconds,
                          static_cast<double>(y), static_cast<double>(x));
            diff.same = false;
            diff.reason = buffer;
            return diff;
        }
    }
    return diff;
}

} // namespace mkaudio
