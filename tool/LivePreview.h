#pragma once

// Edits heard in running games before they are saved (POST audio/preview of MealKit). The whole events file is sent, each game on a thread of its
// own: the newest one replaces one that still waits, so a slow game blocks neither the screen nor another game. A preview ends by itself 5 seconds
// after the last request.
#include "ToolState.h"
#include "mkaudio/Mixer.h"

#include <mkcontract/Client.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace mkaudio::tool {

class LivePreview {
public:
    struct Wanted {
        std::vector<mkcontract::live::Instance> games;
        std::string text;
        Audition audition;
    };
    struct Report {
        PreviewState state = PreviewState::Off;
        bool current = false; // it has the newest text
        std::string error;    // of Refused, in the game's words
        int events = 0;
        std::vector<std::string> warnings;
    };

    LivePreview();
    ~LivePreview() { stop(); }
    LivePreview(const LivePreview&) = delete;
    LivePreview& operator=(const LivePreview&) = delete;

    void want(Wanted wanted); // what the games should sound like. A game that is no longer in the list goes back to its file
    void end();               // every game goes back to its file
    void saved();             // the file changed. A game that sees it ends its preview: for a while it is asked often, and gets all of it again
    void reloaded();          // the games were told to read it and have: all of it goes there again at once
    void stop();              // end(), and waits for it
    Report report(uint32_t pid) const;

private:
    using Clock = std::chrono::steady_clock;
    struct Game {
        mkcontract::live::Instance to;
        std::string text;     // last sent
        Audition audition;
        bool sent = false;    // the game has a preview of this tool
        uint32_t reloads = 0; // counts reloaded(): an answer from before one says nothing about now
        Clock::time_point last{}, grace{}; // of the last request; until when a lost preview is the doing of a save
        bool unsure = false;  // an answer wasn't looked at: it may have one
        Report report;
        std::thread thread;
        bool done = false; // the thread is at its end
    };
    void run(uint32_t pid, Game& game);
    bool wants(uint32_t pid, const Game& game) const;
    std::vector<std::thread> ended(); // of games that are over: to be joined without the lock
    void step(Game& game, const Wanted& wanted, std::unique_lock<std::mutex>& lock); // sends what is due
    void finish(Game& game, std::unique_lock<std::mutex>& lock);

    std::string m_session;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    Wanted m_wanted;
    std::map<uint32_t, std::unique_ptr<Game>> m_games; // by pid
    bool m_quit = false;
};

} // namespace mkaudio::tool
