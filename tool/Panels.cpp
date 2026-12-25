// The Profiler and Problems panels and the WAV export of App (App.h).
#include "App.h"
#include "AppShared.h"
#include "Markers.h"
#include "Space.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <functional>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {

constexpr double kProfileSeconds = 30.0;

} // namespace

// ---------------------------------------------------------------- Export

void App::exportDialog() {
    if (!eventSelected()) return;
    m_exportEvent = m_file.events[static_cast<size_t>(m_selected)].name;
    static const SDL_DialogFileFilter filters[] = {{"WAV", "wav"}};
    const std::string name = m_exportEvent + ".wav";
    SDL_ShowSaveFileDialog(
        [](void* user, const char* const* files, int) {
            if (!files || !files[0]) return;
            App& app = *static_cast<App*>(user);
            std::lock_guard<std::mutex> lock(app.m_pendingMutex);
            app.m_pendingExport = files[0];
        },
        this, static_cast<SDL_Window*>(window), filters, 1, name.c_str());
}

void App::exportWav(const std::string& path) {
    EventFile resolved = m_file;
    resolveClips(resolved, [this](const std::string& name) { return resolveClip(name); });
    Rendered sound;
    std::string error;
    if (!renderEvent(resolved, m_exportEvent, sound, error)) {
        notify(trf("Cannot export %s: %s", m_exportEvent.c_str(), error.c_str()), true);
        return;
    }
    std::filesystem::path target = pathOf(path);
    if (!target.has_extension()) target += ".wav";
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    const std::string bytes = writeWav(sound);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    if (!out) notify(trf("Cannot write %s", utf8Of(target).c_str()), true);
    else notify(trf("Exported %s (%.1f s)", utf8Of(target).c_str(), static_cast<double>(sound.samples.size() / sound.channels) / sound.sampleRate));
}

// ---------------------------------------------------------------- Problems

void App::checkProblems() {
    if (!m_project.empty()) m_checkAsked = true;
}

void App::updateProblems() {
    if (m_checkJob.valid()) {
        if (m_checkJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        CheckJob done = m_checkJob.get();
        if (!m_checkAsked) { // else it is out of date already
            m_problems = std::move(done.problems);
            m_checkedText = std::move(done.text);
            m_surfaces = std::move(done.surfaces);
            m_playedKinds = std::move(done.played);
        }
    }
    if (m_project.empty() || !std::exchange(m_checkAsked, false)) return;
    scanClips();
    refreshVoices();
    EventFile resolved = m_file;
    resolveClips(resolved, [this](const std::string& name) { return resolveClip(name); });
    CheckOptions options;
    options.audioFiles = m_clipFiles;
    m_checkJob = std::async(std::launch::async, [text = writeEvents(m_file), file = std::move(resolved), options = std::move(options), assets = pathOf(assetsDir()), texts = m_allTexts, project = pathOf(m_project)]() mutable {
        std::map<std::string, PlayedKind> played;
        codeOptions(project, codeFolders(project), file, options, &played);
        voiceOptions(assets, texts, options);
        options.surfaces = sceneSurfaces(assets);
        return CheckJob{text, checkEvents(file, options), options.surfaces, std::move(played)};
    });
}

// Shows what a problem is about
void App::goTo(const Problem& p) {
    if (p.issue == Issue::MarkerOutside) showMarker(p.kind, p.name, markerIn(p.detail), true);
    if (p.kind == "event") {
        select(p.name);
        m_shell.dock.show("Event");
    } else if (p.kind == "preset") {
        for (size_t i = 0; i < m_file.presets.size(); ++i)
            if (m_file.presets[i].name == p.name) selectPreset(static_cast<int>(i));
        m_shell.dock.show("Event");
    } else if (p.kind == "music") {
        for (size_t i = 0; i < m_file.music.size(); ++i)
            if (m_file.music[i].name == p.name) {
                m_musicSelected = static_cast<int>(i);
                if (const std::string section = markerIn(p.detail); holds(m_file.music[i].sections, section)) m_sectionShown = section;
            }
        m_shell.dock.show("Music");
    } else if (p.kind == "mixbus") {
        m_shell.dock.show("Buses");
    } else if (p.kind == "snapshot") {
        m_shell.dock.show("Mix");
    } else if (p.kind == "material" || p.issue == Issue::MaterialTwice || p.issue == Issue::MaterialUnknown) {
        m_shell.dock.show("Materials");
    } else if (p.kind == "clip") {
        playClip(resolveClip(p.name), 0.0);
    }
}

void App::drawProblems() {
    bool* open = m_shell.dock.panel("Problems"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    if (!ImGui::Begin(panelTitle(kIconProblems, "Problems").c_str(), open)) { // behind another tab: nothing is checked
        ImGui::End();
        return;
    }
    const bool busy = m_checkAsked || m_checkJob.valid();
    const bool current = !m_checkedText.empty() && m_checkedText == writeEvents(m_file);
    if (!busy && !current && !ImGui::IsAnyItemActive()) checkProblems(); // checked again after every edit
    std::string create;
    PlayedKind createAs = PlayedKind::Event;
    ImGui::AlignTextToFramePadding();
    const int errors = static_cast<int>(std::count_if(m_problems.begin(), m_problems.end(), [](const Problem& p) { return p.error; }));
    if (m_checkedText.empty()) ImGui::TextDisabled("%s", tr("Checking..."));
    else ImGui::TextDisabled("%s", trf("%d error(s), %d warning(s)", errors, static_cast<int>(m_problems.size()) - errors).c_str());
    if (!m_checkedText.empty() && m_problems.empty()) mkkit::emptyState(tr("No problems found."));
    if (!m_problems.empty() && ImGui::BeginTable("##problems", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Where"), ImGuiTableColumnFlags_None, 1.0f);
        ImGui::TableSetupColumn(tr("Problem"), ImGuiTableColumnFlags_None, 2.0f);
        ImGui::TableHeadersRow();
        for (size_t i = 0; i < m_problems.size(); ++i) {
            const Problem& p = m_problems[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(p.name.empty() ? tr("whole project") : p.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) goTo(p);
            const std::string played = p.issue == Issue::UnknownPlayed ? playedIn(p.detail) : std::string();
            const PlayedKind kind = playedKind(m_playedKinds, p.detail);
            if (!played.empty() && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) create = played, createAs = kind;
            if (!played.empty() && ImGui::BeginPopupContextItem("##create")) {
                if (ImGui::MenuItem(kind == PlayedKind::Music ? tr("Create this track") : kind == PlayedKind::Snapshot ? tr("Create this snapshot") : tr("Create this event"))) create = played, createAs = kind;
                ImGui::EndPopup();
            }
            ImGui::SetItemTooltip("%s", !played.empty() ? tr("Double-click to create it") : p.kind == "clip" ? tr("Click to hear this clip alone") : p.name.empty() ? tr("The sum of all clips") : tr("Click to show it"));
            ImGui::TableNextColumn();
            ImGui::PushStyleColor(ImGuiCol_Text, p.error ? mkkit::danger() : mkkit::warning());
            ImGui::TextWrapped("%s", trf(issueText(p.issue), p.detail.c_str()).c_str());
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();
    if (!create.empty()) createPlayed(create, createAs);
}

// ---------------------------------------------------------------- Profiler

void App::sampleProfile() {
    const bool fresh = std::exchange(m_liveFresh, false);
    if (!m_profiling || m_profilePaused || (m_profileGame ? !fresh : !m_audio)) return;
    Sample s;
    s.time = m_time;
    const auto add = [&](const std::string& event, bool silent) {
        const auto at = std::find(m_sampleNames.begin(), m_sampleNames.end(), event);
        const uint16_t name = static_cast<uint16_t>(at - m_sampleNames.begin());
        if (at == m_sampleNames.end()) m_sampleNames.push_back(event);
        auto row = std::find_if(s.rows.begin(), s.rows.end(), [&](const Sample::Row& r) { return r.name == name; });
        if (row == s.rows.end()) row = s.rows.insert(s.rows.end(), {name, 0, 0});
        ++(silent ? row->silent : row->mixed);
    };
    if (m_profileGame) {
        const Json& j = m_liveJson;
        s.mixed = static_cast<uint32_t>(j["stats"]["realVoices"].num());
        s.silent = static_cast<uint32_t>(j["stats"]["virtualVoices"].num());
        s.ms = static_cast<float>(j["stats"]["updateMs"].num());
        for (const Json& v : j["voices"].array) add(v["event"].str(), v["virtual"].flag());
        for (const Json& b : j["buses"].array)
            if (b["name"].str() == "master") s.peak = static_cast<float>(b["peak"].num());
    } else {
        const Stats& st = m_mixer.stats();
        s.mixed = st.realVoices;
        s.silent = st.virtualVoices;
        s.ms = static_cast<float>(st.updateMs);
        std::vector<VoiceInfo> voices;
        m_mixer.voices(voices);
        for (const VoiceInfo& v : voices)
            if (!v.waiting) {
                const std::string name = eventBehind(v.event);
                add(name.empty() ? std::string(tr("clip alone")) : name, v.virtualVoice);
            }
        std::vector<BusInfo> buses;
        m_mixer.buses(buses);
        if (!buses.empty()) s.peak = buses[0].peak;
    }
    m_samples.push_back(std::move(s));
    while (m_samples.front().time < m_time - kProfileSeconds) m_samples.pop_front();
}

void App::drawProfiler() {
    m_profiling = m_sessionFocused = false;
    bool* open = m_shell.dock.panel("Profiler"); // nullptr: closed
    const bool wasGame = m_profileGame;
    if (open) dockWithEvent();
    const bool shown = open && ImGui::Begin(panelTitle(kIconProfiler, "Profiler").c_str(), open);
    if (!shown) {
        if (open) ImGui::End();
        m_samples.clear(); // recorded only while someone can look
        if (m_sessionPlays) playSession(false);
        return;
    }
    m_profiling = true;
    form::beginSegments();
    if (form::segment(tr("Preview"), !m_profileGame)) m_profileGame = false;
    if (form::segment(tr("Running game"), m_profileGame)) m_profileGame = true;
    form::endSegments();
    if (m_profileGame != wasGame) m_samples.clear();
    ImGui::SameLine();
    if (iconButton(kIconPause, tr("Pause"), false, tr("Keeps the picture still; the sound goes on"), m_profilePaused)) m_profilePaused = !m_profilePaused;
    form::sameLineIfFits(100.0f * form::dpi());
    drawSessionButtons();
    if (m_session && m_sessionShown) {
        m_sessionFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
        drawSession();
        ImGui::End();
        return;
    }
    if (m_profileGame && m_live.empty()) {
        mkkit::emptyState(tr("No running game or editor for this project."));
        ImGui::End();
        return;
    }

    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const float dpi = form::dpi();
    const double now = m_samples.empty() ? m_time : m_samples.back().time, begin = now - kProfileSeconds;
    const ImU32 back = ImGui::GetColorU32(ImGuiCol_FrameBg), accent = ImGui::GetColorU32(form::accent()), dim = ImGui::GetColorU32(mkkit::gray(8));
    // A strip in the value column; calls bar(x0, x1, sample) for every sample and returns whether the mouse is on one
    const auto strip = [&](float height, const std::function<void(float, float, ImVec2, ImVec2, const Sample&)>& bar) -> const Sample* {
        const ImVec2 min = ImGui::GetCursorScreenPos(), max(min.x + std::max(ImGui::GetContentRegionAvail().x, 1.0f), min.y + height);
        ImGui::Dummy(ImVec2(max.x - min.x, height));
        const bool hovered = ImGui::IsItemHovered();
        draw.AddRectFilled(min, max, back, 3.0f * dpi);
        const auto xOf = [&](double t) { return min.x + static_cast<float>((t - begin) / kProfileSeconds) * (max.x - min.x); };
        const Sample* under = nullptr;
        for (size_t i = 0; i < m_samples.size(); ++i) {
            const float x0 = std::max(xOf(m_samples[i].time), min.x), x1 = i + 1 < m_samples.size() ? xOf(m_samples[i + 1].time) : max.x;
            bar(x0, std::max(x1, x0), min, max, m_samples[i]);
            if (hovered && ImGui::GetIO().MousePos.x >= x0 && ImGui::GetIO().MousePos.x < x1) under = &m_samples[i];
        }
        return under;
    };
    const auto graph = [&](const char* name, const char* tooltip, float top, const std::function<float(const Sample&)>& value, const char* format, float limit) {
        form::label(name, tooltip);
        const Sample* at = strip(40.0f * dpi, [&](float x0, float x1, ImVec2 min, ImVec2 max, const Sample& s) {
            const float h = std::clamp(value(s) / top, 0.0f, 1.0f) * (max.y - min.y);
            if (h > 0.0f) draw.AddRectFilled(ImVec2(x0, max.y - h), ImVec2(x1, max.y), accent);
        });
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        if (limit > 0.0f && limit <= top) {
            const float y = max.y - limit / top * (max.y - min.y);
            draw.AddLine(ImVec2(min.x, y), ImVec2(max.x, y), ImGui::GetColorU32(mkkit::warning()));
        }
        const std::string text = m_samples.empty() ? std::string() : mkkit::format(format, static_cast<double>(value(at ? *at : m_samples.back())));
        draw.AddText(ImVec2(min.x + 6.0f * dpi, min.y + 2.0f * dpi), ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
    };
    float most = 8.0f, slowest = 0.5f;
    for (const Sample& s : m_samples) {
        most = std::max(most, static_cast<float>(s.mixed + s.silent) * 1.2f);
        slowest = std::max(slowest, s.ms * 1.2f);
    }
    const float limit = m_profileGame ? 0.0f : static_cast<float>(m_mixer.maxVoices());
    graph(tr("Voices"), tr("Sounds mixed at once. At the line, the quietest ones are dropped."), most, [](const Sample& s) { return static_cast<float>(s.mixed); }, "%.0f", limit);
    graph(tr("Time"), tr("What the audio takes of a frame, without the mixing on its own thread"), slowest, [](const Sample& s) { return s.ms; }, "%.3f ms", 0.0f);
    graph(tr("Level"), tr("Peak of the master bus. Over the line it distorts."), 1.25f, [](const Sample& s) { return s.peak; }, "%.2f", 1.0f);

    // Every event that sounded: mixed in the accent color, virtual (not mixed) in gray, taller with more at once; a red mark where one was dropped
    form::section(tr("Events"));
    std::vector<int> peaks(m_sampleNames.size(), 0);
    for (const Sample& s : m_samples)
        for (const Sample::Row& r : s.rows) peaks[r.name] = std::max(peaks[r.name], r.mixed + r.silent);
    struct Drop {
        double time;
        const char* reason;
    };
    std::vector<std::pair<std::string, std::vector<Drop>>> dropped;
    const auto addDrop = [&](const std::string& event, double time, const char* reason) {
        if (time < begin || time > now) return;
        auto at = std::find_if(dropped.begin(), dropped.end(), [&](const auto& d) { return d.first == event; });
        if (at == dropped.end()) at = dropped.insert(dropped.end(), {event, {}});
        at->second.push_back({time, reason});
    };
    if (m_profileGame) {
        for (const LiveDrop& d : m_liveDrops.drops) addDrop(d.event, d.time, d.reason.c_str());
    } else {
        for (const CullInfo& c : m_mixer.culls()) addDrop(eventBehind(c.event), c.time, c.reason); // the mixer's clock runs with m_time
    }
    std::vector<std::string> rows;
    for (size_t i = 0; i < peaks.size(); ++i)
        if (peaks[i] > 0) rows.push_back(m_sampleNames[i]);
    for (const auto& d : dropped)
        if (std::find(rows.begin(), rows.end(), d.first) == rows.end()) rows.push_back(d.first);
    std::sort(rows.begin(), rows.end());
    if (rows.empty()) ImGui::TextDisabled("%s", tr("Nothing has played yet."));
    if (m_profileGame) {
        ImGui::PushTextWrapPos(0.0f);
        if (!m_liveDrops.known()) ImGui::TextDisabled("%s", tr("This game's engine is older: it doesn't say which sounds were dropped."));
        else if (const uint64_t missed = m_liveDrops.missed(begin)) ImGui::TextDisabled("%s", trf("%d more were dropped between two looks", static_cast<int>(missed)).c_str());
        ImGui::PopTextWrapPos();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 2.0f * dpi));
    for (const std::string& name : rows) {
        const size_t index = static_cast<size_t>(std::find(m_sampleNames.begin(), m_sampleNames.end(), name) - m_sampleNames.begin());
        const float top = static_cast<float>(std::max(index < peaks.size() ? peaks[index] : 0, 1));
        form::label(name.c_str());
        const Sample::Row none{};
        const auto rowOf = [&](const Sample& s) -> const Sample::Row& {
            for (const Sample::Row& r : s.rows)
                if (r.name == index) return r;
            return none;
        };
        const Sample* at = strip(ImGui::GetFrameHeight(), [&](float x0, float x1, ImVec2 min, ImVec2 max, const Sample& s) {
            const Sample::Row& r = rowOf(s);
            const float unit = (max.y - min.y - 4.0f * dpi) / top, bottom = max.y - 2.0f * dpi;
            if (r.mixed) draw.AddRectFilled(ImVec2(x0, bottom - unit * r.mixed), ImVec2(x1, bottom), accent);
            if (r.silent) draw.AddRectFilled(ImVec2(x0, bottom - unit * (r.mixed + r.silent)), ImVec2(x1, bottom - unit * r.mixed), dim);
        });
        const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
        const char* reason = nullptr;
        for (const auto& d : dropped) {
            if (d.first != name) continue;
            for (const Drop& c : d.second) {
                const float x = min.x + static_cast<float>((c.time - begin) / kProfileSeconds) * (max.x - min.x);
                draw.AddRectFilled(ImVec2(x - dpi, min.y), ImVec2(x + dpi, max.y), ImGui::GetColorU32(mkkit::danger()));
                if (ImGui::IsItemHovered() && std::fabs(ImGui::GetIO().MousePos.x - x) < 4.0f * dpi) reason = c.reason;
            }
        }
        if (reason) ImGui::SetTooltip("%s", trf("dropped: %s", tr(reason)).c_str());
        else if (at) ImGui::SetTooltip("%s", trf("%d mixed, %d virtual", rowOf(*at).mixed, rowOf(*at).silent).c_str());
    }
    ImGui::PopStyleVar();

    drawProfilerSpace();

    drawCpu();
    drawBanks();
    ImGui::End();
}

} // namespace mkaudio::tool
