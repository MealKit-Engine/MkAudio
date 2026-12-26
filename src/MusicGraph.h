#pragma once

// Music with sections, without any sound: where beats and bars are, where a track goes from here, what a group of stems picks, what comes next in a
// playlist. Positions are frames of the file. MixerMusic.cpp plays it
#include "Random.h"
#include "mkaudio/Mixer.h"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

bool needsGraph(const MusicDef& d); // it isn't a plain track

// Bars and beats of the file, with its tempo changes
struct TempoMap {
    struct Part {
        int64_t at = 0;      // its first beat
        double beat = 24000.0; // frames
        uint32_t beats = 4;  // per bar
        uint32_t bar = 0;    // of its first beat, counted from the start of the file
        float bpm = 120.0f;
    };
    struct Place {
        uint32_t bar = 0;
        double beat = 0.0; // inside the bar
        uint32_t beats = 4;
        float bpm = 120.0f;
        double frames = 24000.0; // of a beat
    };
    TempoMap() = default;
    TempoMap(const MusicDef& d, double rate);
    std::vector<Part> parts{Part{}}; // never empty
    const Part& partAt(int64_t at) const;
    Place place(int64_t at) const;                 // before the first beat: bar 0, beat 0
    int64_t line(int64_t at, bool bar) const;      // the first beat or bar line from here on
    int64_t frame(uint32_t bar, double beat) const; // the other way round. A beat the bar doesn't have is its last one
};

// Where a section goes at its end
struct MusicWay {
    enum class Kind : uint8_t {
        Flow, // into the next one, the file just goes on
        Loop, // back to `land`: the stream loops by itself
        Jump, // needs the file opened once more
        Stop, // the track is over
    };
    Kind kind = Kind::Stop;
    uint32_t section = 0;
    int64_t land = 0;
};

struct MusicProgram {
    struct Section {
        std::string name; // empty: the track has none, and this is all of it
        int64_t from = 0, to = 0;
        std::vector<uint32_t> jumps; // MusicDef::jumps of it, in file order
        MusicWay way;     // what no condition decides
        int line = -1;    // the jump that says so, -1: none does
    };
    TempoMap tempo;
    std::vector<Section> sections; // by time, never empty
    int64_t length = 0;
    int64_t loopStart = 0;
    bool loop = false;

    uint32_t find(std::string_view name) const; // kNoSection: not there
    uint32_t at(int64_t pos) const; // the section that plays there: the latest start wins. Before the first one, the first
    // Moves a position that is past the end of its section on, as long as the stream does it by itself. false: it stops at the end
    bool follow(uint32_t& section, int64_t& pos) const;
    // What a stream that begins in this section loops through. false: it doesn't
    bool region(uint32_t section, int64_t& from, int64_t& to) const;
    MusicWay wayOf(const MusicWay& usual, const std::string& to) const; // of a jump line; its land is the start of the section
    int64_t keep(uint32_t from, int64_t pos, uint32_t to) const;  // the same bar and beat of another section, by whole bars into its length
    int64_t same(const TempoMap::Place& place) const;             // the same bar and beat of the file as in another track, inside of its loop
};
inline constexpr uint32_t kNoSection = 0xFFFFFFFFu;
MusicProgram compileMusic(const MusicDef& d, double rate, int64_t length, bool loop);

using MusicValue = std::function<float(const std::string& param)>;
bool holds(const MusicDef& d, const JumpDef& jump, const MusicValue& value); // all its conditions
float startValue(const ParamDef& p); // when the game says nothing

// The next place after `after` something is decided at, and the lines that stand there. The end of the section is always one. "immediate" isn't among them
struct MusicPoint {
    int64_t at = 0;
    std::vector<uint32_t> lines;
};
MusicPoint nextPoint(const MusicProgram& p, const MusicDef& d, uint32_t section, int64_t after);
// Where the track goes from here as the values are now, without chance
struct MusicNext {
    int64_t at = 0;
    uint32_t section = kNoSection; // kNoSection: it ends
};
MusicNext predict(const MusicProgram& p, const MusicDef& d, uint32_t section, int64_t pos, const MusicValue& value);

// The row of the transition table for a switch from `track` (empty: silence) in `section`. Null: none fits
const EnterDef* enterFor(const std::vector<MusicDef>& music, const MusicDef& to, std::string_view track, std::string_view section);

// What groups remember
struct PickMemory {
    struct Group {
        std::vector<uint32_t> last; // picked, the newest at the end
        std::vector<uint32_t> deck; // of a shuffle, what is left
        uint32_t next = 0;          // of a sequence
        std::vector<uint32_t> now;  // what plays
        std::vector<bool> plays;    // and got its chance
    };
    std::vector<Group> groups;
};
// The stems that play, a bit each: plain ones first, then stemItems. start: the track begins, groups with everyPlay pick only then
uint32_t pickStems(const MusicDef& d, PickMemory& memory, Random& rng, bool start);

// Which track of a playlist is next
struct ListOrder {
    std::vector<uint32_t> deck; // the rest of this round
    uint32_t last = kNoSection;
    uint32_t rounds = 0; // begun
};
bool nextOfList(const MusicDef& list, ListOrder& order, Random& rng, uint32_t& track); // false: all rounds are over

} // namespace mkaudio
