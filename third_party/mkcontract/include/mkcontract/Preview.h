#pragma once

#include "mkcontract/Live.h"

#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Unsaved edits of a tool shown in the running games and editors of a project (docs/CONTRACT.md "Assets service", target mkcontract_client).
// The tool says what it has that isn't saved; a thread of this class finds the games, sends them the texts, keeps them there and takes them back.
// A game that starts later or again gets them too. A game goes back to its files by itself 5 seconds after the last request, should the tool be gone.
//   m_preview.want(projectFolder, {{"ui/menu.ui", text}});   // every frame if you like: only changes are sent
//   m_preview.want(projectFolder, {});                       // saved, or nothing to show: back to the files
namespace mkcontract::live {

class Preview {
public:
    using Texts = std::map<std::string, std::string>; // by path under assets ("ui/menu.ui"): the whole text the file would have
    struct Report {
        int games = 0;     // that answer and know how to show the texts (without texts: that answer)
        int old = 0;       // running, but their engine can't show one of the texts
        int idle = 0;      // of games: nothing there shows such files now (an editor that isn't playing)
        int taken = 0;     // of games: another tool shows its own text of one of the files, until that one stops or this one changes
        std::string error; // the first text a game refused, "<path>: <reason>". It goes on with the one before
    };

    Preview();
    ~Preview() { stop(); }
    Preview(const Preview&) = delete;
    Preview& operator=(const Preview&) = delete;

    // What the games of the project show instead of their files. A file that is no longer in the list, and a project that is no longer the one,
    // goes back to the file
    void want(const std::string& project, Texts texts);
    // Once, to every game that answers: "effects/play?name=spark"
    void post(const std::string& path);
    void stop(); // everything goes back to the files; waits for it. want() starts it again
    Report report() const;

private:
    struct Sent {
        std::string text;
        double last = -1e9; // of the last request, in seconds of the thread's clock
        enum class State { None, Shown, Refused, Idle, Taken, Unknown } state = State::None;
        std::string error;
    };
    struct Game {
        Instance to;
        double last = -1e9; // of the last request that says whether it is there
        bool answers = false, assets = false, effects = false; // the services it has
        std::map<std::string, Sent> sent;
    };
    void run();
    void step(Game& game, const Texts& texts, double now);
    bool send(Game& game, const std::string& path, Sent& sent, const std::string* text, double now); // null: back to the file. false: no answer

    std::string m_session;
    mutable std::mutex m_mutex;
    std::condition_variable m_wake;
    std::string m_project;
    Texts m_texts;
    std::vector<std::string> m_posts;
    Report m_report;
    bool m_quit = false;
    std::thread m_thread;
};

} // namespace mkcontract::live
