#pragma once

// What a mixer did over time, to look at afterwards: voices, buses, music, parameters and dropped sounds, 30 times a second, and on request the sound
// itself. SessionRecorder makes it, SessionReader reads it. A recording is head() and the chunks after it, a second each.
//   file (.mkas, little endian): "MKAS", version, size of the head, when it began, tables of names; then chunks. A chunk starts with everything and goes on
//   with what changed. The head names the fields, so a reader leaves out those it doesn't know
#include "mkaudio/Mixer.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mkaudio {

struct SessionLimits { // over one of the first two the oldest second goes
    uint64_t maxBytes = 32ull << 20;
    float maxSeconds = 1800.0f;
    float framesPerSecond = 30.0f; // 1..60
    bool audio = false; // also what is heard, mono at kSessionSoundRate, the last kSessionSoundSeconds
};
inline constexpr uint32_t kSessionSoundRate = 24000;
inline constexpr float kSessionSoundSeconds = 120.0f;

// The numbers of one thing in a table of a frame (Session.cpp knows which is which)
struct SessionRow {
    static constexpr uint32_t kFields = 16;
    uint64_t key = 0;
    int64_t values[kFields] = {};
};
inline constexpr uint32_t kSessionTables = 5; // totals, music, buses, voices, parameters
using SessionRows = std::vector<SessionRow>;  // by key

class SessionRecorder {
public:
    void start(const SessionLimits& limits = {}); // from nothing
    // After Mixer::update, with a clock in seconds that never goes back. It asks the mixer and listens to nothing, so the mixer may be opened again meanwhile
    void add(const Mixer& mixer, double time);
    void stop(); // what there is stays
    bool on() const { return m_on; }
    double seconds() const; // kept
    uint64_t bytes() const;
    uint64_t dropped() const { return m_chunks.empty() ? 0 : m_chunks.front().number; } // seconds that went from the start

    std::string save() const; // a whole file
    // The same in pieces. The head grows with the names: the newest one fits all chunks
    std::string head() const;
    // The finished chunks from number `from` on, up to maxBytes but at least one. first: the number of the first (more than `from`: those before are
    // gone); next: what to ask for next. Nothing new: empty, and first == next
    std::string chunks(uint64_t from, size_t maxBytes, uint64_t& first, uint64_t& next) const;

private:
    struct Chunk {
        uint64_t number = 0;
        double time = 0.0, last = 0.0; // of its first and last frame
        uint32_t frames = 0, samples = 0;
        int predictor = 0, index = 0; // of the sound at its start
        std::string data, sound;
        size_t size() const;
        void write(std::string& out) const;
    };
    uint32_t nameOf(std::string_view text);
    void look(const Mixer& mixer, double time, SessionRows (&now)[kSessionTables]);
    void hear(const Mixer& mixer, double time);
    void close(); // the open chunk
    void trim();

    SessionLimits m_limits;
    bool m_on = false, m_open = false; // open: the last chunk goes on
    bool m_begun = false;
    double m_begin = 0.0, m_time = 0.0;
    uint64_t m_drop = 0; // CullInfo::number of the last one taken
    std::deque<Chunk> m_chunks;
    uint64_t m_bytes = 0; // of the finished ones
    SessionRows m_was[kSessionTables];
    std::vector<std::pair<uint32_t, uint32_t>> m_drops; // event and reason, for the next frame
    std::vector<std::string> m_names;
    std::unordered_map<std::string, uint32_t> m_nameOf;
    // The sound: down to kSessionSoundRate, then 4 bits a sample
    std::vector<float> m_heard;
    double m_heardAt = 0.0; // the frame before
    double m_soundAt = 0.0;
    float m_low[4] = {}, m_soundWas = 0.0f;
    int m_predictor = 0, m_index = 0;
};

// How it was at one moment. What the recording doesn't hold has its default
struct SessionFrame {
    double time = 0.0;
    Stats stats;
    MusicInfo music;
    std::vector<BusInfo> buses;
    std::vector<VoiceInfo> voices;
    std::vector<std::pair<std::string, float>> params; // global parameters
};
struct SessionDrop { // CullInfo
    double time = 0.0;
    std::string event, reason;
};

class SessionReader {
public:
    // Anything may be in bytes: a file that is cut off or broken is refused
    bool open(std::string bytes, std::string& error);
    double from() const { return m_chunks.empty() ? 0.0 : m_chunks.front().time; } // the recorder's clock
    double to() const { return m_chunks.empty() ? 0.0 : m_chunks.back().last; }
    double lost() const { return m_chunks.empty() ? 0.0 : m_chunks.front().time - m_begin; } // seconds that went from the start
    bool read(double time, SessionFrame& out) const; // the last frame until then. false: nothing was recorded there
    const std::vector<SessionDrop>& drops() const { return m_drops; } // by time

    uint32_t soundRate() const { return m_sound.empty() ? 0 : kSessionSoundRate; }
    const std::vector<float>& sound() const { return m_sound; } // mono, from soundFrom() to the end
    double soundFrom() const { return m_soundFrom; }

private:
    struct Chunk {
        double time = 0.0, last = 0.0;
        uint32_t frames = 0;
        size_t at = 0, size = 0; // of the frames in m_bytes
    };
    const std::string& name(int64_t id) const;
    template <class Frame>
    bool frames(const Chunk& chunk, Frame&& frame, std::vector<std::pair<uint32_t, uint32_t>>* drops) const;

    std::string m_bytes;
    double m_begin = 0.0;
    std::vector<std::string> m_names;
    std::vector<int> m_tables;              // which of ours each table of the file is, -1 = none
    std::vector<std::vector<int>> m_fields; // the same of the fields of each
    std::vector<Chunk> m_chunks;
    std::vector<SessionDrop> m_drops;
    std::vector<float> m_sound;
    double m_soundFrom = 0.0;
};

} // namespace mkaudio
