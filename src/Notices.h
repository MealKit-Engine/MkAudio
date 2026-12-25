#pragma once

// What the mixer keeps for its listeners (MixerNotices.cpp)
#include "mkaudio/Mixer.h"

#include <cstdint>
#include <string>

namespace mkaudio {

constexpr uint32_t kMusicNotices = noticeBit(NoticeKind::MusicEnded) | noticeBit(NoticeKind::MusicStarted) | noticeBit(NoticeKind::MusicBar) |
                                   noticeBit(NoticeKind::MusicBeat) | noticeBit(NoticeKind::MusicMarker) | noticeBit(NoticeKind::MusicSection);
constexpr uint32_t kVoiceNotices = noticeBit(NoticeKind::Started) | noticeBit(NoticeKind::Marker) | noticeBit(NoticeKind::Ended);
constexpr int64_t kMostBeats = 32; // told after a long pause

struct Ear {
    uint32_t id = 0;
    uint32_t kinds = 0;
    std::string name;   // empty = all
    bool one = false;   // of `handle` only
    Handle handle;
    uint64_t since = 0; // number of the first notice it hears
    bool gone = false;  // it was taken away, maybe while it runs
    Listener hears;
};

struct Noticed {
    Notice notice;
    uint64_t number = 0; // in the order they were noticed
};

// Up to where the markers of a playing sound have been told. Only kept up while somebody listens to them
struct MarkClock {
    enum class State : uint8_t { Fresh, Runs, Lost }; // begins with the sound; is right; has to look where the sound is
    State state = State::Fresh;
    uint64_t seen = 0;  // Impl::updates of the last look
    uint64_t frame = 0; // the engine frame it stands at
    // Without a timeline: seconds of what plays of the first clip. A loop counts on past its end
    double at = 0.0;
    double early = 0.0; // what is from here to `at` was jumped over by the start, and is told with it
    double speed = 1.0; // from `frame` on
};

uint64_t noticesQueued(); // since the start, by all mixers (a test: none without listeners)

} // namespace mkaudio
