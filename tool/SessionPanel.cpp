// What a game or the preview did, recorded and looked at again (mkaudio/Session.h), the CPU time of the buses, banks, and how clips are shipped.
// All of it is in the Profiler but the last, which is in the Event panel. Part of App (App.h).
#include "App.h"
#include "AppShared.h"
#include "Shipping.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr double kPollSeconds = 1.0;
constexpr int kRecordSeconds = 1800;
constexpr int kSwitchTimeoutMs = 2000; // a game that loads answers late
constexpr const char *kRecordRoute = "audio/record", *kProfileRoute = "audio/profile";

std::string clockText(double seconds) {
    const int all = static_cast<int>(std::max(seconds, 0.0) * 10.0);
    return mkkit::format("%d:%02d.%d", all / 600, all / 10 % 60, all % 10);
}
void cell(const std::string& text) {
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(text.c_str());
}
constexpr ImGuiTableFlags kTable = ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings;
// A table as high as its rows, up to ten of them
bool smallTable(const char* id, std::initializer_list<const char*> titles, size_t rows) {
    const float height = ImGui::GetTextLineHeightWithSpacing() * (static_cast<float>(std::min<size_t>(rows, 10)) + 1.5f) + ImGui::GetStyle().ScrollbarSize;
    if (!ImGui::BeginTable(id, static_cast<int>(titles.size()), kTable | (rows > 10 ? ImGuiTableFlags_ScrollY : 0), ImVec2(0.0f, height))) return false;
    ImGui::TableSetupScrollFreeze(1, 1);
    for (const char* t : titles) ImGui::TableSetupColumn(t);
    ImGui::TableHeadersRow();
    return true;
}

} // namespace

// ---------------------------------------------------------------- Recording

const Instance* App::watchedGame() const {
    for (size_t i = 0; i < m_live.size(); ++i)
        if (m_liveOn[i]) return &m_live[i];
    return nullptr;
}

void App::startSession() {
    m_sessionJob = {}; // of the one before
    m_sessionReplace = m_sessionEnds = m_sessionRefused = false;
    m_session.reset();
    m_sessionShown = false;
    m_sessionBytes.clear();
    m_sessionHead.clear();
    m_sessionChunk = 0;
    m_sessionLost = false;
    if (!m_profileGame) {
        SessionLimits limits;
        limits.maxSeconds = kRecordSeconds;
        limits.audio = m_sessionSound;
        m_recorder = std::make_unique<SessionRecorder>();
        m_recorder->start(limits);
        m_sessionState = SessionState::Preview;
        return;
    }
    const Instance* game = watchedGame();
    if (!game) return;
    if (m_switchJob.valid() && m_switchAsked.route == kRecordRoute) m_switches.answered(m_switchAsked, m_switchJob.get(), m_time); // an "off" on its way would come after this
    m_switches.forget(game->pid, kRecordRoute);
    const HttpResult r = request(*game, "POST", kRecordRoute, "on=1&maxSeconds=" + std::to_string(kRecordSeconds) + (m_sessionSound ? "&audio=1" : ""), kSwitchTimeoutMs);
    if (r.status != 200) {
        if (r.status == 0) m_switches.want(game->pid, kRecordRoute, "on=0"); // it may have begun all the same
        Json answer;
        Json::parse(r.body, answer);
        notify(r.status == 0 ? std::string(tr("The game doesn't answer")) : answer["ok"].type == Json::Type::Null ? std::string(tr("This game's engine is older: it can't record its sound.")) : trf("The game says: %s", answer["error"].str().c_str()), true);
        return;
    }
    m_sessionPid = game->pid;
    m_sessionState = SessionState::Game;
    m_sessionAnswer = m_time;
    m_sessionPoll = m_time + kPollSeconds;
}

void App::stopSession() {
    if (m_sessionState == SessionState::Preview) {
        m_recorder->stop();
        m_sessionBytes = m_recorder->save();
        m_recorder.reset();
        openSession();
    } else if (m_sessionState == SessionState::Game) {
        m_switches.want(m_sessionPid, kRecordRoute, "on=0");
        m_sessionState = SessionState::Fetching; // the rest of it
        m_sessionPoll = m_time;
    }
}

// Copies what the game has recorded since the last look, so the copy here is there even when the game crashes
void App::updateSession() {
    if (m_sessionState == SessionState::Preview) m_recorder->add(m_mixer, m_time);
    if (m_sessionState != SessionState::Game && m_sessionState != SessionState::Fetching) return;
    const bool ends = m_sessionState == SessionState::Fetching && !m_switches.waits(m_sessionPid, kRecordRoute);
    if (m_sessionJob.valid()) {
        if (m_sessionJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        const SessionPart part = m_sessionJob.get();
        m_sessionRefused = part.refused;
        if (part.status) m_sessionAnswer = m_time;
        if (part.ok) {
            m_sessionLost = m_sessionLost || part.first > m_sessionChunk;
            m_sessionHead = part.head;
            m_sessionBytes += part.data;
            m_sessionChunk = part.next;
            m_sessionPoll = part.next > part.first ? m_time : m_time + kPollSeconds; // there can be more than one answer holds
            if (m_sessionEnds && part.next <= part.first) return finishSession();
        } else if (part.status == 404 && (m_sessionEnds || !m_sessionHead.empty())) { // its audio started over
            return finishSession();
        } else {
            m_sessionPoll = m_time + kPollSeconds;
        }
    }
    const auto game = std::find_if(m_live.begin(), m_live.end(), [&](const Instance& i) { return i.pid == m_sessionPid; });
    if (gameGone({game != m_live.end(), processRuns(m_sessionPid), m_sessionRefused, m_time - m_sessionAnswer})) {
        notify(tr("The game is gone. This is what it recorded until then."));
        return finishSession();
    }
    if (game == m_live.end() || m_time < m_sessionPoll) return;
    m_sessionEnds = ends;
    m_sessionJob = inBackground([to = *game, chunk = m_sessionChunk] {
        SessionPart part;
        const auto began = std::chrono::steady_clock::now();
        const HttpResult r = request(to, "GET", "audio/record/data?chunk=" + std::to_string(chunk), {}, kDataTimeoutMs);
        part.status = r.status;
        part.refused = r.status == 0 && std::chrono::steady_clock::now() - began < std::chrono::milliseconds(kDataTimeoutMs * 4 / 5);
        Json j;
        if (r.status != 200 || !Json::parse(r.body, j)) return part;
        part.first = static_cast<uint64_t>(std::max(j["first"].num(), 0.0));
        part.next = static_cast<uint64_t>(std::max(j["next"].num(), 0.0));
        part.ok = fromBase64(j["head"].str(), part.head) && fromBase64(j["data"].str(), part.data);
        return part;
    });
}

void App::finishSession() {
    m_sessionBytes.insert(0, m_sessionHead);
    m_sessionHead.clear();
    openSession();
}

bool App::sessionUnsaved() const { return m_sessionState != SessionState::None || (m_session && !m_sessionSaved); }

bool App::drawSessionLeave(bool ask) {
    const std::string title = std::string(tr("The recording isn't saved")) + "###sessionLeave";
    ask = ask && sessionUnsaved() && !m_sessionLeave;
    if (ask && !ImGui::IsPopupOpen("###sessionLeave")) ImGui::OpenPopup("###sessionLeave");
    if (!ImGui::IsPopupOpen("###sessionLeave")) return false;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return ask;
    if (!ask) { // it was saved meanwhile
        ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        return false;
    }
    const bool running = m_sessionState != SessionState::None;
    ImGui::TextUnformatted(m_sessionState == SessionState::Fetching ? tr("The game is still sending it.") : running ? tr("It is still being made.") : tr("It is gone when you go on without saving."));
    if (running) {
        ImGui::BeginDisabled(m_sessionState == SessionState::Fetching);
        if (ImGui::Button(tr("Stop recording"))) stopSession();
        ImGui::EndDisabled();
    } else if (ImGui::Button(tr("Save recording..."))) {
        askFile(FileAsk::SaveSession);
    }
    ImGui::SameLine();
    const bool leave = ImGui::Button(tr("Don't save"));
    ImGui::SameLine();
    const bool cancel = ImGui::Button(tr("Cancel")) || mkkit::cancelPressed();
    if (leave || cancel) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (leave) m_sessionLeave = true;
    if (cancel) {
        m_quitAsked = false;
        m_nextProject.clear();
    }
    return !leave;
}

// ---- What games have to be told, one at a time and again until they answer
void App::updateSwitches() {
    if (m_switchJob.valid()) {
        if (m_switchJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        m_switches.answered(m_switchAsked, m_switchJob.get(), m_time);
    }
    std::vector<uint32_t> running;
    for (const Instance& i : m_live) running.push_back(i.pid);
    const std::optional<GameSwitches::Ask> ask = m_switches.due(running, m_time);
    if (!ask) return;
    const auto game = std::find_if(m_live.begin(), m_live.end(), [&](const Instance& i) { return i.pid == ask->pid; });
    m_switchAsked = *ask;
    m_switchJob = inBackground([to = *game, route = ask->route, body = ask->body] { return request(to, "POST", route, body, kSwitchTimeoutMs).status; });
}
void App::flushSwitches() {
    if (m_switchJob.valid()) {
        if (m_switchJob.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready) m_switches.answered(m_switchAsked, m_switchJob.get(), m_time);
        m_switchJob = {};
    }
    for (const GameSwitches::Ask& a : m_switches.takeAll())
        for (const Instance& i : m_live)
            if (i.pid == a.pid) request(i, "POST", a.route, a.body, 500);
}

void App::dropSession() {
    if (m_sessionState == SessionState::Game) stopSession();
    playSession(false);
    m_sessionState = SessionState::None;
    m_recorder.reset();
    m_session.reset();
    m_sessionShown = false;
    m_sessionBytes.clear();
    m_sessionHead.clear();
}

// m_sessionBytes: a whole recording
void App::openSession() {
    m_sessionState = SessionState::None;
    std::string error;
    auto reader = std::make_unique<SessionReader>();
    if (m_sessionBytes.empty() || !reader->open(m_sessionBytes, error)) {
        notify(m_sessionBytes.empty() ? std::string(tr("Nothing was recorded")) : trf("The recording can't be read: %s", error.c_str()), true);
        m_sessionBytes.clear();
        return;
    }
    m_session = std::move(reader);
    m_sessionShown = true;
    m_sessionSaved = m_sessionReplace = false;
    m_sessionAt = m_session->from();
    // The picture above the time bar: how many sounds were mixed
    m_sessionVoices.assign(400, 0.0f);
    SessionFrame f;
    const double length = m_session->to() - m_session->from();
    for (size_t i = 0; i < m_sessionVoices.size(); ++i)
        if (m_session->read(m_session->from() + length * (static_cast<double>(i) + 0.5) / static_cast<double>(m_sessionVoices.size()), f)) m_sessionVoices[i] = static_cast<float>(f.stats.realVoices);
}

void App::tookSession(FileAsk what, const std::string& path) {
    // The dialog doesn't stop the rest: something may have been recorded since it opened
    if (m_sessionState != SessionState::None || (what == FileAsk::SaveSession && !m_session)) {
        notify(what == FileAsk::OpenSession ? tr("The recording wasn't opened: another one is being made") : tr("Nothing was saved: another recording is being made"), true);
        return;
    }
    if (what == FileAsk::OpenSession) {
        if (sessionUnsaved() && !m_sessionReplace) {
            notify(tr("The recording wasn't opened: save the new one first"), true);
            return;
        }
        const std::optional<std::string> bytes = fileText(pathOf(path));
        if (!bytes) {
            notify(trf("Cannot read %s", path.c_str()), true);
            return;
        }
        playSession(false);
        m_session.reset();
        m_sessionBytes = *bytes;
        openSession();
        m_sessionSaved = true;
        return;
    }
    std::filesystem::path target = pathOf(path);
    if (!target.has_extension()) target += ".mkas";
    if (!writeWhole(target, m_sessionBytes)) {
        notify(trf("Cannot write %s", utf8Of(target).c_str()), true);
        return;
    }
    m_sessionSaved = true;
    notify(trf("Wrote %s", utf8Of(target).c_str()));
}

// The buttons, beside the source of the Profiler
void App::drawSessionButtons() {
    const bool recording = m_sessionState != SessionState::None;
    enum class Ask { None, Record, Open } asked = Ask::None;
    if (recording) {
        const bool fetching = m_sessionState == SessionState::Fetching, silent = m_sessionState != SessionState::Preview && m_time - m_sessionAnswer > kSilentSeconds;
        if (fetching && silent) {
            if (ImGui::Button(tr("Don't wait"))) {
                finishSession(); // GameSwitches goes on telling the game to stop
                return;
            }
            ImGui::SetItemTooltip("%s", tr("Shows what came until now. The game is told to stop as soon as it answers again"));
        } else {
            ImGui::BeginDisabled(fetching);
            if (ImGui::Button(tr("Stop recording"))) stopSession();
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        if (m_sessionState == SessionState::None) return; // the preview's has just ended
        const size_t bytes = m_sessionState == SessionState::Preview ? m_recorder->bytes() : m_sessionBytes.size();
        if (silent) ImGui::TextColored(mkkit::warning(), "%s", tr("waits for the game"));
        else ImGui::TextColored(mkkit::danger(), "%s", trf("records, %.1f MB", static_cast<double>(bytes) / 1048576.0).c_str());
    } else {
        ImGui::BeginDisabled(m_profileGame ? !watchedGame() : !m_audio);
        if (ImGui::Button(tr("Record"))) asked = Ask::Record;
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("Keeps which sounds, buses and music played, up to 30 minutes, to look at any moment of it later"));
        ImGui::SameLine();
        checkbox(tr("With sound"), &m_sessionSound);
        ImGui::SetItemTooltip("%s", tr("Also what was heard, the last two minutes of it"));
    }
    form::sameLineIfFits(100.0f * form::dpi());
    ImGui::BeginDisabled(recording);
    if (ImGui::Button(tr("Open recording..."))) asked = Ask::Open;
    ImGui::EndDisabled();
    if (m_session) {
        form::sameLineIfFits(100.0f * form::dpi());
        if (ImGui::Button(tr("Save recording..."))) askFile(FileAsk::SaveSession);
        form::sameLineIfFits(100.0f * form::dpi());
        if (ImGui::Button(m_sessionShown ? tr("Live") : tr("Back to the recording"))) {
            m_sessionShown = !m_sessionShown;
            playSession(false);
        }
    }
    const auto go = [&](bool record) {
        if (record) playSession(false), startSession();
        else m_sessionReplace = true, askFile(FileAsk::OpenSession);
    };
    if (asked != Ask::None && m_session && !m_sessionSaved) {
        m_sessionRecordNext = asked == Ask::Record;
        ImGui::OpenPopup("###sessionAsk");
    } else if (asked != Ask::None) {
        go(asked == Ask::Record);
    }
    const std::string title = std::string(tr("The recording isn't saved")) + "###sessionAsk";
    if (ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(tr("A new one takes its place."));
        const bool yes = ImGui::Button(tr("Replace it"));
        ImGui::SameLine();
        const bool no = ImGui::Button(tr("Cancel")) || mkkit::cancelPressed();
        if (yes || no) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
        if (yes) go(m_sessionRecordNext);
    }
}

// The sound of a recording goes through a stream of the preview's mixer, a quarter of a second ahead
void App::playSession(bool on) {
    if (m_sessionStream) m_mixer.closeStream(m_sessionStream);
    m_sessionStream = 0;
    m_sessionPlays = on && m_session;
    if (!m_sessionPlays) return;
    if (m_sessionAt >= m_session->to() - 0.05) m_sessionAt = m_session->from();
    const uint32_t rate = m_session->soundRate();
    if (!m_audio || !rate || m_session->sound().empty()) return;
    m_sessionStream = m_mixer.openStream("ui", rate);
    m_sessionPushed = static_cast<size_t>(std::max((m_sessionAt - m_session->soundFrom()) * rate, 0.0));
}

// ---------------------------------------------------------------- Looking at a recording

void App::drawSession() {
    const SessionReader& s = *m_session;
    const float d = form::dpi(), line = ImGui::GetTextLineHeight();
    const double from = s.from(), length = std::max(s.to() - from, 0.001);
    if (m_sessionPlays) {
        m_sessionAt += static_cast<double>(ImGui::GetIO().DeltaTime);
        if (m_sessionAt >= s.to()) {
            m_sessionAt = s.to();
            playSession(false);
        }
    }
    if (m_sessionStream && m_sessionAt >= s.soundFrom()) { // silent before the part that has sound
        const uint32_t ahead = s.soundRate() / 4, waits = m_mixer.streamBuffered(m_sessionStream);
        if (waits < ahead && m_sessionPushed < s.sound().size())
            m_sessionPushed += m_mixer.pushStream(m_sessionStream, s.sound().data() + m_sessionPushed, static_cast<uint32_t>(std::min<size_t>(ahead - waits, s.sound().size() - m_sessionPushed)));
    }
    if (iconButton(m_sessionPlays ? kIconPause : kIconPlay, m_sessionPlays ? tr("Pause") : tr("Play"))) playSession(!m_sessionPlays);
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted((clockText(m_sessionAt - from) + " / " + clockText(length)).c_str());
    std::string about = s.sound().empty() ? tr("without sound") : m_sessionAt < s.soundFrom() ? trf("sound from %s on", clockText(s.soundFrom() - from).c_str()) : std::string();
    if (s.lost() > 0.0) about += (about.empty() ? "" : ", ") + trf("%s dropped at the start", clockText(s.lost()).c_str());
    if (m_sessionLost) about += (about.empty() ? "" : ", ") + std::string(tr("parts are missing"));
    if (!about.empty()) {
        form::sameLineIfFits(ImGui::CalcTextSize(about.c_str()).x);
        ImGui::TextDisabled("%s", about.c_str());
    }

    // ---- The time bar: how many sounds, red where one was dropped
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), 48.0f * d), max(min.x + size.x, min.y + size.y);
    ImGui::InvisibleButton("##time", size);
    if (ImGui::IsItemActive()) {
        m_sessionAt = from + length * static_cast<double>(std::clamp((ImGui::GetIO().MousePos.x - min.x) / size.x, 0.0f, 1.0f));
        if (m_sessionStream) m_mixer.closeStream(std::exchange(m_sessionStream, 0));
    } else if (ImGui::IsItemDeactivated()) {
        if (m_sessionPlays) playSession(true); // from there
    } else if (ImGui::IsItemHovered()) {
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        if (const float wheel = ImGui::GetIO().MouseWheel; wheel != 0.0f) {
            m_sessionAt = std::clamp(m_sessionAt - static_cast<double>(wheel) / 30.0, from, s.to()); // a frame
            if (m_sessionPlays) playSession(true); // the sound too
        }
        ImGui::SetTooltip("%s", trf("%s. Drag to look at a moment, the mouse wheel goes frame by frame", clockText(length * static_cast<double>((ImGui::GetIO().MousePos.x - min.x) / size.x)).c_str()).c_str());
    }
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f * d);
    const float top = std::max(m_sessionVoices.empty() ? 0.0f : *std::max_element(m_sessionVoices.begin(), m_sessionVoices.end()), 1.0f) * 1.15f, step = size.x / static_cast<float>(std::max<size_t>(m_sessionVoices.size(), 1));
    for (size_t i = 0; i < m_sessionVoices.size(); ++i) {
        const float x = min.x + step * static_cast<float>(i);
        if (m_sessionVoices[i] > 0.0f) draw.AddRectFilled(ImVec2(x, max.y - size.y * m_sessionVoices[i] / top), ImVec2(x + step, max.y), ImGui::GetColorU32(form::accent()));
    }
    const auto xOf = [&](double t) { return min.x + static_cast<float>((t - from) / length) * size.x; };
    float last = -1.0f;
    for (const SessionDrop& c : s.drops()) {
        const float x = xOf(c.time);
        if (x - last < d) continue; // thousands would only cover each other
        draw.AddRectFilled(ImVec2(x - 0.5f * d, min.y), ImVec2(x + 0.5f * d, min.y + 8.0f * d), ImGui::GetColorU32(mkkit::danger()));
        last = x;
    }
    draw.AddLine(ImVec2(xOf(m_sessionAt), min.y), ImVec2(xOf(m_sessionAt), max.y), ImGui::GetColorU32(mkkit::textStrong()), 2.0f * d);

    // ---- That moment
    SessionFrame f;
    if (!s.read(m_sessionAt, f)) {
        ImGui::TextDisabled("%s", tr("Nothing was recorded here."));
        return;
    }
    ImGui::TextUnformatted(trf("%d mixed, %d virtual", static_cast<int>(f.stats.realVoices), static_cast<int>(f.stats.virtualVoices)).c_str());
    if (!f.voices.empty() && smallTable("##voices", {tr("Event"), tr("Volume"), tr("Distance"), tr("Age")}, f.voices.size())) {
        for (size_t i = 0; i < f.voices.size(); ++i) {
            const VoiceInfo& v = f.voices[i];
            const std::string event = eventBehind(v.event);
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (v.virtualVoice) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            if (ImGui::Selectable(((event.empty() ? std::string(tr("clip alone")) : event) + (v.virtualVoice ? tr(" (virtual)") : v.loop ? tr(" (loop)") : "")).c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) select(event);
            cell(mkkit::format("%.2f", static_cast<double>(v.audibility)));
            cell(mkkit::format("%.1f m", static_cast<double>(v.distance)));
            cell(mkkit::format("%.1f s", v.age));
            if (v.virtualVoice) ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    std::vector<const SessionDrop*> around;
    for (const SessionDrop& c : s.drops())
        if (std::fabs(c.time - m_sessionAt) <= 0.5) around.push_back(&c);
    if (!around.empty()) {
        form::section(tr("Dropped around here"));
        for (size_t i = 0; i < std::min<size_t>(around.size(), 12); ++i) ImGui::TextUnformatted((clockText(around[i]->time - from) + "  " + (eventBehind(around[i]->event).empty() ? std::string(tr("clip alone")) : eventBehind(around[i]->event)) + ": " + tr(around[i]->reason.c_str())).c_str());
        if (around.size() > 12) ImGui::TextDisabled("%s", trf("and %d more", static_cast<int>(around.size()) - 12).c_str());
    }
    if (!f.music.track.empty()) {
        form::section(tr("Music"));
        ImGui::TextUnformatted((f.music.track + (f.music.section.empty() ? "" : " / " + f.music.section) + "  " + trf("bar %d, beat %.1f", static_cast<int>(f.music.bar) + 1, static_cast<double>(f.music.beat) + 1.0)).c_str());
    }
    if (!f.params.empty()) {
        form::section(tr("Parameters"));
        for (const auto& [name, value] : f.params) {
            form::label(name.c_str());
            ImGui::AlignTextToFramePadding();
            ImGui::Text("%.3g", static_cast<double>(value));
        }
    }
    form::section(tr("Buses"));
    for (const BusInfo& b : f.buses) {
        form::label(b.name.c_str());
        const std::string text = b.duck < 0.995f || b.snapshot < 0.995f ? mkkit::format("%.2f (x %.2f)", static_cast<double>(b.peak), static_cast<double>(b.duck * b.snapshot)) : mkkit::format("%.2f", static_cast<double>(b.peak));
        ImGui::ProgressBar(std::clamp(b.peak, 0.0f, 1.0f), ImVec2(ImGui::CalcItemWidth(), line + ImGui::GetStyle().FramePadding.y * 2.0f), text.c_str());
    }
}

// ---------------------------------------------------------------- CPU

// A game measures while this is open here, and is told when it isn't: reading its state alone would keep it measuring
void App::updateProfiling() {
    const Instance* game = m_cpuShown && m_profileGame ? watchedGame() : nullptr;
    const uint32_t pid = game ? game->pid : 0;
    if (pid != m_cpuPid) {
        if (m_cpuPid) m_switches.want(m_cpuPid, kProfileRoute, "on=0");
        m_cpuPid = pid;
        m_cpuAsk = 0.0;
    }
    if (!pid || m_time < m_cpuAsk || (m_cpuAsk > 0.0 && m_liveJson["cpu"].type == Json::Type::Object)) return;
    m_switches.want(pid, kProfileRoute, "on=1"); // again when its audio started over
    m_cpuAsk = m_time + 3.0;
}

// Measured only while this is open: the clock reads cost a little themselves
void App::drawCpu() {
    if (!form::foldSection(tr("CPU"), nullptr, true)) return;
    m_cpuShown = true;
    CpuInfo cpu;
    if (m_profileGame) {
        const Instance* game = watchedGame();
        const Json& j = m_liveJson["cpu"];
        if (j.type != Json::Type::Object) {
            ImGui::TextDisabled("%s", game && m_switches.old(game->pid, kProfileRoute) ? tr("This game's engine is older: it doesn't measure the CPU.") : tr("Measuring..."));
            return;
        }
        const auto num = [](const Json& of, const char* key) { return static_cast<float>(of[key].num()); };
        cpu.load = num(j, "load"), cpu.loadMax = num(j, "loadMax"), cpu.voicesUs = num(j, "voicesUs");
        cpu.overruns = static_cast<uint32_t>(j["overruns"].num());
        for (const Json& b : j["buses"].array) {
            BusCpu c;
            c.name = b["name"].str();
            c.filterUs = num(b, "filterUs"), c.eqUs = num(b, "eqUs"), c.compressorUs = num(b, "compressorUs"), c.echoUs = num(b, "echoUs");
            c.reverbUs = num(b, "reverbUs"), c.limiterUs = num(b, "limiterUs"), c.effectsUs = num(b, "effectsUs"), c.maxUs = num(b, "maxUs");
            cpu.buses.push_back(std::move(c));
        }
    } else {
        cpu = m_mixer.cpu();
    }
    form::label(tr("Audio thread"), tr("Of the time a block of sound lasts, how much making it takes: the average of the last second and the longest. Over 100 % it crackles. A debug build takes many times longer"));
    ImGui::ProgressBar(std::clamp(cpu.load, 0.0f, 1.0f), ImVec2(ImGui::CalcItemWidth(), 0.0f), trf("%.1f %%, at most %.1f %%", static_cast<double>(cpu.load) * 100.0, static_cast<double>(cpu.loadMax) * 100.0).c_str());
    form::label(tr("Overruns"), tr("Blocks that took longer than they last"));
    ImGui::AlignTextToFramePadding();
    if (cpu.overruns) ImGui::TextColored(mkkit::danger(), "%u", cpu.overruns);
    else ImGui::TextUnformatted("0");
    form::label(tr("Voices"), tr("Decoding, pitch and place of all sounds together, in microseconds a block"));
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%.0f \xC2\xB5s", static_cast<double>(cpu.voicesUs));
    const auto sum = [](const BusCpu& b) { return b.filterUs + b.eqUs + b.compressorUs + b.echoUs + b.reverbUs + b.limiterUs + b.effectsUs; };
    std::vector<const BusCpu*> buses;
    for (const BusCpu& b : cpu.buses)
        if (sum(b) > 0.0f || b.maxUs > 0.0f) buses.push_back(&b);
    std::stable_sort(buses.begin(), buses.end(), [&](const BusCpu* a, const BusCpu* b) { return sum(*a) > sum(*b); });
    if (buses.empty()) return;
    if (!smallTable("##cpu", {tr("Bus"), tr("Together"), tr("Longest"), tr("Filter"), tr("EQ"), tr("Compressor"), tr("Echo"), tr("Reverb"), tr("Limiter"), tr("Effects")}, buses.size())) return;
    const auto us = [](float v) { cell(v > 0.0f ? mkkit::format("%.1f", static_cast<double>(v)) : std::string("-")); };
    for (const BusCpu* b : buses) {
        ImGui::TableNextRow();
        cell(b->name);
        us(sum(*b)), us(b->maxUs), us(b->filterUs), us(b->eqUs), us(b->compressorUs), us(b->echoUs), us(b->reverbUs), us(b->limiterUs), us(b->effectsUs);
    }
    ImGui::EndTable();
}

// ---------------------------------------------------------------- Banks

void App::drawBanks() {
    const Json& live = m_liveJson;
    if (m_profileGame && live["banks"].type != Json::Type::Array) return; // an older game doesn't say
    form::section(tr("Clips in memory"));
    std::vector<BankInfo> banks;
    uint64_t together = 0;
    std::map<std::string, float> loading;
    if (m_profileGame) {
        for (const Json& b : live["banks"].array) {
            BankInfo i;
            i.name = b["name"].str();
            i.loaded = b["loaded"].flag();
            i.events = static_cast<uint32_t>(b["events"].num());
            i.bytes = static_cast<uint64_t>(b["bytes"].num());
            if (b["progress"].type == Json::Type::Number) loading[i.name] = static_cast<float>(b["progress"].num());
            banks.push_back(std::move(i));
        }
        together = static_cast<uint64_t>(live["stats"]["clipBytes"].num());
    } else {
        m_mixer.banks(banks);
        together = m_mixer.stats().clipBytes;
        for (const BankInfo& b : banks)
            if (!b.loaded && !m_banksOff.contains(b.name)) loading[b.name] = m_mixer.bankProgress(b.name);
    }
    for (const BankInfo& b : banks) {
        ImGui::PushID(b.name.c_str());
        form::label(b.name.empty() ? tr("Always loaded") : b.name.c_str());
        const std::string text = trf("%.1f MB, %d event(s)", static_cast<double>(b.bytes) / 1048576.0, static_cast<int>(b.events));
        const auto at = loading.find(b.name);
        if (at != loading.end() && !b.loaded) {
            ImGui::ProgressBar(at->second, ImVec2(ImGui::CalcItemWidth(), 0.0f), trf("loading, %.0f %%", static_cast<double>(at->second) * 100.0).c_str());
        } else {
            ImGui::AlignTextToFramePadding();
            if (b.loaded) ImGui::TextUnformatted(text.c_str());
            else ImGui::TextDisabled("%s", tr("not loaded"));
        }
        if (!m_profileGame && m_audio && !b.name.empty()) {
            ImGui::SameLine();
            if (b.loaded) {
                if (ImGui::SmallButton(tr("Unload"))) {
                    m_banksOff.insert(b.name);
                    m_mixer.unloadBank(b.name);
                }
                ImGui::SetItemTooltip("%s", tr("Hear how the preview is without it: its events play from disk"));
            } else if (at == loading.end() && ImGui::SmallButton(tr("Load"))) {
                m_banksOff.erase(b.name);
                m_mixer.loadBankAsync(b.name);
            }
        }
        ImGui::PopID();
    }
    form::label(tr("Together"));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(mkkit::format("%.1f MB", static_cast<double>(together) / 1048576.0).c_str());
}

// ---------------------------------------------------------------- How a clip is shipped

void App::drawCompression(EventDef& e) {
    setting(e, tr("Compression"), tr("How the export packs the clips of this event. Automatic: as the project says for each platform. The clips in the project stay as they are"), &EventDef::compress);
    const std::string kind = e.compress.substr(0, e.compress.find(' '));
    const char* names[] = {tr("automatic"), tr("none (WAV)"), "Ogg Vorbis", "Opus"};
    int now = kind == "none" ? 1 : kind == "vorbis" ? 2 : kind == "opus" ? 3 : 0;
    if (ImGui::Combo("##compress", &now, names, 4)) e.compress = now == 1 ? "none" : now == 2 ? "vorbis 5" : now == 3 ? "opus 64" : "";
    if (now >= 2) {
        const size_t space = e.compress.find(' ');
        int value = space == std::string::npos ? 0 : std::atoi(e.compress.c_str() + space);
        form::label(now == 2 ? tr("Quality") : tr("Bit rate"), now == 2 ? tr("1 is the smallest file, 10 the best") : tr("32 is enough for a voice, 64 to 96 for effects. The game has to be built with Opus (mealkit_audio_opus)"));
        if (form::slider("##amount", &value, now == 2 ? 1 : 16, now == 2 ? 10 : 256, now == 2 ? "%d" : "%d kbit/s", ImGuiSliderFlags_AlwaysClamp)) e.compress = (now == 2 ? "vorbis " : "opus ") + std::to_string(value);
    }
    if (m_time >= m_settingsRead) {
        m_settingsRead = m_time + 2.0;
        m_settingsText = fileText(pathOf(m_project) / "mealkit.project").value_or(std::string());
    }
    const ShippedAs as = shippedAs(m_settingsText, e.compress);
    form::label(tr("Shipped as"), tr("On computers, Android and in browsers. The project's own settings are soundCodecDesktop, soundCodecAndroid and soundCodecWeb"));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted((as.desktop == as.android && as.android == as.web ? as.desktop : as.desktop + " / " + as.android + " / " + as.web).c_str());

    // ---- The encoder is in the engine, so a running game does it
    const ClipRef* clip = clipAt(e, 0);
    form::label("");
    const bool busy = m_encodeJob.valid();
    ImGui::BeginDisabled(!clip || busy || !m_audio || !watchedGame() || m_userDir.empty());
    if (ImGui::Button(tr("Listen as shipped"))) ImGui::OpenPopup("##listen");
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", watchedGame() ? tr("The game packs the first clip as the export would, and it is played here") : tr("Needs a running game or editor: the encoder is in the engine"));
    if (ImGui::BeginPopup("##listen")) {
        std::vector<std::string> codecs;
        for (const std::string& c : {as.desktop, as.android, as.web, std::string("vorbis 5"), std::string("opus 32"), std::string("opus 64")})
            if (std::find(codecs.begin(), codecs.end(), c) == codecs.end()) codecs.push_back(c);
        for (const std::string& c : codecs)
            if (ImGui::MenuItem(c.c_str())) encodeClip(clip->name, c);
        ImGui::EndPopup();
    }
    if (busy) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Packing..."));
    } else if (clip && m_encoded.clip == clip->name) {
        ImGui::SameLine();
        ImGui::TextUnformatted(trf("%s: %.0f KB to %.0f KB", m_encoded.codec.c_str(), m_encoded.before / 1024.0, m_encoded.after / 1024.0).c_str());
    }
}

void App::encodeClip(const std::string& clip, const std::string& codec) {
    const Instance* game = watchedGame();
    if (!game || m_encodeJob.valid()) return;
    m_encodeJob = inBackground([to = *game, clip, codec] {
        Encoded out;
        out.clip = clip;
        out.codec = codec;
        const HttpResult r = request(to, "POST", "audio/encode", "clip=" + urlEncode(clip) + "&codec=" + urlEncode(codec), 20000);
        Json j;
        Json::parse(r.body, j);
        out.old = r.status == 404 && j["ok"].type == Json::Type::Null;
        out.before = j["before"].num();
        out.after = j["after"].num();
        if (r.status != 200) out.error = j["error"].str(r.status ? std::to_string(r.status) : std::string());
        else if (!fromBase64(j["data"].str(), out.bytes) || out.bytes.empty()) out.error = "base64";
        out.ok = r.status == 200 && out.error.empty();
        return out;
    });
}

void App::updateEncoded() {
    if (!m_encodeJob.valid() || m_encodeJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    Encoded e = m_encodeJob.get();
    if (!e.ok) {
        notify(e.old ? std::string(tr("This game's engine is older: it can't pack a clip.")) : e.error.empty() ? std::string(tr("The game doesn't answer")) : trf("The game says: %s", e.error.c_str()), true);
        return;
    }
#ifndef MKAUDIO_TOOL_OPUS
    if (e.codec.starts_with("opus")) {
        m_encoded = std::move(e);
        m_notices.warn(tr("This build of MkAudio can't play Opus, so only the size is known."));
        return;
    }
#endif
    // A new name each time: the mixer keeps the clips it has read
    discard(m_encodedFile);
    const char* kind = e.codec.starts_with("vorbis") ? ".ogg" : e.codec.starts_with("opus") ? ".opus" : ".wav";
    m_encodedFile = utf8Of(pathOf(m_userDir) / ("shipped-" + std::to_string(SDL_GetPerformanceCounter()) + kind));
    if (!writeWhole(pathOf(m_encodedFile), e.bytes)) {
        notify(trf("Cannot write %s", m_encodedFile.c_str()), true);
        return;
    }
    e.bytes.clear();
    m_encoded = std::move(e);
    playClip(m_encodedFile, 0.0);
}

// ---------------------------------------------------------------- Problems

// The code plays a name that isn't there: an event, track or snapshot with it, ready for the rest
void App::createPlayed(const std::string& name, PlayedKind kind) {
    if (!validName(name)) return;
    if (kind == PlayedKind::Music) {
        if (indexOf(m_file.music, name) >= 0) return;
        MusicDef d;
        d.name = name;
        m_file.music.push_back(std::move(d));
        m_musicSelected = static_cast<int>(m_file.music.size()) - 1;
        m_shell.dock.show("Music");
        notify(trf("Made the track %s. It needs a file.", name.c_str()));
        return;
    }
    if (kind == PlayedKind::Snapshot) {
        if (indexOf(m_file.snapshots, name) >= 0) return;
        SnapshotDef s;
        s.name = name;
        m_file.snapshots.push_back(std::move(s));
        m_shell.dock.show("Mix");
        notify(trf("Made the snapshot %s. It changes nothing yet.", name.c_str()));
        return;
    }
    if (indexOf(m_file.events, name) >= 0) return;
    EventDef e;
    e.name = name;
    m_file.events.push_back(std::move(e));
    selectEvent(static_cast<int>(m_file.events.size()) - 1);
    m_shell.dock.show("Event");
    notify(trf("Made the event %s. It needs a clip.", name.c_str()));
}

} // namespace mkaudio::tool
