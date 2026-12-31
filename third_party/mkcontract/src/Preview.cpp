#include "mkcontract/Preview.h"

#include "mkcontract/Client.h"
#include "mkcontract/Json.h"

#include <algorithm>
#include <chrono>
#include <random>
#include <utility>

namespace mkcontract::live {
namespace {

constexpr auto kLook = std::chrono::milliseconds(100); // while something is dragged this is also how often it is sent
constexpr double kFind = 1.0;                          // s, how often games are looked for
constexpr double kKeepAlive = 1.5;                     // s; a game forgets a text 5 s after the last request
constexpr double kTryAgain = 2.0;                      // s, a game that didn't answer
constexpr int kTimeoutMs = 800;

bool same(const Instance& a, const Instance& b) { return a.pid == b.pid && a.port == b.port && a.token == b.token; }

bool contains(const Json& list, const char* word) {
    return std::any_of(list.array.begin(), list.array.end(), [&](const Json& j) { return j.str() == word; });
}

// "effects/fire/big.fx" → "fire/big", what effects/preview of engines before the assets/ service takes. Empty for any other file
std::string effectName(const std::string& path) {
    const std::string folder = "effects/", ending = ".fx";
    if (path.size() <= folder.size() + ending.size() || path.rfind(folder, 0) != 0 || path.compare(path.size() - ending.size(), ending.size(), ending) != 0) return {};
    return path.substr(folder.size(), path.size() - folder.size() - ending.size());
}

} // namespace

Preview::Preview() {
    std::random_device random;
    constexpr const char* kDigits = "0123456789abcdef";
    for (int i = 0; i < 16; ++i) m_session += kDigits[random() % 16];
}

void Preview::want(const std::string& project, Texts texts) {
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_project = project;
    m_texts = std::move(texts);
    if (!m_thread.joinable() && !m_project.empty()) m_thread = std::thread([this] { run(); });
}

void Preview::post(const std::string& path) {
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_thread.joinable()) return;
        m_posts.push_back(path);
    }
    m_wake.notify_all();
}

void Preview::stop() {
    {
        const std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_thread.joinable()) return;
        m_quit = true;
    }
    m_wake.notify_all();
    m_thread.join();
    const std::lock_guard<std::mutex> lock(m_mutex);
    m_thread = {};
    m_quit = false;
    m_project.clear();
    m_texts.clear();
    m_posts.clear();
    m_report = {};
}

Preview::Report Preview::report() const {
    const std::lock_guard<std::mutex> lock(m_mutex);
    return m_report;
}

bool Preview::send(Game& game, const std::string& path, Sent& sent, const std::string* text, double now) {
    const std::string effect = game.assets ? std::string() : effectName(path);
    if (!game.assets && (effect.empty() || !game.effects)) {
        sent.state = Sent::State::Unknown;
        return true;
    }
    // One it has already is only kept there; an engine that knows effects/preview alone wants all of it each time
    const bool keep = text && game.assets && (sent.state == Sent::State::Shown || sent.state == Sent::State::Taken) && sent.text == *text;
    const std::string to = game.assets ? "assets/preview?path=" + urlEncode(path) + "&session=" + m_session + (keep ? "&keep=1" : "") : "effects/preview?name=" + effect;
    const HttpResult r = request(game.to, "POST", to, text && !keep ? *text : std::string(), kTimeoutMs);
    game.answers = r.status != 0;
    if (!game.answers) {
        sent.state = Sent::State::None; // it may have it or not: all of it goes there again
        return false;
    }
    game.last = now;
    if (!text) return true;
    Json json;
    Json::parse(r.body, json);
    const bool taken = json["taken"].flag();
    if (keep && r.status == 409 && !taken) { // it forgot, for example because it was loading for a while
        sent.state = Sent::State::None;
        return send(game, path, sent, text, now);
    }
    sent.text = *text;
    sent.last = now;
    sent.error.clear();
    switch (r.status) {
    case 200: sent.state = Sent::State::Shown; break;
    case 503: sent.state = Sent::State::Idle; break;
    case 409: sent.state = Sent::State::Taken; break;
    case 404:
    case 415: sent.state = Sent::State::Unknown; break;
    default:
        sent.state = Sent::State::Refused;
        sent.error = path + ": " + json["error"].str("refused (" + std::to_string(r.status) + ")");
    }
    return true;
}

void Preview::step(Game& game, const Texts& texts, double now) {
    if (!game.answers) { // is it there, and what does it know?
        if (now - game.last < kTryAgain) return;
        game.last = now;
        const HttpResult r = request(game.to, "GET", "api/hello", {}, kTimeoutMs);
        Json json;
        if (r.status != 200 || !Json::parse(r.body, json)) return;
        game.answers = true;
        game.assets = contains(json["services"], "assets");
        game.effects = contains(json["services"], "effects");
    }
    for (auto it = game.sent.begin(); it != game.sent.end();) {
        if (texts.contains(it->first)) {
            ++it;
            continue;
        }
        const Sent::State s = it->second.state;
        // A refused text may have come after one that is still shown
        if (s != Sent::State::Unknown && s != Sent::State::Taken && !send(game, it->first, it->second, nullptr, now)) return;
        it = game.sent.erase(it);
    }
    for (const auto& [path, text] : texts) {
        if (text.empty()) continue; // an empty body means the file: a file that is new and still empty has nothing to show
        Sent& sent = game.sent[path];
        const bool news = sent.state == Sent::State::None || sent.text != text;
        if (!news && (sent.state == Sent::State::Unknown || now - sent.last < kKeepAlive)) continue;
        if (!send(game, path, sent, &text, now)) return;
    }
    if (now - game.last >= kKeepAlive) { // nothing was asked for a while: is it still there?
        game.last = now;
        game.answers = request(game.to, "GET", "api/hello", {}, kTimeoutMs).status != 0;
    }
}

void Preview::run() {
    const auto start = std::chrono::steady_clock::now();
    std::vector<Game> games;
    std::string project;
    double found = -1e9;
    std::unique_lock<std::mutex> lock(m_mutex);
    for (;;) {
        const bool quit = m_quit;
        const std::string wanted = m_project;
        const Texts texts = quit ? Texts{} : m_texts;
        const std::vector<std::string> posts = std::exchange(m_posts, {});
        lock.unlock();

        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (wanted != project) {
            for (Game& g : games)
                if (g.answers) step(g, {}, now);
            games.clear();
            project = wanted;
            found = -1e9;
        }
        if (!quit && now - found >= kFind) {
            found = now;
            const std::vector<Instance> running = project.empty() ? std::vector<Instance>{} : findInstances(project);
            std::erase_if(games, [&](const Game& g) { return std::none_of(running.begin(), running.end(), [&](const Instance& i) { return same(i, g.to); }); });
            for (const Instance& i : running)
                if (i.protocol == kProtocol && std::none_of(games.begin(), games.end(), [&](const Game& g) { return same(g.to, i); })) games.emplace_back().to = i;
        }
        Report report;
        for (Game& g : games) {
            if (!quit || (g.answers && !g.sent.empty())) step(g, texts, now);
            if (!g.answers) continue;
            for (const std::string& path : posts) request(g.to, "POST", path, {}, kTimeoutMs);
            const auto has = [&](Sent::State s) { return std::any_of(g.sent.begin(), g.sent.end(), [s](const auto& x) { return x.second.state == s; }); };
            if (has(Sent::State::Unknown) || (texts.empty() && !g.assets && !g.effects)) {
                ++report.old;
                continue;
            }
            ++report.games;
            report.idle += has(Sent::State::Idle);
            report.taken += has(Sent::State::Taken);
            for (const auto& [path, sent] : g.sent)
                if (report.error.empty()) report.error = sent.error;
        }

        lock.lock();
        m_report = report;
        if (quit) return;
        m_wake.wait_for(lock, kLook, [this] { return m_quit || !m_posts.empty(); });
    }
}

} // namespace mkcontract::live
