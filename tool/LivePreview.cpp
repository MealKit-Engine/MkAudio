#include "LivePreview.h"

#include <mkcontract/Json.h>

#include <algorithm>
#include <random>
#include <utility>

namespace mkaudio::tool {

namespace {

using namespace std::chrono_literals;
constexpr auto kSendEvery = 150ms;   // while something is dragged
constexpr auto kKeepAlive = 1500ms;  // a preview lasts 5 s without a request
constexpr auto kAskOften = 200ms;    // instead, just after the file changed
constexpr auto kTryAgain = 1500ms;   // a game that didn't answer
constexpr auto kGrace = 3s;          // the game looks at the file's time twice a second
constexpr int kTimeoutMs = 1500;

bool same(const Audition& a, const Audition& b) {
    return a.muteEvents == b.muteEvents && a.soloEvents == b.soloEvents && a.muteBuses == b.muteBuses && a.soloBuses == b.soloBuses;
}

std::string lines(const std::vector<std::string>& names) {
    std::string out;
    for (const std::string& n : names) out += (out.empty() ? "" : "\n") + n;
    return mkcontract::live::urlEncode(out);
}

} // namespace

LivePreview::LivePreview() {
    std::random_device random;
    constexpr const char* kDigits = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) m_session += kDigits[random() % 16];
}

std::vector<std::thread> LivePreview::ended() {
    std::vector<std::thread> out;
    for (auto at = m_games.begin(); at != m_games.end();) {
        if (!at->second->done) {
            ++at;
            continue;
        }
        out.push_back(std::move(at->second->thread));
        at = m_games.erase(at);
    }
    return out;
}

void LivePreview::want(Wanted wanted) {
    std::vector<std::thread> over;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_quit) return;
        m_wanted = std::move(wanted);
        over = ended();
        for (const auto& i : m_wanted.games) {
            if (m_games.contains(i.pid)) continue; // one that is still ending gets a new thread after that
            Game& game = *(m_games[i.pid] = std::make_unique<Game>());
            game.to = i;
            game.thread = std::thread([this, pid = i.pid, &game] { run(pid, game); });
        }
    }
    m_wake.notify_all();
    for (std::thread& t : over) t.join();
}

void LivePreview::end() {
    std::vector<std::thread> over;
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (m_games.empty() && m_wanted.games.empty()) return;
        m_wanted = {};
        over = ended();
    }
    m_wake.notify_all();
    for (std::thread& t : over) t.join();
}

void LivePreview::saved() {
    const std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& [pid, game] : m_games) game->grace = Clock::now() + kGrace;
}

void LivePreview::reloaded() {
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [pid, game] : m_games) {
            if (game->report.state == PreviewState::Old) continue;
            ++game->reloads;
            game->sent = false;
            game->last = {};
        }
    }
    m_wake.notify_all();
}

void LivePreview::stop() {
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
    }
    m_wake.notify_all();
    for (auto& [pid, game] : m_games) game->thread.join(); // only this thread changes the list
    m_games.clear();
}

LivePreview::Report LivePreview::report(uint32_t pid) const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    const auto at = m_games.find(pid);
    if (at == m_games.end()) return {};
    const Game& game = *at->second;
    Report r = game.report;
    r.current = game.sent && game.text == m_wanted.text && same(game.audition, m_wanted.audition);
    return r;
}

bool LivePreview::wants(uint32_t pid, const Game& game) const {
    return !m_quit && std::any_of(m_wanted.games.begin(), m_wanted.games.end(), [&](const auto& i) {
        return i.pid == pid && i.port == game.to.port && i.token == game.to.token; // else another process has this number now
    });
}

void LivePreview::run(uint32_t pid, Game& game) {
    std::unique_lock<std::mutex> lock(m_mutex);
    while (wants(pid, game)) {
        const Wanted now = m_wanted; // step() lets go of the lock while it waits for the game
        step(game, now, lock);
        if (wants(pid, game)) m_wake.wait_for(lock, std::chrono::milliseconds(50));
    }
    finish(game, lock);
    game.done = true;
}

void LivePreview::finish(Game& game, std::unique_lock<std::mutex>& lock) {
    if (!game.sent && !game.unsure) return;
    const auto to = game.to;
    lock.unlock();
    mkcontract::live::request(to, "POST", "audio/preview", "session=" + m_session + "&end=1", 500);
    lock.lock();
}

void LivePreview::step(Game& game, const Wanted& wanted, std::unique_lock<std::mutex>& lock) {
    if (game.report.state == PreviewState::Old) return;
    const Clock::time_point now = Clock::now();
    const bool first = game.last == Clock::time_point{}, news = first || game.text != wanted.text, other = first || !same(game.audition, wanted.audition);
    const auto since = now - game.last;
    const bool silent = game.report.state == PreviewState::NoAnswer || game.report.state == PreviewState::NoAudio;
    if (!first && silent && since < kTryAgain) return;
    if (!first && !silent && !news && !other && (!game.sent || since < (now < game.grace ? kAskOften : kKeepAlive))) return;
    if (!first && since < kSendEvery) return;
    // Nothing of ours is on there, and it won't take this text: mute and solo have nothing to work on
    if (!first && !news && !game.sent && (game.report.state == PreviewState::Refused || game.report.state == PreviewState::TooLarge)) return;

    // A game without a preview of ours needs all of it
    const bool whole = news || !game.sent;
    std::string body = "session=" + m_session;
    if (whole) body += "&text=" + mkcontract::live::urlEncode(wanted.text);
    if (whole || other)
        body += "&muteEvents=" + lines(wanted.audition.muteEvents) + "&soloEvents=" + lines(wanted.audition.soloEvents) + "&muteBuses=" + lines(wanted.audition.muteBuses) +
                "&soloBuses=" + lines(wanted.audition.soloBuses);
    const auto to = game.to;
    const uint32_t reloads = game.reloads;
    lock.unlock();
    const mkcontract::live::HttpResult r = mkcontract::live::request(to, "POST", "audio/preview", body, kTimeoutMs);
    lock.lock();

    game.unsure = game.reloads != reloads;
    if (game.unsure) return; // it read its file meanwhile: whether before or after this, all of it goes there again
    game.last = Clock::now();
    // A text it refused isn't sent twice. Mute and solo came with it and were left out too: they go there alone next
    if (r.status == 200 || r.status == 400 || r.status == 409 || r.status == 413) game.text = wanted.text;
    if (r.status == 200 || r.status == 409) game.audition = wanted.audition;
    Report& report = game.report;
    mkcontract::Json json;
    mkcontract::Json::parse(r.body, json);
    const auto fail = [&](PreviewState state) { // what was heard before goes on, or its file
        report = {.state = state, .error = json["error"].str(), .events = 0, .warnings = {}};
    };
    switch (r.status) {
    case 200:
        game.sent = true;
        if (!whole && silent) report.state = PreviewState::On; // it answers again
        if (whole) {
            report = {.state = PreviewState::On, .error = {}, .events = static_cast<int>(json["events"].num()), .warnings = {}};
            for (const mkcontract::Json& w : json["warnings"].array) report.warnings.push_back(w.str());
        }
        break;
    case 400: fail(PreviewState::Refused); break;
    case 404:
        game.sent = false;
        fail(PreviewState::Old);
        break;
    case 409:
        game.sent = false;
        if (takenByAnother(json["error"].str())) fail(PreviewState::Taken);
        else game.last = {}; // ours ended there: its file was read again, or it didn't hear from us in time. All of it goes there once more
        break;
    case 413: fail(PreviewState::TooLarge); break;
    case 503: fail(PreviewState::NoAudio); break;
    default: fail(PreviewState::NoAnswer); break;
    }
}

} // namespace mkaudio::tool
