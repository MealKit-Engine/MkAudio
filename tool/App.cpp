#include "App.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Style.h>
#include <mkkit/Controls.h>
#include <mkkit/Fonts.h>
#include <mkkit/FuzzyMatch.h>
#include <mkkit/Form.h>
#include <mkkit/Dialogs.h>
#include <mkkit/Language.h>
#include <mkkit/List.h>
#include <mkkit/StatusBar.h>

#include <mkcontract/User.h>

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <chrono>
#include <utility>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <functional>
#include <sstream>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr const char* kEventsFile = "sounds.events"; // relative to assets
constexpr const char* kLayoutMark = "###Layout2"; // a new number lays every saved layout out again
constexpr uint32_t kWaveBins = 1024;
constexpr const char* kClosedPanels[] = {"Soundboard", "Top view"};
constexpr const char* kClosedMark = "###Closed1";
constexpr const char* kOldTable = "sounds.table";    // MealKit engine 0.5 format (loaded and migrated)

// Checkbox and radio colors (engine docs/TOOL_DESIGN.md 3.1, 3.2): a gray 4 box on a gray 2 panel is about 1.25:1, so an unchecked
// box gets a gray 9 outline (gray 11 hovered) and a checked one the accent fill with a gray 12 mark. Same as MkRender tool/App.cpp

bool readFile(const std::filesystem::path& p, std::string& out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream text;
    text << in.rdbuf();
    out = text.str();
    return true;
}

// Distance attenuation graph: 1 up to min, 0 at max (the runtime's own curve). d = preview distance
void attenuationPlot(Falloff falloff, float minDistance, float maxDistance, float d) {
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 60.0f * ImGui::GetStyle().FontScaleDpi);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + size.x, p0.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
    const float range = std::max(maxDistance * 1.2f, 1.0f), pad = 6.0f;
    auto xOf = [&](float v) { return p0.x + pad + v / range * (size.x - 2 * pad); };
    const float top = p0.y + pad, bottom = p1.y - pad;
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_PlotLines);
    dl->AddLine(ImVec2(xOf(0), top), ImVec2(xOf(minDistance), top), color, 2.0f);
    constexpr int kPoints = 48;
    ImVec2 points[kPoints + 1];
    for (int i = 0; i <= kPoints; ++i) {
        const float at = minDistance + (maxDistance - minDistance) * static_cast<float>(i) / kPoints;
        points[i] = ImVec2(xOf(at), bottom - (bottom - top) * attenuation(falloff, minDistance, maxDistance, at));
    }
    dl->AddPolyline(points, kPoints + 1, color, 0, 2.0f);
    dl->AddLine(ImVec2(xOf(maxDistance), bottom), ImVec2(xOf(range), bottom), color, 2.0f);
    dl->AddLine(ImVec2(xOf(std::min(d, range)), p0.y + 2), ImVec2(xOf(std::min(d, range)), p1.y - 2), ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::Dummy(size);
}

} // namespace

void drawWave(ImDrawList& draw, ImVec2 min, ImVec2 max, const std::vector<float>& peaks, float step, float played) {
    const float width = max.x - min.x, middle = (min.y + max.y) * 0.5f, half = (max.y - min.y) * 0.5f;
    const int columns = static_cast<int>(width / step);
    if (peaks.empty() || columns <= 0) return;
    const ImU32 color = ImGui::GetColorU32(mkkit::gray(11)), done = ImGui::GetColorU32(mkkit::accent());
    const size_t n = peaks.size();
    for (int i = 0; i < columns; ++i) {
        const size_t from = n * static_cast<size_t>(i) / static_cast<size_t>(columns);
        const size_t to = std::max(from + 1, n * static_cast<size_t>(i + 1) / static_cast<size_t>(columns));
        float peak = 0.0f;
        for (size_t k = from; k < to; ++k) peak = std::max(peak, peaks[k]);
        const float h = std::max(peak * half, 0.5f), x = min.x + static_cast<float>(i) * step;
        draw.AddRectFilled(ImVec2(x, middle - h), ImVec2(x + std::max(step * 0.65f, 1.0f), middle + h),
                           static_cast<float>(i) < played * static_cast<float>(columns) ? done : color);
    }
}

// ---------------------------------------------------------------- Start/end

bool App::init(const std::string& projectDir, const std::string& userDir) {
    m_userDir = userDir;
    buildCommands(userDir);
    Desc d;
    d.streamFromMemory = true; // another program may render over a file while it plays
    d.log = [this](LogLevel, const std::string& text) {
        std::lock_guard<std::mutex> lock(m_pendingMutex); // waveforms are read on another thread
        m_audioLog.push_back(text);
    };
    mkkit::loadLanguage();
    if (!languageOverride.empty()) setLanguage(languageOverride);
    m_audio = m_mixer.init(d);
    if (!m_audio) notify(tr("No audio output device: preview is off"), true);
    m_remember = !userDir.empty();
    m_icons.setRenderer(renderer);
    m_picker.icon = [this](const mkcontract::ProjectInfo& p) { return m_icons.get(p); };
    m_picker.iconFont = iconFont;
    m_picker.self = "MkAudio";
    m_picker.launch = [this](const std::string& name, const std::vector<std::string>& args) {
        std::string error;
        if (!mkkit::launch(args, error)) notify(trf("Cannot start %s: %s", name.c_str(), error.c_str()), true);
    };
    if (!projectDir.empty()) openProject(projectDir);
    return true;
}

void App::shutdown() {
    m_livePreview.stop(); // the games go back to the saved file
    m_mixer.shutdown();
    m_icons.clear();
}

bool App::dirty() const { return !m_project.empty() && writeEvents(m_file) != m_savedText; }

bool App::broken(const EventDef& e) const {
    bool any = false, missing = false;
    forEachClip(e, [&](const ClipRef& c) {
        any = true;
        missing = missing || resolveClip(c.name).empty();
    });
    return !any || missing;
}

void App::takePick(mkkit::ProjectPick pick) {
    if (pick == mkkit::ProjectPick::Browse) openProjectDialog();
    if (pick == mkkit::ProjectPick::Open) requestProject(m_picker.directory());
}

void App::requestProject(const std::string& dir) {
    if (dirty()) m_nextProject = dir; // drawUnsavedDialog
    else openProject(std::string(dir));
}

std::string App::title() const {
    if (m_project.empty()) return "MkAudio";
    return std::string(dirty() ? "* " : "") + utf8Of(pathOf(m_project).filename()) + " - MkAudio";
}

void App::setPendingProject(const std::string& dir) {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_pendingProject = dir;
}

void App::select(const std::string& event) {
    for (size_t i = 0; i < m_file.events.size(); ++i)
        if (m_file.events[i].name == event) selectEvent(static_cast<int>(i));
}

bool App::openProject(const std::string& dir) {
    const std::filesystem::path root = pathOf(dir);
    std::error_code ec;
    if (!std::filesystem::is_directory(root / "assets", ec)) {
        notify(trf("Not a MealKit project (no assets folder): %s", dir.c_str()), true);
        return false;
    }
    m_mixer.stopAll();
    m_mixer.stopMusic(0.1f);
    m_sound = m_music = {};
    m_soundFor = -1;
    m_project = utf8Of(std::filesystem::absolute(root, ec));
    mkcontract::readProject(m_project, m_info); // without mealkit.project the folder's name is shown
    if (m_remember && m_info.valid) mkcontract::addRecentProject(m_project);
    m_selected = m_previewFor = m_musicSelected = m_presetSelected = -1;
    m_renaming = m_musicRenaming = m_snapRenaming = -1;
    m_history.clear();
    m_also.clear();
    m_audition = {};
    m_compare.reset();
    m_trial.reset();
    m_versions.clear();
    stopRows();
    readFolds();
    loadBoards();
    m_waves.clear();
    m_fines.clear();
    m_waveViews.clear();
    m_clipStates.clear();
    m_unreadable.clear();
    m_watched.clear();
    m_watchAt = 0;
    m_waveQueue.clear();
    m_measured.clear();
    m_measureQueue.clear();
    m_measuredText.clear();
    m_problems.clear();
    m_checkedText.clear();
    m_samples.clear();
    load();
    scanClips();
    refreshLive(true);
    return true;
}

std::string App::assetsDir() const { return utf8Of(pathOf(m_project) / "assets"); }
std::string App::eventsPath() const { return utf8Of(pathOf(m_project) / "assets" / kEventsFile); }

std::string App::resolveClip(const std::string& name) const {
    std::error_code ec;
    const std::filesystem::path p = pathOf(m_project) / "assets" / pathOf(name);
    return std::filesystem::is_regular_file(p, ec) ? utf8Of(p) : std::string();
}

const App::Wave* App::wave(const std::string& clip) {
    const std::string path = resolveClip(clip);
    return path.empty() ? nullptr : waveOf(path);
}

const App::Wave* App::waveOf(const std::string& path) {
    Wave& w = m_waves[path];
    if (w.queued || (w.checked > 0.0 && m_time - w.checked < 1.0)) return &w;
    std::error_code ec;
    const auto time = std::filesystem::last_write_time(pathOf(path), ec);
    if (w.checked == 0.0 || (!ec && time != w.time)) {
        w.time = time;
        w.queued = true;
        m_waveQueue.push_back(path);
    }
    w.checked = std::max(m_time, 1e-6);
    return &w;
}

void App::updateWaves() {
    if (m_waveJob.valid()) {
        if (m_waveJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        WaveJob job = m_waveJob.get();
        if (const auto it = m_waves.find(job.file); it != m_waves.end()) { // else another project was opened meanwhile
            it->second.peaks = std::move(job.peaks);
            it->second.seconds = job.seconds;
            it->second.failed = !job.ok;
            it->second.queued = false;
        }
    }
    if (m_waveQueue.empty()) return;
    std::string path = std::move(m_waveQueue.front());
    m_waveQueue.pop_front();
    m_waveJob = std::async(std::launch::async, [this, path = std::move(path)] {
        WaveJob job;
        job.file = path;
        job.ok = m_mixer.peaks(path, kWaveBins, job.peaks, job.seconds);
        return job;
    });
}

void App::scanClips() {
    m_clipFiles.clear();
    std::error_code ec;
    const std::filesystem::path root = pathOf(assetsDir());
    for (auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator();
         it.increment(ec)) {
        std::string ext = utf8Of(it->path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        if (ext != ".wav" && ext != ".ogg") continue;
        std::string rel = utf8Of(std::filesystem::relative(it->path(), root, ec));
        std::replace(rel.begin(), rel.end(), '\\', '/');
        m_clipFiles.push_back(rel);
    }
    std::sort(m_clipFiles.begin(), m_clipFiles.end());
}

bool App::load(bool say) {
    m_messages.clear();
    m_externalChange = false;
    const Shown shown = shownNow();
    std::error_code ec;
    const std::filesystem::path path = pathOf(eventsPath());
    if (!std::filesystem::exists(path, ec)) {
        m_file = {};
        m_savedText = writeEvents(m_file);
        m_fileTime = {};
        notify(tr("No assets/sounds.events yet: add events and save to create it"));
    } else {
        loadEventFile(eventsPath(), m_file, &m_messages);
        m_savedText = writeEvents(m_file);
        m_fileTime = std::filesystem::last_write_time(path, ec);
        if (say) notify(trf("Loaded assets/sounds.events: %d event(s)", static_cast<int>(m_file.events.size())));
    }
    m_lastSnapshot = m_savedText;
    m_lastEvents = m_savedEvents = m_file.events;
    m_manyEdit.reset();
    m_livePreview.saved();
    m_renaming = -1;
    m_presetEdit.reset();
    showAgain(shown);
    if (m_selected < 0 && !m_file.events.empty()) m_selected = 0;
    if (m_musicSelected < 0 && !m_file.music.empty()) m_musicSelected = 0;
    applyToMixer();
    return true;
}

bool App::save() {
    if (m_project.empty()) return false;
    if (!saveEventFile(eventsPath(), m_file)) {
        notify(trf("Cannot write %s", eventsPath().c_str()), true);
        return false;
    }
    std::error_code ec;
    m_savedText = writeEvents(m_file);
    m_fileTime = std::filesystem::last_write_time(pathOf(eventsPath()), ec);
    m_externalChange = false;
    m_savedEvents = m_file.events;
    notify(m_compare && m_compare->showA ? trf("Saved assets/sounds.events, with version B of %s", m_compare->event.c_str()) : std::string(tr("Saved assets/sounds.events")));
    m_livePreview.saved();
    reloadInGames(); // running games/editors also reread by file time, but are notified so changes are heard right away
    m_livePreview.reloaded(); // mute and solo are still wanted there
    return true;
}

// MealKit 0.5's assets/sounds.table ("row <name>" + the same keys) → events
void App::importTable() {
    std::string text;
    if (!readFile(pathOf(m_project) / "assets" / kOldTable, text)) return;
    std::string converted;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("@format", 0) == 0 || line.rfind("#", 0) == 0) continue;
        if (line.rfind("row ", 0) == 0) line = "event " + line.substr(4);
        converted += line + "\n";
    }
    EventFile imported;
    m_messages.clear();
    parseEvents(converted, imported, &m_messages);
    m_file.events = imported.events;
    selectEvent(m_file.events.empty() ? -1 : 0);
    notify(trf("Imported %d event(s) from assets/sounds.table: save to write sounds.events", static_cast<int>(m_file.events.size())));
}

void App::checkExternalChange() {
    if (m_project.empty() || m_time < m_fileCheck) return;
    m_fileCheck = m_time + 0.5;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(pathOf(eventsPath()), ec);
    if (ec || t == m_fileTime) return;
    if (writeEvents(m_file) == m_savedText) load(true); // if nothing was edited, just reread
    else m_externalChange = true;
}

// The file as it is heard here and in a previewing game
std::string App::heardText() {
    const EventDef* other = m_trial ? &*m_trial : m_compare && m_compare->showA ? &m_compare->a : nullptr;
    if (!other) return writeEvents(m_file);
    const std::string name = m_trial ? m_trial->name : m_compare->event;
    const auto at = std::find_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& e) { return e.name == name; });
    if (at == m_file.events.end()) return writeEvents(m_file);
    const EventDef mine = std::exchange(*at, *other);
    at->name = name;
    std::string text = writeEvents(m_file);
    *at = mine;
    return text;
}

void App::applyToMixer() {
    const std::string text = heardText();
    const std::string rows = rowKey();
    if (!m_audio || (text == m_appliedText && rows == m_appliedRows) || (m_holdApply && !m_appliedText.empty())) return;
    m_appliedRows = rows;
    m_appliedText = text;
    EventFile resolved = m_file;
    if (m_trial || (m_compare && m_compare->showA)) {
        resolved = {};
        parseEvents(text, resolved);
    }
    resolveClips(resolved, [this](const std::string& name) { return resolveClip(name); });
    for (const EventDef& e : resolved.events) m_mixer.loadBank(e.bank); // here every event is heard as if its bank were loaded
    m_mixer.setBuses(resolved.buses);
    addRowEvents(resolved.events);
    m_mixer.setEvents(resolved.events);
    m_mixer.setSnapshots(resolved.snapshots);
    m_mixer.setMusic(resolved.music);
}

void App::snapshot() {
    if (ImGui::IsAnyItemActive()) return; // only once while dragging (on release)
    const std::string text = writeEvents(m_file);
    if (text == m_lastSnapshot) return;
    m_history.push(m_lastSnapshot);
    keepVersions(m_lastSnapshot, text);
    m_lastSnapshot = text;
    m_lastEvents = m_file.events;
}

App::Shown App::shownNow() const { return {nameOf(m_file.events, m_selected), nameOf(m_file.music, m_musicSelected), nameOf(m_file.presets, m_presetSelected), m_file.presets.size()}; }

// The lists were read again, and an index may mean another one now
void App::showAgain(const Shown& was) {
    const int before = m_selected;
    m_selected = carrySelection(m_file.events, was.event, before, m_also);
    const bool same = !was.event.empty() && nameOf(m_file.events, m_selected) == was.event;
    for (int* about : {&m_previewFor, &m_soundFor}) *about = same && *about == before ? m_selected : -1;
    m_musicSelected = carryIndex(m_file.music, was.music, m_musicSelected);
    const int preset = indexOf(m_file.presets, was.preset);
    m_presetSelected = preset >= 0 ? preset : m_file.presets.size() == was.presets ? m_presetSelected : -1; // renamed, or gone: the event is shown
}

void App::undo(bool redo) {
    const std::string now = m_lastSnapshot;
    if (!m_history.step(!redo, m_lastSnapshot)) return;
    Shown shown = shownNow();
    for (const Renamed& r : m_versions.step(now, m_lastSnapshot)) {
        followRename(r.from, r.to);
        if (shown.event == r.from) shown.event = r.to;
    }
    parseEvents(m_lastSnapshot, m_file);
    m_lastEvents = m_file.events;
    showAgain(shown);
    m_manyEdit.reset();
    m_presetEdit.reset();
    m_renaming = m_musicRenaming = m_snapRenaming = -1;
}

// ---------------------------------------------------------------- Every frame

bool App::iconButton(const char* glyph, const char* name, bool small, const char* about, bool active) {
    const bool clicked = mkkit::iconButton(glyph, name, {.iconFont = iconFont, .small = small, .detail = about, .active = active});
    // Every icon action has a second way in: a right-click item with its name (TOOL_DESIGN section 1)
    bool picked = false;
    if (ImGui::BeginPopupContextItem()) {
        picked = ImGui::MenuItem(iconFont ? (std::string(glyph) + "  " + name).c_str() : name);
        ImGui::EndPopup();
    }
    return clicked || picked;
}

void App::frame(double dt) {
    m_time += dt;
    {
        std::string pending, exportTo;
        {
            std::lock_guard<std::mutex> lock(m_pendingMutex);
            pending.swap(m_pendingProject);
            exportTo.swap(m_pendingExport);
            for (const std::string& text : m_audioLog) notify(trf("Audio: %s", text.c_str()), true);
            m_audioLog.clear();
        }
        if (!pending.empty()) requestProject(pending);
        if (!exportTo.empty()) exportWav(exportTo);
    }
    if (m_audio) {
        updatePlaces();
        updateBoard();
        m_mixer.update(dt);
        updateDecks();
    }
    checkExternalChange();
    updateWaves();
    updateMeasures();
    updateProblems();
    refreshLive(false);
    m_holdApply = false;
    if (m_trial && (m_trialSeam ? !m_sound.active || m_sound.kind != DeckKind::Event : !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup))) {
        m_trial.reset(); // it ended, or its list is closed
        m_trialSeam = false;
    }
    updateFines();
    if (!m_project.empty()) watchClips();
    updateDrops();
    sampleProfile();
    if (languageOverride.empty()) mkkit::followLanguage(); // MealKit Manager or another Mk tool changed the suite language

    m_shell.frame([this](const char* query, const mkkit::Palette::Add& add) { paletteItems(query, add); });

    drawMenu();
    if (!m_project.empty()) drawStatusBar(); // before the dock space: it takes its height off the work area
    const ImGuiID dock = m_shell.dock.overViewport(0, ImGuiDockNodeFlags_PassthruCentralNode);
    if (m_project.empty()) {
        drawStart();
    } else {
        if (!m_layoutDone || m_resetLayout) layoutDocks(dock);
        drawEventList();
        drawEventEditor();
        drawTimeline();
        drawBuses();
        drawMusic();
        drawMix();
        drawTopView();
        drawSoundboard();
        keepBoards();
        m_spectrumShown = false;
        drawLoudness();
        if (const std::string of = m_spectrumShown ? m_spectrumBus : std::string(); m_audio && of != m_spectrumOf) m_mixer.setSpectrum(m_spectrumOf = of);
        drawProfiler();
        drawProblems();
        drawLive();
        drawPreview(); // last: a new window takes the focus, and in the strip at the bottom that would bring its tab to the front
        if ((m_line.drag == LineDrag::From || m_line.drag == LineDrag::To) && m_sound.active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_holdApply = true;
        settlePreset();
        settleMany();
        applyAudition();
        applyToMixer();
        snapshot();
        updateLivePreview();
    }
    drawUnsavedDialog();
    drawDropDialog();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float gap = 12.0f * ImGui::GetStyle().FontScaleDpi;
    std::erase_if(m_unreadable, [](auto& n) { return n.second.empty(); }); // closed
    std::function<void()> unreadable;
    if (!m_unreadable.empty())
        unreadable = [this] {
            int shown = 0;
            for (auto& [clip, notice] : m_unreadable) {
                if (++shown > 5) break;
                ImGui::PushID(clip.c_str());
                notice.drawStrip(iconFont);
                ImGui::PopID();
            }
        };
    m_notices.drawToast(ImVec2(vp->WorkPos.x + vp->WorkSize.x - gap, vp->WorkPos.y + vp->WorkSize.y - gap), iconFont, unreadable);
}

void App::layoutDocks(unsigned dockspace) {
    m_layoutDone = true;
    // imgui.ini keeps the user's layout. Its settings entry kLayoutMark says it was made from this one; an older one is laid out again, once
    const ImGuiID mark = ImHashStr(kLayoutMark);
    // Panels that came later and are closed until asked for. A layout from before them doesn't know that
    const ImGuiID known = ImHashStr(kClosedMark);
    if (!ImGui::FindWindowSettingsByID(known))
        for (const char* name : kClosedPanels) m_shell.dock.close(name);
    if (!ImGui::FindWindowSettingsByID(known)) {
        ImGui::CreateNewWindowSettings(kClosedMark);
        ImGui::MarkIniSettingsDirty();
    }
    if (!std::exchange(m_resetLayout, false) && ImGui::DockBuilderGetNode(dockspace) && ImGui::DockBuilderGetNode(dockspace)->IsSplitNode() &&
        ImGui::FindWindowSettingsByID(mark))
        return;
    if (!ImGui::FindWindowSettingsByID(mark)) {
        ImGui::CreateNewWindowSettings(kLayoutMark);
        ImGui::MarkIniSettingsDirty();
    }
    m_shell.dock.reset(); // a maximized panel goes back into the new layout
    m_shell.dock.openAll();
    for (const char* name : kClosedPanels) m_shell.dock.close(name);
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    // Pick and hear on the left, edit in the middle, watch the mix below it
    ImGuiID left = 0, center = 0, leftBottom = 0, bottom = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.25f, &left, &center);
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.42f, &leftBottom, &left);
    ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.32f, &bottom, &center);
    ImGui::DockBuilderDockWindow("###Events", left);
    ImGui::DockBuilderDockWindow("###Preview", leftBottom);
    for (const char* name : {"###Event", "###Music", "###Mix", "###Top view"}) ImGui::DockBuilderDockWindow(name, center);
    for (const char* name : {"###Buses", "###Timeline", "###Soundboard", "###Loudness", "###Profiler", "###Problems", "###Live"}) ImGui::DockBuilderDockWindow(name, bottom);
    // The first tab in front, not the last one docked
    if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(center)) node->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr("###Event"));
    if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(bottom)) node->SelectedTabId = ImHashStr("#TAB", 0, ImHashStr("###Buses"));
    ImGui::DockBuilderFinish(dockspace);
    m_shell.dock.show("Event"); // else the window drawn last takes the focus, and its tab the front
}

void App::buildCommands(const std::string& userDir) {
    const auto project = [this] { return !m_project.empty(); };
    const auto event = [this] { return eventSelected(); };
    const auto eventShown = [this] { return eventSelected() && !presetShown(); }; // a preset in the editor: the event is only what the preview plays
    const auto window = [this, project](const char* name) {
        return mkkit::Command{.name = name, .enabled = project, .run = [this, name] { m_shell.dock.show(name); }, .section = trn("View")};
    };
    // Not while a menu or a list is open: Esc closes that, Space picks in it
    const auto noPopup = [] { return !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup); };
    const auto playable = [this] { return m_audio && (eventSelected() || m_sound.active || (m_musicFocused && m_musicSelected >= 0)); };
    using namespace mkkit::keys;
    m_shell.setup(&tr, userDir, iconFont, {
        {.name = trn("Open Project Folder..."), .chord = kOpen, .run = [this] { openProjectDialog(); }, .section = trn("File")},
        {.name = trn("Save"), .chord = kSave, .enabled = project, .run = [this] { save(); }, .section = trn("File"), .flags = mkkit::kWhileTyping},
        {.name = trn("Reload from Disk"), .enabled = project, .run = [this] { load(true); }, .section = trn("File")},
        {.name = trn("Import assets/sounds.table"),
         .enabled = [this] {
             std::error_code ec;
             return !m_project.empty() && std::filesystem::exists(pathOf(m_project) / "assets" / kOldTable, ec);
         },
         .run = [this] { importTable(); }, .section = trn("File")},
        {.name = trn("Export Event to WAV..."), .enabled = event, .run = [this] { exportDialog(); }, .section = trn("File")},
        {.name = trn("Quit"), .run = [this] { requestQuit(); }, .section = trn("File")},
        {.name = trn("Undo"), .chord = kUndo, .enabled = [this] { return m_history.canStep(true); }, .run = [this] { undo(false); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("Redo"), .chord = kRedo, .chord2 = kRedoAlt, .enabled = [this] { return m_history.canStep(false); }, .run = [this] { undo(true); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("New event"), .chord = kNew, .enabled = project, .run = [this] { newEvent(); }, .section = trn("Edit")},
        {.name = trn("Duplicate event"), .chord = kDuplicate, .enabled = eventShown, .run = [this] { duplicateEvent(); }, .section = trn("Edit")},
        {.name = trn("Delete event"), .chord = kDelete, .enabled = eventShown, .run = [this] { deleteEvent(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Select all events"), .chord = ImGuiMod_Ctrl | ImGuiKey_A, .enabled = project, .run = [this] { selectAllEvents(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Switch between A and B"), .chord = ImGuiKey_GraveAccent, .enabled = [this] { return m_compare.has_value(); }, .run = [this] { switchCompare(); },
         .section = trn("Play")},
        {.name = trn("Hear everything again"), .enabled = [this] { return !m_audition.empty(); }, .run = [this] { m_audition = {}; }, .section = trn("Play")},
        {.name = trn("Rescan Clips"), .enabled = project, .run = [this] { scanClips(); }, .section = trn("Edit")},
        {.name = trn("Search"), .chord = kFind, .enabled = project,
         .run = [this] {
             m_shell.dock.show("Events");
             m_focusFilter = true;
         },
         .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Play or pause"), .chord = ImGuiKey_Space, .enabled = playable, .run = [this] { togglePlay(); }, .section = trn("Play"), .keysApply = noPopup},
        {.name = trn("Play from the start"), .chord = ImGuiKey_F5, .enabled = playable, .run = [this] { playFromStart(); }, .section = trn("Play")},
        {.name = trn("Stop"), .chord = ImGuiKey_Escape, .enabled = project, .run = [this] { stopAll(); }, .section = trn("Play"), .keysApply = noPopup},
        {.name = trn("Loop the preview"), .chord = ImGuiKey_L, .enabled = project, .run = [this] { setLoop(!m_loop); }, .section = trn("Play")},
        {.name = trn("Say as a line"), .enabled = event, .run = [this] { sayLine(); }, .section = trn("Play")},
        {.name = trn("Play in game"), .enabled = [this] { return eventSelected() && !m_live.empty(); }, .run = [this] { playInGame(false); }, .section = trn("Play")},
        {.name = trn("Measure loudness"), .enabled = [this] { return !m_project.empty() && m_measureQueue.empty(); },
         .run = [this] {
             m_shell.dock.show("Loudness");
             measureAll();
         },
         .section = trn("View")},
        {.name = trn("Check for problems"), .enabled = project,
         .run = [this] {
             m_shell.dock.show("Problems");
             checkProblems();
         },
         .section = trn("View")},
        window(trn("Events")),
        window(trn("Event")),
        window(trn("Preview")),
        window(trn("Timeline")),
        window(trn("Buses")),
        window(trn("Music")),
        window(trn("Mix")),
        window(trn("Soundboard")),
        window(trn("Top view")),
        window(trn("Loudness")),
        window(trn("Profiler")),
        window(trn("Problems")),
        window(trn("Live")),
        {.name = trn("Reset layout"), .enabled = project, .run = [this] { m_resetLayout = true; }, .section = trn("View")},
    });
}

bool App::eventSelected() const { return !m_project.empty() && m_selected >= 0 && m_selected < static_cast<int>(m_file.events.size()); }

void App::paletteItems(const char* query, const mkkit::Palette::Add& add) {
    for (int i = 0; i < static_cast<int>(m_file.events.size()); ++i) {
        const std::string& name = m_file.events[static_cast<size_t>(i)].name;
        add(name, tr("Event"),
            [this, i] {
                selectEvent(i);
                m_shell.dock.show("Event");
            },
            mkkit::fuzzyScore(name, query));
    }
    for (int i = 0; i < static_cast<int>(m_file.presets.size()); ++i) {
        const std::string& name = m_file.presets[static_cast<size_t>(i)].name;
        add(name, tr("Preset"),
            [this, i] {
                selectPreset(i);
                m_shell.dock.show("Event");
            },
            mkkit::fuzzyScore(name, query));
    }
}

void App::openProjectDialog() {
    SDL_ShowOpenFolderDialog(
        [](void* user, const char* const* list, int) {
            if (list && list[0]) static_cast<App*>(user)->setPendingProject(list[0]);
        },
        this, static_cast<SDL_Window*>(window), m_project.empty() ? nullptr : m_project.c_str(), false);
}

void App::newEvent() {
    EventDef e;
    int n = 1;
    do e.name = "event" + std::to_string(n++);
    while (std::any_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == e.name; }));
    m_file.events.push_back(e);
    selectEvent(static_cast<int>(m_file.events.size()) - 1);
}

void App::duplicateEvent() {
    const std::vector<int> picked = pickedEvents();
    std::vector<std::string> copies;
    for (size_t k = picked.size(); k-- > 0;) { // from the back: the places in front stay
        EventDef e = m_file.events[static_cast<size_t>(picked[k])];
        const std::string name = e.name + "_copy"; // a second copy needs another name: the reader skips an event whose name is taken
        e.name = name;
        for (int n = 2; std::any_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == e.name; }); ++n) e.name = name + std::to_string(n);
        copies.push_back(e.name);
        m_file.events.insert(m_file.events.begin() + picked[k] + 1, std::move(e));
    }
    if (copies.empty()) return;
    select(copies.back());
    copies.pop_back();
    m_also = std::move(copies);
}

void App::deleteEvent() {
    const std::vector<int> picked = pickedEvents();
    if (picked.empty()) return;
    for (size_t k = picked.size(); k-- > 0;) m_file.events.erase(m_file.events.begin() + picked[k]);
    selectEvent(std::min(picked.front(), static_cast<int>(m_file.events.size()) - 1));
}

void App::drawMenu() {
    if (!ImGui::BeginMainMenuBar()) return;
    mkkit::Commands& c = m_shell.commands;
    if (ImGui::BeginMenu(tr("File"))) {
        c.menuItem("Open Project Folder...");
        c.menuItem("Save");
        c.menuItem("Reload from Disk");
        c.menuItem("Import assets/sounds.table");
        c.menuItem("Export Event to WAV...");
        ImGui::Separator();
        c.menuItem("Quit");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Edit"), !m_project.empty())) {
        c.menuItem("Undo");
        c.menuItem("Redo");
        ImGui::Separator();
        c.menuItem("New event");
        c.menuItem("Duplicate event");
        c.menuItem("Delete event");
        c.menuItem("Select all events");
        ImGui::Separator();
        c.menuItem("Rescan Clips");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Play"), !m_project.empty())) {
        c.menuItem("Play or pause");
        c.menuItem("Play from the start");
        c.menuItem("Stop");
        c.menuItem("Loop the preview", m_loop);
        c.menuItem("Hear everything again");
        ImGui::Separator();
        c.menuItem("Say as a line");
        c.menuItem("Play in game");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        m_shell.panelItems({"Events", "Event", "Preview", "Timeline", "Buses", "Music", "Mix", "Soundboard", "Top view", "Loudness", "Profiler", "Problems", "Live"});
        ImGui::Separator();
        c.menuItem("Maximize Panel", m_shell.dock.maximized());
        c.menuItem("Reset layout");
        ImGui::EndMenu();
    }
    if (!m_project.empty()) takePick(m_picker.menu(m_info, ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x));
    drawLanguageButton();
    ImGui::EndMainMenuBar();
}

void App::drawLanguageButton() {
    const mkkit::LanguagePick pick = mkkit::languageButton(iconFont, tr("Language"));
    if (pick == mkkit::LanguagePick::None) return;
    languageOverride.clear();
    if (pick == mkkit::LanguagePick::NotSaved) {
        notify(trf("Cannot save the language to %s", mkcontract::userPath(mkcontract::kEditorSettings).c_str()), true);
    }
}

std::string App::panelTitle(const char* glyph, const char* name) const {
    return mkkit::panelTitle(iconFont ? glyph : nullptr, tr(name), name);
}

void App::drawStart() {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    if (ImGui::Begin("##startscreen", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                                    ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus))
        takePick(m_picker.startScreen("MkAudio", tr("Make a game's sound events and hear them the way the game plays them. Open a project to start.")));
    ImGui::End();
}

void App::drawStatusBar() {
    const int total = static_cast<int>(m_file.events.size());
    const int bad = static_cast<int>(std::count_if(m_file.events.begin(), m_file.events.end(), [this](const EventDef& e) { return broken(e); }));
    mkkit::StatusItem problems = mkkit::problemsStatus(bad, [this, total] { // the next event the game can't play
        for (int i = 1; i <= total; ++i) {
            const int at = (m_selected + i + total) % total;
            if (!broken(m_file.events[static_cast<size_t>(at)])) continue;
            selectEvent(at);
            m_shell.dock.show("Event");
            return;
        }
    });
    problems.tooltip = tr("Events with no clip or a missing clip file. Click for the next one.");
    mkkit::StatusItem live;
    if (!m_live.empty())
        live = {.text = trf("%d connected", static_cast<int>(m_live.size())), .tooltip = tr("Running games and editors of this project"),
                .click = [this] { m_shell.dock.show("Live"); }};
    mkkit::StatusItem audition;
    if (const Audition a = auditionNow(); !a.empty())
        audition = {.text = trf("%d muted, %d solo", static_cast<int>(a.muteEvents.size() + a.muteBuses.size()), static_cast<int>(a.soloEvents.size() + a.soloBuses.size())),
                    .tooltip = tr("Only here while listening, it isn't saved. Click: hear everything again"), .click = [this] { m_audition = {}; }};
    mkkit::statusBar({mkkit::unsavedStatus(dirty() ? 1 : 0, [this] { save(); }), std::move(problems), {.text = std::string("assets/") + kEventsFile}, std::move(audition)},
                     {std::move(live), {.text = trf("%d event(s)", total)}});
}

// ---------------------------------------------------------------- Event editing

void App::drawEventEditor() {
    bool* open = m_shell.dock.panel("Event"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconInspector, "Event").c_str(), open);
    if (!eventSelected() && !presetShown()) {
        if (m_messages.empty()) {
            if (!m_file.events.empty()) mkkit::emptyState(tr("Select or add an event."));
        } else {
            form::section(tr("While reading sounds.events"));
            for (const ParseMessage& m : m_messages) ImGui::TextDisabled(tr("line %u: %s%s"), m.line, m.error ? tr("error: ") : "", m.text.c_str());
        }
        ImGui::End();
        return;
    }

    // Every row below is "name | control" (mkkit/Form.h). A wide panel puts the settings of the sound beside its clips
    const float d = form::dpi();
    const bool wide = ImGui::GetContentRegionAvail().x >= 720.0f * d;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(wide ? 12.0f * d : 0.0f, 0.0f));
    const bool table = ImGui::BeginTable("##columns", wide ? 2 : 1, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX);
    ImGui::PopStyleVar();
    if (table) {
        const auto draw = [&](EventDef& e) {
            ImGui::TableNextColumn();
            drawEventSound(e);
            if (wide) ImGui::TableNextColumn();
            drawEventRules(e);
        };
        if (presetShown()) {
            editPreset(draw);
        } else if (!m_also.empty()) {
            m_base = baseOf(m_file.events[static_cast<size_t>(m_selected)], false);
            editMany(draw);
        } else if (showsA()) { // to look at; the edits are in B
            EventDef a = m_compare->a;
            a.name = m_compare->event;
            m_base = baseOf(a, false);
            draw(a);
        } else {
            EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
            m_base = baseOf(e, false);
            draw(e);
        }
        ImGui::EndTable();
    }
    m_base = nullptr;
    if (const auto after = std::exchange(m_after, nullptr)) after();

    if (!m_messages.empty()) {
        form::section(tr("While reading sounds.events"));
        for (const ParseMessage& m : m_messages) ImGui::TextDisabled(tr("line %u: %s%s"), m.line, m.error ? tr("error: ") : "", m.text.c_str());
    }
    ImGui::End();
}

// What it plays: name, clips, volume and pitch, bus
void App::drawEventSound(EventDef& e) {
    const bool preset = presetShown(); // e is a copy then (editPreset)
    if (const int shown = preset ? -2 - m_presetSelected : m_selected; m_renaming != shown) {
        std::snprintf(m_rename, sizeof(m_rename), "%s", e.name.c_str());
        m_renaming = shown;
    }
    const bool many = !m_others.empty();
    const float nameWidth = form::label(tr("Name"), preset ? tr("Events made from it follow a new name") : trf("game code: play(\"%s\")", e.name.c_str()).c_str());
    if (many) {
        std::string names = e.name;
        for (const EventDef* o : m_others) names += "\n" + o->name;
        ImGui::AlignTextToFramePadding();
        form::fitText(trf("%d events: changes go to all", static_cast<int>(m_others.size()) + 1).c_str(), ImGui::GetContentRegionAvail().x);
        ImGui::SetItemTooltip("%s", names.c_str());
    }
    if (!preset && !many) ImGui::SetNextItemWidth(nameWidth - (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x) * 2.0f);
    ImGui::BeginDisabled(!preset && showsA());
    if (many) {
    } else if (ImGui::InputText("##name", m_rename, sizeof(m_rename), ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
        const std::string name = m_rename;
        const std::vector<EventDef>& all = preset ? m_file.presets : m_file.events;
        const bool taken = name != e.name && std::any_of(all.begin(), all.end(), [&](const EventDef& o) { return o.name == name; });
        if (validName(name) && !taken) {
            if (!preset) eventRenamed(e.name, name);
            e.name = name;
        } else {
            notify(taken ? trf("Name already used: %s", name.c_str()) : std::string(tr("Names use letters, digits, _ - . only")), true);
            std::snprintf(m_rename, sizeof(m_rename), "%s", e.name.c_str());
        }
    }

    ImGui::EndDisabled();
    if (!preset && !many) {
        drawVersionButtons(e);
        drawCompareBar();
    }
    ImGui::BeginDisabled(!preset && showsA());

    drawPresetRow(e, preset);

    if (many) {
        form::section(tr("Clips"));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", tr("Select one event to change what it plays."));
        ImGui::PopTextWrapPos();
    } else {
        drawClips(e);
    }

    // ---- Volume/pitch: the value, then its +/- random beside it
    form::section(tr("Sound"));
    const auto valueAndRandom = [&](const char* name, const char* id, float EventDef::*field, float lo, float hi, ImGuiSliderFlags flags, const char* randomId,
                                    float EventDef::*randomField) {
        const float width = setting(e, name, nullptr, field, randomField);
        float *value = &(e.*field), *random = &(e.*randomField);
        const float randomWidth = std::min(110.0f * form::dpi(), width * 0.38f);
        ImGui::SetNextItemWidth(width - randomWidth - ImGui::GetStyle().ItemSpacing.x);
        form::slider(id, value, lo, hi, "%.2f", flags);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(randomWidth);
        ImGui::DragFloat(randomId, random, 0.005f, 0.0f, 0.5f, "\xC2\xB1 %.2f"); // U+00B1 plus-minus
        ImGui::SetItemTooltip("%s", tr("+/- random"));
    };
    valueAndRandom(tr("Volume"), "##volume", &EventDef::volume, 0.0f, 2.0f, 0, "##v", &EventDef::volumeRandom);
    valueAndRandom(tr("Pitch"), "##pitch", &EventDef::pitch, 0.25f, 4.0f, ImGuiSliderFlags_Logarithmic, "##p", &EventDef::pitchRandom);
    setting(e, tr("Bus"), nullptr, &EventDef::bus);
    if (ImGui::BeginCombo("##bus", e.bus.c_str())) {
        for (const std::string& b : eventBuses())
            if (ImGui::Selectable(b.c_str(), e.bus == b)) e.bus = b;
        ImGui::EndCombo();
    }
    if (!knownBus(m_file, e.bus)) {
        form::label("");
        ImGui::TextColored(mkkit::warning(), "%s", tr("not defined (made under master)"));
    }
    setting(e, tr("Loop"), nullptr, &EventDef::loop);
    if (iconButton(kIconLoop, tr("Loop"), false, tr("Plays again from the start until the game stops it"), e.loop)) e.loop = !e.loop;
    ImGui::EndDisabled();
}

// When and how it plays. Sections most events leave alone are closed, and say what is set in them
void App::drawEventRules(EventDef& e) {
    ImGui::BeginDisabled(!presetShown() && showsA());
    std::string summary;
    const auto part = [&](const std::string& text) { summary += (summary.empty() ? "" : ", ") + text; };

    // A section is bold like the values in it
    const auto fold = [&](const char* title, const char* about, bool own, bool open = false) {
        const OwnFont font(own);
        return form::foldSection(title, about, open);
    };
    const auto check = [&](const char* text, bool EventDef::*field) {
        {
            const OwnFont font(own(e, field));
            checkbox(text, &(e.*field));
        }
        settingMenu(e, text, field);
        if (const std::string others = mixed(e, field); !others.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("(mixed)"));
            ImGui::SetItemTooltip("%s", others.c_str());
        }
    };

    // ---- 3D
    if (fold("3D", e.spatial ? trf("%.0f to %.0f m", static_cast<double>(e.minDistance), static_cast<double>(e.maxDistance)).c_str() : tr("off"),
             own(e, &EventDef::spatial, &EventDef::minDistance, &EventDef::maxDistance, &EventDef::falloff, &EventDef::doppler, &EventDef::occlusionVolume,
                 &EventDef::occlusionLowpass, &EventDef::scatterMin, &EventDef::scatterMax, &EventDef::scatterHeight),
             true)) {
        form::label("");
        check(tr("Positioned in the world"), &EventDef::spatial);
        if (e.spatial) {
            setting(e, tr("Distance (full, silent)"), nullptr, &EventDef::minDistance, &EventDef::maxDistance);
            ImGui::DragFloatRange2("##distance", &e.minDistance, &e.maxDistance, 0.1f, 0.0f, 1000.0f, "%.1f m", "%.1f m");
            setting(e, tr("Falloff"), nullptr, &EventDef::falloff);
            int falloff = static_cast<int>(e.falloff);
            const char* falloffs[] = {tr("even"), tr("natural"), tr("steep")};
            if (ImGui::Combo("##falloff", &falloff, falloffs, 3)) e.falloff = static_cast<Falloff>(falloff);
            ImGui::SetItemTooltip("%s", e.falloff == Falloff::Linear    ? tr("quieter by the same amount every meter")
                                        : e.falloff == Falloff::Inverse ? tr("like in the open air: fast near the sound, then a long quiet tail")
                                                                        : tr("faster than even at first, and a soft end"));
            attenuationPlot(e.falloff, e.minDistance, e.maxDistance, m_distance);
            setting(e, tr("Doppler"), tr("The pitch rises as the sound and the listener come closer and falls as they part (1 = real)"), &EventDef::doppler);
            form::slider("##doppler", &e.doppler, 0.0f, 4.0f, e.doppler > 0.0f ? "%.2f" : tr("off"));
            const float width = setting(e, tr("Behind a wall"), tr("The game checks a line from the listener to the sound; fully blocked uses these values."),
                                        &EventDef::occlusionVolume, &EventDef::occlusionLowpass);
            const float half = (width - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            ImGui::SetNextItemWidth(half);
            form::slider("##occlusionVolume", &e.occlusionVolume, 0.0f, 1.0f, "%.2f");
            ImGui::SetItemTooltip("%s", tr("Behind a wall: volume"));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            form::slider("##occlusionLowpass", &e.occlusionLowpass, 0.0f, 20000.0f, e.occlusionLowpass > 0.0f ? tr("%.0f Hz") : tr("off"),
                         ImGuiSliderFlags_Logarithmic);
            ImGui::SetItemTooltip("%s", tr("Behind a wall: low-pass"));
            setting(e, tr("Scatter around"), tr("Each time it plays from a random place around where the game put it, this far away: leaves, birds, creaks. A repeating event moves each time."),
                    &EventDef::scatterMin, &EventDef::scatterMax);
            if (ImGui::DragFloatRange2("##scatter", &e.scatterMin, &e.scatterMax, 0.05f, 0.0f, 1000.0f, "%.1f m", "%.1f m", ImGuiSliderFlags_AlwaysClamp)) {
                dragged(e.scatterMin, 10.0f);
                dragged(e.scatterMax, 10.0f);
            }
            if (e.scatterMax > 0.0f || e.scatterHeight > 0.0f) {
                setting(e, tr("Up and down"), tr("Up to this much higher or lower"), &EventDef::scatterHeight);
                if (ImGui::DragFloat("##scatterHeight", &e.scatterHeight, 0.05f, 0.0f, 1000.0f, "\xC2\xB1 %.1f m", ImGuiSliderFlags_AlwaysClamp)) dragged(e.scatterHeight, 10.0f);
            }
        }
    }

    drawEventParams(e);

    // ---- When it starts, ends and comes again
    summary.clear();
    if (e.chance != 1.0f) part(trf("%.0f%% of the time", static_cast<double>(e.chance) * 100.0));
    if (e.length > 0.0f) part(trf("%.2f s long", static_cast<double>(e.length)));
    if (e.delay > 0.0f || e.delayRandom > 0.0f) part(trf("delay %.2f s", static_cast<double>(e.delay)));
    if (e.fadeIn > 0.0f) part(trf("fade in %.2f s", static_cast<double>(e.fadeIn)));
    if (e.fadeOut > 0.0f) part(trf("fade out %.2f s", static_cast<double>(e.fadeOut)));
    if (!e.loop && e.repeatMax > 0.0f) part(tr("plays again"));
    if (fold(tr("Timing"), summary.empty() ? tr("right away") : summary.c_str(),
             own(e, &EventDef::delay, &EventDef::delayRandom, &EventDef::fadeIn, &EventDef::fadeOut, &EventDef::repeatMin, &EventDef::repeatMax,
                 &EventDef::chance, &EventDef::length, &EventDef::loopStart))) {
        setting(e, tr("Chance"), tr("How often it plays when the game asks for it"), &EventDef::chance);
        float chance = e.chance * 100.0f;
        if (form::slider("##chance", &chance, 0.0f, 100.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp)) e.chance = chance / 100.0f;
        const float width = setting(e, tr("Delay"), nullptr, &EventDef::delay, &EventDef::delayRandom), extra = std::min(110.0f * form::dpi(), width * 0.38f);
        ImGui::SetNextItemWidth(width - extra - ImGui::GetStyle().ItemSpacing.x);
        ImGui::DragFloat("##delay", &e.delay, 0.005f, 0.0f, 30.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(extra);
        ImGui::DragFloat("##delayRandom", &e.delayRandom, 0.005f, 0.0f, 30.0f, "+ %.2f s", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SetItemTooltip("%s", tr("Up to this much later, at random"));
        setting(e, tr("Fade in"), nullptr, &EventDef::fadeIn);
        ImGui::DragFloat("##fadeIn", &e.fadeIn, 0.005f, 0.0f, 30.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        setting(e, tr("Fade out"), tr("When the game stops it"), &EventDef::fadeOut);
        ImGui::DragFloat("##fadeOut", &e.fadeOut, 0.005f, 0.0f, 30.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        if (hasTimeline(e)) {
            setting(e, tr("Length"), tr("Where the timeline ends, or its loop turns. 0: when the last clip ends"), &EventDef::length);
            if (ImGui::DragFloat("##length", &e.length, 0.01f, 0.0f, 3600.0f, e.length > 0.0f ? "%.3f s" : tr("until the last clip ends"), ImGuiSliderFlags_AlwaysClamp)) dragged(e.length, 1.0f);
            if (e.loop) {
                setting(e, tr("Loop from"), tr("Each further round starts here, not at the beginning"), &EventDef::loopStart);
                if (ImGui::DragFloat("##loopStart", &e.loopStart, 0.01f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp)) dragged(e.loopStart, 1.0f);
            }
        }
        if (!e.loop) {
            bool again = e.repeatMin > 0.0f || e.repeatMax > 0.0f;
            form::label("");
            const std::optional<OwnFont> font(std::in_place, own(e, &EventDef::repeatMin, &EventDef::repeatMax));
            if (checkbox(tr("Play again after a pause"), &again)) {
                e.repeatMin = again ? 2.0f : 0.0f;
                e.repeatMax = again ? 6.0f : 0.0f;
            }
            ImGui::SetItemTooltip("%s", tr("For ambience such as birds: after each clip it waits, picks again and plays, until the game stops it"));
            if (again) {
                setting(e, tr("Pause between"), nullptr, &EventDef::repeatMin, &EventDef::repeatMax);
                ImGui::DragFloatRange2("##repeat", &e.repeatMin, &e.repeatMax, 0.05f, 0.0f, 600.0f, "%.1f s", "%.1f s", ImGuiSliderFlags_AlwaysClamp);
                e.repeatMax = std::max(e.repeatMax, 0.05f); // 0, 0 would turn it off while dragging
            }
        }
    }

    // ---- Many at once, and what stays in memory
    summary.clear();
    part(trf("at most %u at once", e.maxInstances));
    if (e.cooldown > 0.0f) part(trf("cooldown %.2f s", static_cast<double>(e.cooldown)));
    if (e.stream) part(tr("streamed"));
    if (!e.bank.empty()) part(trf("bank %s", e.bank.c_str()));
    if (fold(tr("Limits and memory"), summary.c_str(),
             own(e, &EventDef::maxInstances, &EventDef::steal, &EventDef::cooldown, &EventDef::priority, &EventDef::bank, &EventDef::stream))) {
        setting(e, tr("Max at once"), nullptr, &EventDef::maxInstances);
        int maxInstances = static_cast<int>(e.maxInstances);
        if (form::slider("##max", &maxInstances, 1, 32)) e.maxInstances = static_cast<uint32_t>(maxInstances);
        setting(e, tr("When full"), nullptr, &EventDef::steal);
        int steal = static_cast<int>(e.steal);
        const char* steals[] = {tr("stop oldest"), tr("stop quietest"), tr("don't play")};
        if (ImGui::Combo("##steal", &steal, steals, 3)) e.steal = static_cast<Steal>(steal);
        setting(e, tr("Cooldown"), nullptr, &EventDef::cooldown);
        ImGui::DragFloat("##cooldown", &e.cooldown, 0.01f, 0.0f, 60.0f, "%.2f s");
        setting(e, tr("Priority"), nullptr, &EventDef::priority);
        int priority = static_cast<int>(e.priority);
        if (form::slider("##priority", &priority, 0, 100)) e.priority = static_cast<uint32_t>(priority);
        setting(e, tr("Bank"), tr("Clips of a bank are in memory only while the game has it loaded (loadBank), e.g. one per level. Empty: always."), &EventDef::bank);
        char bank[64];
        std::snprintf(bank, sizeof(bank), "%s", e.bank.c_str());
        if (ImGui::InputTextWithHint("##bank", tr("always in memory"), bank, sizeof(bank)) && (!bank[0] || validName(bank))) e.bank = bank;
        form::label("");
        check(tr("Stream from disk (music)"), &EventDef::stream);
    }

    // ---- Subtitles
    if (fold(tr("Subtitle and dialogue"), e.subtitle.empty() ? tr("none") : e.subtitle.c_str(),
             own(e, &EventDef::subtitle, &EventDef::subtitleSeconds, &EventDef::lineWait))) {
        setting(e, tr("String key"), nullptr, &EventDef::subtitle);
        char subtitle[96];
        std::snprintf(subtitle, sizeof(subtitle), "%s", e.subtitle.c_str());
        if (ImGui::InputTextWithHint("##subtitle", tr("e.g. sub.door"), subtitle, sizeof(subtitle))) e.subtitle = subtitle;
        if (!e.subtitle.empty()) {
            setting(e, tr("Shown for"), nullptr, &EventDef::subtitleSeconds);
            ImGui::DragFloat("##shownFor", &e.subtitleSeconds, 0.05f, 0.2f, 30.0f, "%.1f s");
            ImGui::SetItemTooltip("%s", tr("A line played with say() shows it for as long as the line lasts"));
        }
        setting(e, tr("Line waits up to"), tr("With say(\"name\") lines play one after another, the higher priority first. One that waits longer than this is dropped."),
                &EventDef::lineWait);
        ImGui::DragFloat("##lineWait", &e.lineWait, 0.05f, 0.0f, 120.0f, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
    }
    ImGui::EndDisabled();
}

// The project's audio files with a filter; the picked one, or empty. The caller sets the width
std::string App::clipCombo(const char* id, const char* preview) {
    if (!ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge)) return {};
    const std::string picked = clipList();
    ImGui::EndCombo();
    return picked;
}

std::string App::clipList() {
    static char filter[64] = {};
    if (ImGui::IsWindowAppearing()) {
        filter[0] = 0;
        ImGui::SetKeyboardFocusHere();
    }
    std::string picked;
    ImGui::SetNextItemWidth(std::max(ImGui::GetContentRegionAvail().x, 180.0f * form::dpi()));
    ImGui::InputTextWithHint("##filter", tr("Filter"), filter, sizeof(filter));
    int shown = 0;
    for (const std::string& f : m_clipFiles) {
        if (filter[0] && f.find(filter) == std::string::npos) continue;
        if (++shown > 200) { // a menu of thousands would not fit the screen
            ImGui::TextDisabled("%s", tr("More: type a part of the name"));
            break;
        }
        if (ImGui::Selectable(f.c_str())) picked = f;
    }
    if (m_clipFiles.empty()) ImGui::TextDisabled("%s", tr("No .wav or .ogg files under assets/"));
    return picked;
}

namespace {

// Name field that only takes valid, unused names (renaming happens when editing ends)
bool nameField(const char* label, std::string& name, char* buf, size_t size, int& editing, int index, const std::function<bool(const std::string&)>& taken,
               std::string& status, const char* tooltip = nullptr) {
    if (editing != index) {
        std::snprintf(buf, size, "%s", name.c_str());
        editing = index;
    }
    form::label(label, tooltip); // the visible part, before any "##"
    if (!(ImGui::InputText((std::string("##") + label).c_str(), buf, size, ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()))
        return false;
    const std::string next = buf;
    if (next == name) return false;
    if (validName(next) && !taken(next)) {
        name = next;
        return true;
    }
    status = taken(next) ? trf("Name already used: %s", next.c_str()) : std::string(tr("Names use letters, digits, _ - . only"));
    std::snprintf(buf, size, "%s", name.c_str());
    return false;
}

} // namespace

bool busCombo(const char* label, std::string& bus, const EventFile& file, bool allowNone, bool master) {
    bool changed = false;
    if (ImGui::BeginCombo(label, bus.empty() ? tr("(none)") : bus.c_str())) {
        if (allowNone && ImGui::Selectable(tr("(none)"), bus.empty())) {
            bus.clear();
            changed = true;
        }
        for (const char* b : kStandardBuses)
            if ((master || std::string(b) != "master") && ImGui::Selectable(b, bus == b)) {
                bus = b;
                changed = true;
            }
        for (const BusDef& b : file.buses)
            if (!std::any_of(std::begin(kStandardBuses), std::end(kStandardBuses), [&](const char* s) { return b.name == s; }) &&
                ImGui::Selectable(b.name.c_str(), bus == b.name)) {
                bus = b.name;
                changed = true;
            }
        ImGui::EndCombo();
    }
    return changed;
}

// ---------------------------------------------------------------- Buses

void App::drawBuses() {
    bool* open = m_shell.dock.panel("Buses"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconLayers, "Buses").c_str(), open);
    std::vector<BusInfo> live;
    if (m_audio) m_mixer.buses(live);
    auto peakOf = [&](const std::string& name) {
        for (const BusInfo& b : live)
            if (b.name == name) return b.peak;
        return 0.0f;
    };
    int removeAt = -1;
    auto infoOf = [&](const std::string& name) {
        for (const BusInfo& b : live)
            if (b.name == name) return b;
        return BusInfo{};
    };
    // As wide as its cell, clear until hovered; a longer text is cut at the end of the cell
    const auto flatButton = [](const char* text) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
        const bool pressed = ImGui::Button(text, ImVec2(-FLT_MIN, 0.0f));
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return pressed;
    };
    if (ImGui::BeginTable("##buses", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        // Fixed shares: a long list of effects is cut (its tooltip has all of it) instead of squeezing the others
        ImGui::TableSetupColumn(tr("Bus"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
        ImGui::TableSetupColumn(tr("Parent"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
        ImGui::TableSetupColumn(tr("Mix volume"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableSetupColumn(tr("Level"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn(tr("Effects"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
        ImGui::TableHeadersRow();
        auto meter = [&](const std::string& name) {
            const float p = peakOf(name);
            char overlay[16];
            std::snprintf(overlay, sizeof(overlay), "%.2f", p);
            ImGui::ProgressBar(std::min(p, 1.0f), ImVec2(-FLT_MIN, 0), overlay);
        };
        const char* addBus = nullptr;
        for (const char* b : kStandardBuses) {
            if (std::any_of(m_file.buses.begin(), m_file.buses.end(), [&](const BusDef& d) { return d.name == b; })) continue;
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            auditionLetters(b, m_audition.muteBuses, m_audition.soloBuses);
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(b);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled(std::string(b) == "master" ? "-" : "master");
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("1.00");
            ImGui::TableNextColumn();
            meter(b);
            ImGui::TableNextColumn();
            if (flatButton((std::string(tr("none...")) + "##" + b).c_str())) addBus = b;
            ImGui::SetItemTooltip("%s", tr("Lists this bus below, to give it effects, a mix volume or a parent"));
        }
        if (addBus) {
            BusDef b;
            b.name = addBus;
            m_file.buses.push_back(b);
        }
        for (size_t i = 0; i < m_file.buses.size(); ++i) {
            BusDef& b = m_file.buses[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            auditionLetters(b.name, m_audition.muteBuses, m_audition.soloBuses);
            ImGui::SameLine();
            form::fitText(b.name.c_str(), ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
            ImGui::SameLine();
            if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
            ImGui::TableNextColumn();
            if (b.name != "master") {
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::BeginCombo("##parent", b.parent.c_str())) {
                    for (const char* s : kStandardBuses)
                        if (b.name != s && ImGui::Selectable(s, b.parent == s)) b.parent = s;
                    for (const BusDef& o : m_file.buses)
                        if (o.name != b.name && !std::any_of(std::begin(kStandardBuses), std::end(kStandardBuses), [&](const char* s) { return o.name == s; }) &&
                            ImGui::Selectable(o.name.c_str(), b.parent == o.name))
                            b.parent = o.name;
                    ImGui::EndCombo();
                }
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            form::slider("##mix", &b.volume, 0.0f, 1.5f, "%.2f");
            ImGui::TableNextColumn();
            meter(b.name);
            ImGui::TableNextColumn();
            std::string summary;
            const auto part = [&](const std::string& text) { summary += (summary.empty() ? "" : ", ") + text; };
            const BusInfo now = infoOf(b.name);
            if (b.highpass > 0.0f || b.eqLow != 0.0f || b.eqMid != 0.0f || b.eqHigh != 0.0f) part(tr("EQ"));
            if (b.compressor) part(b.sidechain.empty() ? std::string(tr("compressor")) : trf("compressed by %s", b.sidechain.c_str()));
            if (now.compressor && now.compressorGain < 0.98f) summary += mkkit::format(" (%.1f dB)", static_cast<double>(20.0f * std::log10(std::max(now.compressorGain, 1e-4f))));
            if (b.echoTime > 0.0f) part(tr("echo"));
            if (b.reverb) part(tr("reverb"));
            if (!b.duckBy.empty()) part(trf("ducked by %s", b.duckBy.c_str()));
            if (now.duck < 0.999f) summary += trf(" (now %d%%)", static_cast<int>(now.duck * 100.0f + 0.5f));
            if (b.limiter) part(tr("limiter"));
            if (now.limiter && now.limiterGain < 0.999f) summary += mkkit::format(" (%.1f dB)", static_cast<double>(20.0f * std::log10(std::max(now.limiterGain, 1e-4f))));
            if (flatButton(((summary.empty() ? std::string(tr("none...")) : summary + "...") + "###effects").c_str())) ImGui::OpenPopup("fx");
            if (!summary.empty()) ImGui::SetItemTooltip("%s", summary.c_str());
            if (ImGui::BeginPopup("fx")) {
                ImGui::Dummy(ImVec2(320.0f * form::dpi(), 0.0f)); // a popup sizes to its content: room for the two columns
                const auto band = [](const char* name, const char* id, float* db, const char* hzId, float* hz, float lo, float hi) {
                    const float width = form::label(name);
                    ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
                    form::slider(id, db, -18.0f, 18.0f, "%+.1f dB");
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
                    form::slider(hzId, hz, lo, hi, "%.0f Hz", ImGuiSliderFlags_Logarithmic);
                };
                form::label(tr("High-pass"), tr("Cuts everything lower than this: rumble under voices, for example"));
                form::slider("##highpass", &b.highpass, 0.0f, 2000.0f, b.highpass > 0.0f ? tr("%.0f Hz") : tr("off"), ImGuiSliderFlags_Logarithmic);
                band(tr("Lows"), "##eqLow", &b.eqLow, "##eqLowHz", &b.eqLowHz, 40.0f, 800.0f);
                band(tr("Mids"), "##eqMid", &b.eqMid, "##eqMidHz", &b.eqMidHz, 200.0f, 8000.0f);
                band(tr("Highs"), "##eqHigh", &b.eqHigh, "##eqHighHz", &b.eqHighHz, 1500.0f, 16000.0f);
                checkbox(tr("Compressor"), &b.compressor);
                ImGui::SetItemTooltip("%s", tr("Turns the bus down while it is over the threshold, so loud and quiet sounds come closer together"));
                if (b.compressor) {
                    form::label(tr("Listens to"), tr("Another bus here (a sidechain) turns this one down by how loud that one is: smoother than ducking"));
                    busCombo("##sidechain", b.sidechain, m_file, true);
                    if (b.sidechain == b.name) b.sidechain.clear();
                    form::label(tr("Threshold"));
                    form::slider("##compThreshold", &b.compThreshold, -60.0f, 0.0f, "%.1f dB");
                    form::label(tr("Ratio"));
                    form::slider("##compRatio", &b.compRatio, 1.0f, 20.0f, "%.1f : 1", ImGuiSliderFlags_Logarithmic);
                    form::label(tr("Attack"));
                    ImGui::DragFloat("##compAttack", &b.compAttack, 0.001f, 0.0f, 1.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
                    form::label(tr("Release"));
                    ImGui::DragFloat("##compRelease", &b.compRelease, 0.005f, 0.0f, 5.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
                    form::label(tr("Makeup"), tr("Volume added after it"));
                    form::slider("##compMakeup", &b.compMakeup, 0.0f, 24.0f, "%.1f dB");
                }
                bool echo = b.echoTime > 0.0f;
                if (checkbox(tr("Echo"), &echo)) b.echoTime = echo ? 0.3f : 0.0f;
                if (echo) {
                    form::label(tr("Time"));
                    form::slider("##echoTime", &b.echoTime, 0.01f, 2.0f, "%.2f s");
                    form::label(tr("Repeats"), tr("How much of each repeat comes back"));
                    form::slider("##echoFeedback", &b.echoFeedback, 0.0f, 0.95f, "%.2f");
                    form::label(tr("Amount"));
                    form::slider("##echoMix", &b.echoMix, 0.0f, 1.0f, "%.2f");
                }
                checkbox(tr("Reverb (amount from reverb zones)"), &b.reverb);
                form::label(tr("Ducked by"));
                busCombo("##duckBy", b.duckBy, m_file, true);
                if (b.duckBy == b.name) b.duckBy.clear();
                if (!b.duckBy.empty()) {
                    form::label(tr("Down to"));
                    form::slider("##duckVolume", &b.duckVolume, 0.0f, 1.0f, "%.2f");
                    form::label(tr("Attack"));
                    ImGui::DragFloat("##attack", &b.duckAttack, 0.005f, 0.0f, 5.0f, "%.2f s");
                    form::label(tr("Release"));
                    ImGui::DragFloat("##release", &b.duckRelease, 0.005f, 0.0f, 10.0f, "%.2f s");
                }
                checkbox(tr("Limiter"), &b.limiter);
                ImGui::SetItemTooltip("%s", tr("Turns the bus down just before a peak would pass the ceiling, so many sounds at once don't distort. Best on master. Adds 5 ms."));
                if (b.limiter) {
                    form::label(tr("Ceiling"));
                    form::slider("##ceiling", &b.ceiling, -12.0f, 0.0f, "%.1f dB");
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (removeAt >= 0) m_file.buses.erase(m_file.buses.begin() + removeAt);
    static char name[48] = {};
    ImGui::SetNextItemWidth(160.0f * form::dpi());
    ImGui::InputTextWithHint("##newbus", tr("bus name"), name, sizeof(name));
    ImGui::SetItemTooltip("%s", tr("Standard buses can be added by name to change their mix volume or parent."));
    ImGui::SameLine();
    const bool exists = std::any_of(m_file.buses.begin(), m_file.buses.end(), [&](const BusDef& b) { return b.name == name; });
    ImGui::BeginDisabled(!validName(name) || exists);
    if (iconButton(kIconAdd, tr("Add bus"))) {
        BusDef b;
        b.name = name;
        m_file.buses.push_back(b);
        name[0] = 0;
    }
    ImGui::EndDisabled();
    ImGui::End();
}

// ---------------------------------------------------------------- Music

void App::drawMusic() {
    m_musicFocused = false;
    bool* open = m_shell.dock.panel("Music"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    ImGui::Begin(panelTitle(kIconMusic, "Music").c_str(), open);
    m_musicFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    if (iconButton(kIconAdd, tr("New music track"))) {
        MusicDef d;
        int n = 1;
        do d.name = "track" + std::to_string(n++);
        while (std::any_of(m_file.music.begin(), m_file.music.end(), [&](const MusicDef& o) { return o.name == d.name; }));
        m_file.music.push_back(d);
        m_musicSelected = static_cast<int>(m_file.music.size()) - 1;
    }
    ImGui::SameLine();
    const bool has = m_musicSelected >= 0 && m_musicSelected < static_cast<int>(m_file.music.size());
    ImGui::BeginDisabled(!has);
    if (iconButton(kIconRemove, tr("Delete music track"))) {
        m_file.music.erase(m_file.music.begin() + m_musicSelected);
        m_musicSelected = std::min(m_musicSelected, static_cast<int>(m_file.music.size()) - 1);
    }
    ImGui::EndDisabled();
    if (!has) {
        mkkit::emptyState(tr("Add a track. Game code: ctx.audio.playMusic(\"name\")."));
        ImGui::End();
        return;
    }
    // Track list on the left, the selected track on the right; a narrow panel has the list in the button row
    const float dpi = form::dpi();
    m_musicSelected = std::clamp(m_musicSelected, 0, std::max(static_cast<int>(m_file.music.size()) - 1, 0)); // one may have been deleted just now
    if (m_file.music.empty()) {
        ImGui::End();
        return;
    }
    if (ImGui::GetContentRegionAvail().x < 560.0f * dpi) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, 220.0f * dpi));
        if (ImGui::BeginCombo("##pick", m_file.music[static_cast<size_t>(m_musicSelected)].name.c_str())) {
            for (int i = 0; i < static_cast<int>(m_file.music.size()); ++i)
                if (ImGui::Selectable(m_file.music[static_cast<size_t>(i)].name.c_str(), i == m_musicSelected)) m_musicSelected = i;
            ImGui::EndCombo();
        }
    } else {
        ImGui::BeginChild("##tracks", ImVec2(180.0f * dpi, 0), ImGuiChildFlags_ResizeX);
        for (int i = 0; i < static_cast<int>(m_file.music.size()); ++i) {
            const MusicDef& track = m_file.music[static_cast<size_t>(i)];
            ImGui::PushID(i);
            const mkkit::ListRowResult row = mkkit::listRow({.id = "track",
                                                             .name = track.name,
                                                             .detail = trf("%d stem(s), %.0f BPM", static_cast<int>(track.stems.size()), static_cast<double>(track.bpm)),
                                                             .state = {},
                                                             .picture = {},
                                                             .selected = i == m_musicSelected});
            ImGui::PopID();
            if (row.clicked) m_musicSelected = i;
            if (row.opened) playMusic(std::string(track.name), 0.0);
        }
        ImGui::EndChild();
        ImGui::SameLine();
    }
    ImGui::BeginChild("##track");
    MusicDef& d = m_file.music[static_cast<size_t>(m_musicSelected)];
    const bool onDeck = m_music.name == d.name;

    // ---- Transport: the same buttons as the event's, then where it is in the music
    if (m_audio) {
        const Wave* first = d.stems.empty() ? nullptr : wave(d.stems.front().name);
        const Deck deck = onDeck ? m_music : Deck{.kind = DeckKind::Music, .name = d.name, .handle = {}};
        if (transport(deck, !d.stems.empty(), first ? first->seconds : 0.0)) toggleMusic(std::string(d.name));
        const MusicInfo info = m_mixer.music();
        if (onDeck && m_music.active && !m_music.paused && !m_music.waiting) {
            const std::string bar = trf("bar %u  beat %.1f", info.bar + 1, static_cast<double>(info.beat + 1.0f));
            form::sameLineIfFits(ImGui::CalcTextSize(bar.c_str()).x);
            ImGui::TextDisabled("%s", bar.c_str());
        } else if (!onDeck && !info.track.empty()) {
            const std::string other = trf("%s plays; this one takes over at its next beat or bar", info.track.c_str());
            form::sameLineIfFits(ImGui::CalcTextSize(other.c_str()).x);
            form::fitText(other.c_str(), ImGui::GetContentRegionAvail().x, ImGuiCol_TextDisabled);
        }
        if (!d.stemParam.empty()) {
            form::label(d.stemParam.c_str());
            if (form::slider("##stemPreview", &m_stemParam, std::min(d.paramMin, d.paramMax), std::max(d.paramMin, d.paramMax)))
                m_mixer.setGlobalParam(d.stemParam, m_stemParam);
        }
        if (eventSelected()) { // always there: a row that comes with the music would move the waveforms from under the mouse
            const std::string event = m_file.events[static_cast<size_t>(m_selected)].name;
            ImGui::BeginDisabled(!onDeck || !m_music.active || m_music.paused);
            form::label(tr("Stinger"), trf("Plays %s, the event selected in the list, in time with the music", event.c_str()).c_str());
            if (ImGui::Button(tr("next beat"))) m_mixer.stinger(event, Quantize::Beat);
            form::sameLineIfFits(ImGui::CalcTextSize(tr("next bar")).x + ImGui::GetStyle().FramePadding.x * 2.0f);
            if (ImGui::Button(tr("next bar"))) m_mixer.stinger(event, Quantize::Bar);
            ImGui::EndDisabled();
        }
    }

    form::section(tr("Stems (same length, played together)"));
    int removeAt = -1;
    for (size_t i = 0; i < d.stems.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const std::string& stem = d.stems[i].name;
        const bool missing = resolveClip(stem).empty();
        if (clipButton(stem) && m_music.active && !m_music.paused) toggleMusic(std::string(m_music.name)); // alone means without the music
        ImGui::SameLine();
        const std::string text = missing ? trf("%s (missing)", stem.c_str()) : stem + (i == 0 && !d.stemParam.empty() ? tr("  (always on)") : "");
        if (missing) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
        form::fitText(text.c_str(), ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x);
        if (missing) ImGui::PopStyleColor();
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
        if (i == 0) {
            drawMusicEditor(d, onDeck);
        } else if (const Wave* w = wave(stem)) {
            double seconds = 0.0;
            const WavePick pick = waveStrip(w, 28.0f, onDeck && m_music.active && !m_music.waiting ? m_music.at : -1.0, onDeck ? m_music.start : 0.0, seconds);
            // Every move would open the files again: it goes there once, on release
            if (pick == WavePick::Released) {
                if (onDeck && m_music.active) seekDeck(m_music, seconds);
                else playMusic(std::string(d.name), seconds);
            }
            waveMenu([&] { playMusic(std::string(d.name), 0.0); }, false);
        }
        ImGui::PopID();
    }
    if (removeAt >= 0) d.stems.erase(d.stems.begin() + removeAt);
    ImGui::SetNextItemWidth(std::min(ImGui::GetContentRegionAvail().x, form::kValueWidth * dpi));
    if (const std::string file = clipCombo("##addstem", tr("+ Add stem from assets/")); !file.empty()) d.stems.push_back({file, {}});

    const bool wide = ImGui::GetContentRegionAvail().x >= 720.0f * dpi;
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(wide ? 12.0f * dpi : 0.0f, 0.0f));
    const bool table = ImGui::BeginTable("##columns", wide ? 2 : 1, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX);
    ImGui::PopStyleVar();
    if (table) {
        ImGui::TableNextColumn();
        form::section(tr("Track"));
        std::string error;
        if (nameField((std::string(tr("Name")) + "##music").c_str(), d.name, m_musicRename, sizeof(m_musicRename), m_musicRenaming, m_musicSelected,
                      [&](const std::string& n) { return std::any_of(m_file.music.begin(), m_file.music.end(), [&](const MusicDef& o) { return &o != &d && o.name == n; }); },
                      error, trf("game code: playMusic(\"%s\")", d.name.c_str()).c_str()))
            m_music = {}; // the runtime knows it by its old name
        if (!error.empty()) notify(error, true);
        form::label(tr("Volume"));
        form::slider("##musicvolume", &d.volume, 0.0f, 2.0f, "%.2f");
        form::label(tr("Bus"));
        busCombo("##musicbus", d.bus, m_file, false);
        form::label(tr("Loop"));
        if (iconButton(kIconLoop, tr("Loop"), false, tr("Plays again from the start until the game stops it"), d.loop)) d.loop = !d.loop;
        if (d.loop) {
            const float width = form::label(tr("Loop from, to"), tr("What is before the first time plays once (an intro). The second one at 0 is the end of the file."));
            ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
            ImGui::DragFloat("##loopStart", &d.loopStart, 0.01f, 0.0f, 3600.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SameLine();
            ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
            ImGui::DragFloat("##loopEnd", &d.loopEnd, 0.01f, 0.0f, 3600.0f, d.loopEnd > 0.0f ? "%.3f s" : tr("the end"), ImGuiSliderFlags_AlwaysClamp);
        }

        if (wide) ImGui::TableNextColumn();
        form::section(tr("Timing"));
        form::label(tr("BPM"));
        ImGui::DragFloat("##bpm", &d.bpm, 0.5f, 20.0f, 400.0f, "%.1f");
        d.bpm = std::max(d.bpm, 1.0f);
        int beats = static_cast<int>(d.beatsPerBar);
        form::label(tr("Beats per bar"));
        if (form::slider("##beats", &beats, 1, 12)) d.beatsPerBar = static_cast<uint32_t>(beats);
        form::label(tr("Pickup before beat 1"));
        ImGui::DragFloat("##pickup", &d.offset, 0.005f, 0.0f, 10.0f, "%.3f s");
        int transition = static_cast<int>(d.transition);
        const char* transitions[] = {tr("once (right away)"), tr("next beat"), tr("next bar")};
        form::label(tr("Switch to this at"));
        if (ImGui::Combo("##transition", &transition, transitions, 3)) d.transition = static_cast<Quantize>(transition);
        form::label(tr("Crossfade"));
        ImGui::DragFloat("##crossfade", &d.crossfade, 0.005f, 0.0f, 4.0f, "%.2f s");
        if (form::foldSection(tr("Stem parameter"), d.stemParam.empty() ? tr("none") : d.stemParam.c_str(), !d.stemParam.empty())) {
            char param[64];
            std::snprintf(param, sizeof(param), "%s", d.stemParam.c_str());
            form::label(tr("Name"));
            if (ImGui::InputTextWithHint("##stemparam", tr("e.g. tension"), param, sizeof(param))) d.stemParam = param;
            ImGui::SetItemTooltip("%s", tr("No parameter: every stem plays. With one, stems after the first come in one by one as it rises."));
            form::label(tr("Range"));
            ImGui::DragFloatRange2("##stem", &d.paramMin, &d.paramMax, 0.05f);
            form::label(tr("Stem fade"));
            ImGui::DragFloat("##stemfade", &d.stemFade, 0.01f, 0.0f, 10.0f, "%.2f s");
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------- Mix: snapshots, reverb preview

void App::drawMix() {
    bool* open = m_shell.dock.panel("Mix"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    ImGui::Begin(panelTitle(kIconVolume, "Mix").c_str(), open);
    form::section(tr("Snapshots"));
    int removeAt = -1;
    std::vector<SnapshotInfo> live;
    if (m_audio) m_mixer.snapshots(live);
    for (size_t i = 0; i < m_file.snapshots.size(); ++i) {
        SnapshotDef& s = m_file.snapshots[i];
        ImGui::PushID(static_cast<int>(i));
        float weight = 0.0f;
        for (const SnapshotInfo& l : live)
            if (l.name == s.name) weight = l.weight;
        const bool open = ImGui::TreeNodeEx("##snap", ImGuiTreeNodeFlags_DefaultOpen, "%s", s.name.c_str());
        ImGui::SameLine();
        {   // On or off, how far its fade is, and delete at the right end
            const ImGuiStyle& style = ImGui::GetStyle();
            const float bar = 80.0f * form::dpi(), square = ImGui::GetFrameHeight();
            const float check = square + style.ItemInnerSpacing.x + ImGui::CalcTextSize(tr("preview")).x;
            const float room = ImGui::GetContentRegionAvail().x, needed = square + (m_audio ? check + bar + style.ItemSpacing.x * 2.0f : 0.0f);
            const bool showBar = m_audio && room >= needed;
            const float width = needed - (m_audio && !showBar ? bar + style.ItemSpacing.x : 0.0f);
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + std::max(room - width, 0.0f));
            if (m_audio) {
                bool on = m_mixer.snapshot(s.name);
                if (checkbox(tr("preview"), &on)) m_mixer.setSnapshot(s.name, on);
                ImGui::SameLine();
                if (showBar) {
                    ImGui::ProgressBar(weight, ImVec2(bar, 0), "");
                    ImGui::SameLine();
                }
            }
            if (iconButton(kIconRemove, tr("Delete snapshot"))) removeAt = static_cast<int>(i);
        }
        if (open) {
            const int index = static_cast<int>(i);
            std::string error;
            if (nameField((std::string(tr("Name")) + "##snap").c_str(), s.name, m_snapRename, sizeof(m_snapRename), m_snapRenaming, index,
                          [&](const std::string& n) {
                              return std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& o) { return &o != &s && o.name == n; });
                          },
                          error))
                notify(error, true);
            form::label(tr("Fade"));
            ImGui::DragFloat("##fade", &s.fade, 0.01f, 0.0f, 10.0f, "%.2f s");
            int removeBus = -1;
            for (size_t k = 0; k < s.buses.size(); ++k) {
                SnapshotBus& sb = s.buses[k];
                ImGui::PushID(static_cast<int>(k));
                // One bus value per row: the bus in the name column, its volume and low-pass side by side, remove at the end
                const float column = form::labelWidth();
                ImGui::SetNextItemWidth(column - ImGui::GetStyle().ItemSpacing.x);
                busCombo("##bus", sb.bus, m_file, false);
                ImGui::SameLine();
                const float rest = std::min(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x * 2.0f, form::kValueWidth * 1.3f * form::dpi());
                ImGui::SetNextItemWidth(rest * 0.5f);
                form::slider("##volume", &sb.volume, 0.0f, 1.5f, tr("volume %.2f"));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(rest * 0.5f);
                form::slider("##lowpass", &sb.lowpass, 0.0f, 20000.0f, sb.lowpass > 0.0f ? tr("low-pass %.0f Hz") : tr("low-pass off"),
                             ImGuiSliderFlags_Logarithmic);
                ImGui::SameLine();
                if (iconButton(kIconRemove, tr("Remove bus value"))) removeBus = static_cast<int>(k);
                ImGui::PopID();
            }
            if (removeBus >= 0) s.buses.erase(s.buses.begin() + removeBus);
            if (iconButton(kIconAdd, tr("Add bus value"))) s.buses.push_back({"music", 1.0f, 0.0f});
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    if (removeAt >= 0) m_file.snapshots.erase(m_file.snapshots.begin() + removeAt);
    if (iconButton(kIconAdd, tr("New snapshot"))) {
        SnapshotDef s;
        int n = 1;
        do s.name = "snapshot" + std::to_string(n++);
        while (std::any_of(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& o) { return o.name == s.name; }));
        m_file.snapshots.push_back(s);
    }
    ImGui::SetItemTooltip("%s\n%s", tr("New snapshot"), tr("Bus values applied while a snapshot is on (game code: ctx.audio.setSnapshot(\"pause\", true))."));

    if (m_audio) {
        form::section(tr("Reverb preview"));
        bool changed = false;
        form::label(tr("Room size"));
        changed |= form::slider("##room", &m_reverb.roomSize, 0.0f, 1.0f, "%.2f");
        ImGui::SetItemTooltip("%s", tr("Reverb values come from reverb zones in the scene. Try them here on buses with reverb on (Buses window)."));
        form::label(tr("Damping"));
        changed |= form::slider("##damping", &m_reverb.damping, 0.0f, 1.0f, "%.2f");
        form::label(tr("Wet"));
        changed |= form::slider("##wet", &m_reverb.wet, 0.0f, 1.0f, "%.2f");
        form::label(tr("Width"));
        changed |= form::slider("##width", &m_reverb.width, 0.0f, 1.0f, "%.2f");
        if (changed) m_mixer.setReverb(m_reverb, 0.05f);
    }
    ImGui::End();
}

// ---------------------------------------------------------------- Loudness

void App::measureAll() {
    m_measured.clear();
    m_measureQueue.clear();
    m_measuredText = writeEvents(m_file);
    for (const EventDef& e : m_file.events) m_measureQueue.push_back({.name = e.name, .info = {}, .error = {}});
    for (const MusicDef& d : m_file.music) m_measureQueue.push_back({.name = d.name, .music = true, .info = {}, .error = {}});
    std::reverse(m_measureQueue.begin(), m_measureQueue.end()); // taken from the back
    m_measureAsked = true;
}

void App::updateMeasures() {
    if (m_measureJob.valid()) {
        if (m_measureJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        Measured done = m_measureJob.get();
        // A job of an earlier round (measured again, another project) isn't part of this one
        if (!m_measureAsked && !m_measuredText.empty()) m_measured.push_back(std::move(done));
    }
    if (std::exchange(m_measureAsked, false)) {
        m_measureFile = m_file;
        resolveClips(m_measureFile, [this](const std::string& name) { return resolveClip(name); });
    }
    if (m_measureQueue.empty()) return;
    Measured next = std::move(m_measureQueue.back());
    m_measureQueue.pop_back();
    m_measureJob = std::async(std::launch::async, [this, next = std::move(next)]() mutable {
        next.ok = next.music ? measureMusic(m_measureFile, next.name, next.info, next.error) : measureEvent(m_measureFile, next.name, next.info, next.error);
        return std::move(next);
    });
}

// One event, or every measured event (music keeps its own balance), to m_matchTarget; then measures again
void App::matchLoudness(const Measured* only) {
    int changed = 0, limited = 0;
    for (const Measured& r : m_measured) {
        if (!r.ok || r.music || (only && &r != only) || r.info.maxMomentary <= kLoudnessFloor) continue;
        for (EventDef& e : m_file.events) {
            if (e.name != r.name) continue;
            const float volume = matchedVolume(e.volume, r.info.maxMomentary, m_matchTarget);
            limited += volume >= 2.0f;
            changed += volume != e.volume;
            e.volume = std::round(volume * 1000.0f) / 1000.0f;
        }
    }
    notify(limited ? trf("Volume set on %d event(s), %d reached the highest volume and stay quieter", changed, limited) : trf("Volume set on %d event(s)", changed));
    measureAll();
}

// A level on a -60..0 dB scale: the bar in the accent color, its value at the right end, a line of text high (or a field, framed)
static void levelBar(float value, const char* unit, bool framed) {
    const ImGuiStyle& style = ImGui::GetStyle();
    const std::string text = value <= kLoudnessFloor ? std::string("-") : mkkit::format("%.1f %s", static_cast<double>(value), unit);
    const ImVec2 min = ImGui::GetCursorScreenPos(), textSize = ImGui::CalcTextSize(text.c_str());
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), framed ? ImGui::GetFrameHeight() : ImGui::GetTextLineHeight());
    const float room = std::max(size.x - ImGui::CalcTextSize("-00.0 LUFS").x - style.FramePadding.x * 2.0f, 1.0f); // the number never sits on the bar
    const float t = std::clamp((value + 60.0f) / 60.0f, 0.0f, 1.0f), rounding = framed ? style.FrameRounding : 2.0f * style.FontScaleDpi;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, ImVec2(min.x + room, min.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg), rounding);
    if (t > 0.0f) draw.AddRectFilled(min, ImVec2(min.x + room * t, min.y + size.y), ImGui::GetColorU32(form::accent(0.6f)), rounding);
    draw.AddText(ImVec2(min.x + size.x - textSize.x - style.FramePadding.x, min.y + (size.y - textSize.y) * 0.5f),
                 ImGui::GetColorU32(value > 0.0f ? mkkit::danger() : style.Colors[ImGuiCol_Text]), text.c_str());
    ImGui::Dummy(size);
}

void App::drawLoudness() {
    bool* open = m_shell.dock.panel("Loudness"); // nullptr: closed
    if (m_audio) m_mixer.setLoudnessMeter(open != nullptr); // measured only while someone can look
    if (!open) return;
    dockWithEvent();
    ImGui::Begin(panelTitle(kIconLoudness, "Loudness").c_str(), open);
    const auto lufs = [](float v) { return v <= kLoudnessFloor ? std::string("-") : mkkit::format("%.1f", static_cast<double>(v)); };
    // What plays now beside the list where there is room for both (the strip at the bottom), else above it
    const bool wide = m_audio && ImGui::GetContentRegionAvail().x >= 720.0f * form::dpi();
    const float room = ImGui::GetContentRegionAvail().x;
    const bool three = wide && room >= 960.0f * form::dpi(); // the spectrum between them, else below what plays now
    if (wide) ImGui::BeginChild("##now", ImVec2(std::min(room * (three ? 0.28f : 0.4f), 460.0f * form::dpi()), 0.0f));
    if (m_audio) {
        form::section(tr("What plays now"));
        const LoudnessInfo now = m_mixer.loudness();
        const auto row = [&](const char* name, const char* tooltip, float value, const char* unit) {
            form::label(name, tooltip);
            levelBar(value, unit, true);
        };
        row(tr("Momentary"), tr("The last 400 ms"), now.momentary, "LUFS");
        row(tr("Short-term"), tr("The last 3 seconds"), now.shortTerm, "LUFS");
        row(tr("Integrated"), tr("Everything since the start, without the quiet parts. Platforms ask for a value here, often -23 to -16 LUFS."), now.integrated, "LUFS");
        row(tr("True peak"), tr("The highest point of the wave, also between samples. Over 0 dB it distorts: turn on the limiter of the master bus."), now.truePeak, "dBTP");
        form::label("");
        if (iconButton(kIconRefresh, tr("Start over"))) m_mixer.resetLoudness();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", trf("%.0f s measured", static_cast<double>(now.seconds)).c_str());
    }

    if (three) {
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 24.0f * form::dpi());
        ImGui::BeginChild("##spectrumColumn", ImVec2(room * 0.32f, 0.0f));
    }
    if (m_audio) drawSpectrum();
    if (wide) {
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 24.0f * form::dpi());
        ImGui::BeginChild("##all");
    }
    form::section(tr("Every event and track"));
    const size_t total = m_measured.size() + m_measureQueue.size() + (m_measureJob.valid() ? 1 : 0);
    const bool busy = m_measureAsked || !m_measureQueue.empty() || m_measureJob.valid();
    ImGui::BeginDisabled(busy || (m_file.events.empty() && m_file.music.empty()));
    if (mkkit::actionButton(kIconPlay, tr("Measure loudness"), {.primary = true, .iconFont = iconFont})) measureAll();
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", tr("Renders each one alone without a sound, 2D and at its default parameters, to compare how loud they are"));
    if (busy) {
        ImGui::SameLine();
        ImGui::ProgressBar(total ? static_cast<float>(m_measured.size()) / static_cast<float>(total) : 0.0f, ImVec2(-FLT_MIN, 0),
                           mkkit::format("%zu / %zu", m_measured.size(), total).c_str());
    } else if (!m_measured.empty() && m_measuredText != writeEvents(m_file)) {
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(mkkit::warning(), "%s", tr("Edited since: measure again"));
    }
    if (!busy && !m_measured.empty()) {
        const bool fresh = m_measuredText == writeEvents(m_file);
        const auto one = eventSelected() ? std::find_if(m_measured.begin(), m_measured.end(), [this](const Measured& r) {
            return r.ok && !r.music && r.name == m_file.events[static_cast<size_t>(m_selected)].name;
        }) : m_measured.end();
        const float width = form::label(tr("Bring to"), tr("Sets the volume so the loudest 400 ms of an event comes to this level"));
        ImGui::SetNextItemWidth(std::min(width * 0.35f, 140.0f * form::dpi()));
        ImGui::DragFloat("##target", &m_matchTarget, 0.1f, -50.0f, -5.0f, "%.1f LUFS", ImGuiSliderFlags_AlwaysClamp);
        ImGui::BeginDisabled(!fresh);
        ImGui::SameLine();
        ImGui::BeginDisabled(one == m_measured.end());
        if (ImGui::Button(tr("Selected event"))) matchLoudness(&*one);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Every event"))) matchLoudness(nullptr);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("Quiet sounds such as steps get as loud as the rest: often it's better one by one. Undo takes it back."));
    }
    if (!m_measured.empty() &&
        ImGui::BeginTable("##loudness", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Sortable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_None, 1.2f);
        ImGui::TableSetupColumn(tr("Loudest 400 ms"), ImGuiTableColumnFlags_DefaultSort | ImGuiTableColumnFlags_PreferSortDescending, 1.4f);
        ImGui::TableSetupColumn(tr("Integrated"), ImGuiTableColumnFlags_PreferSortDescending, 0.7f);
        ImGui::TableSetupColumn(tr("True peak"), ImGuiTableColumnFlags_PreferSortDescending, 0.7f);
        ImGui::TableHeadersRow();
        std::vector<const Measured*> rows;
        for (const Measured& r : m_measured) rows.push_back(&r);
        if (const ImGuiTableSortSpecs* sort = ImGui::TableGetSortSpecs(); sort && sort->SpecsCount > 0) {
            const int column = sort->Specs[0].ColumnIndex;
            const bool down = sort->Specs[0].SortDirection == ImGuiSortDirection_Descending;
            const auto value = [column](const Measured& r) { return column == 1 ? r.info.maxMomentary : column == 2 ? r.info.integrated : r.info.truePeak; };
            std::stable_sort(rows.begin(), rows.end(), [&](const Measured* a, const Measured* b) {
                if (down) std::swap(a, b);
                return column == 0 ? a->name < b->name : value(*a) < value(*b);
            });
        }
        for (const Measured* r : rows) {
            ImGui::PushID(r);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            const auto event = std::find_if(m_file.events.begin(), m_file.events.end(), [&](const EventDef& e) { return !r->music && e.name == r->name; });
            const bool selected = event != m_file.events.end() && event - m_file.events.begin() == m_selected;
            if (ImGui::Selectable(r->name.c_str(), selected, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                const bool play = ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);
                if (event != m_file.events.end()) {
                    selectEvent(static_cast<int>(event - m_file.events.begin()));
                    if (play) playEvent(0.0);
                } else if (r->music && play) {
                    playMusic(r->name, 0.0);
                }
            }
            ImGui::SetItemTooltip("%s", r->ok ? tr("Double-click plays it") : r->error.c_str());
            ImGui::TableNextColumn();
            if (!r->ok) {
                ImGui::TextColored(mkkit::danger(), "%s", tr("can't be played"));
                ImGui::PopID();
                continue;
            }
            levelBar(r->info.maxMomentary, "LUFS", false);
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(lufs(r->info.integrated).c_str());
            ImGui::TableNextColumn();
            if (r->info.truePeak > 0.0f) ImGui::TextColored(mkkit::danger(), "%s", lufs(r->info.truePeak).c_str());
            else ImGui::TextUnformatted(lufs(r->info.truePeak).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (wide) ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------- Live connection

void App::refreshLive(bool force) {
    if (m_project.empty()) return;
    if (force || m_time >= m_liveCheck) {
        m_liveCheck = m_time + 1.0;
        std::vector<Instance> found = findInstances(m_project);
        std::vector<bool> on(found.size(), true);
        for (size_t i = 0; i < found.size(); ++i)
            for (size_t j = 0; j < m_live.size(); ++j)
                if (m_live[j].pid == found[i].pid && j < m_liveOn.size()) on[i] = m_liveOn[j];
        m_live = std::move(found);
        m_liveOn = std::move(on);
    }
    if (m_time < m_stateCheck) return;
    m_stateCheck = m_time + (m_profileGame ? 0.1 : 0.5);
    m_liveState.clear();
    const bool drops = m_profiling && m_profileGame && !m_profilePaused; // closed or paused: caught up from the game's history later
    for (size_t i = 0; i < m_live.size(); ++i) {
        if (!m_liveOn[i]) continue;
        if (m_live[i].pid != m_livePid) {
            m_livePid = m_live[i].pid;
            m_liveJson = {};
            m_liveDrops.reset();
        }
        const HttpResult r = request(m_live[i], "GET", "audio/state" + (drops ? m_liveDrops.query() : LiveDrops::noDrops()), {}, 200);
        if (r.status == 200) {
            m_liveState = r.body;
            m_liveJson = {};
            if (!Json::parse(m_liveState, m_liveJson)) m_liveState.clear();
            else {
                m_liveFresh = true;
                if (drops) m_liveDrops.take(m_liveJson, m_time);
            }
        }
        break; // state is watched only for the first selected one
    }
}

PlayNeeds App::playNeedsNow() const {
    std::vector<PreviewState> games;
    for (size_t i = 0; i < m_live.size(); ++i)
        if (m_liveOn[i]) games.push_back(m_live[i].protocol == kLiveProtocol ? m_livePreview.report(m_live[i].pid).state : PreviewState::Old);
    return playNeeds(m_previewOn, games);
}

void App::playInGame(bool saves) {
    if (!eventSelected()) return;
    if (!dirty() && m_audition.empty()) return playNowInGame();
    if (playNeedsNow() == PlayNeeds::Wait) { // a game that previews has the edits without saving, once the newest one is there
        m_playAsked = m_time;
        return;
    }
    if (dirty() && !saves) { // from a menu or a key, which can't say it
        m_notices.warn(tr("The game has no preview of the newest edit. Save, then play it there."));
        return;
    }
    if (dirty() && !save()) return;
    playNowInGame();
}

void App::playNowInGame() {
    m_playAsked = -1.0;
    if (!eventSelected()) return;
    const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    std::string body = "event=" + urlEncode(e.name);
    if (m_previewFor != m_selected) {
        m_previewFor = m_selected;
        m_params.clear();
    }
    for (const ParamDef& p : previewParams(e)) // a measured one only when it is overridden: the game measures it itself
        if (const std::optional<float> v = givenParam(p)) body += "&p." + urlEncode(p.name) + "=" + std::to_string(*v);
    int sent = 0;
    for (size_t i = 0; i < m_live.size(); ++i) {
        if (!m_liveOn[i]) continue;
        if (request(m_live[i], "POST", "audio/play", body).status == 200) ++sent;
    }
    m_liveError = sent ? std::string() : std::string(tr("No running game answered (is it a development build of this project?)"));
}

void App::reloadInGames(const std::vector<std::string>& clips) {
    std::string names;
    for (const std::string& c : clips) names += (names.empty() ? "" : "\n") + c;
    for (size_t i = 0; i < m_live.size(); ++i)
        if (m_liveOn[i]) request(m_live[i], "POST", "audio/reload", names.empty() ? std::string() : "clips=" + urlEncode(names));
}

// Unsaved edits, mute and solo go to the running games; with none of them they play their file
void App::updateLivePreview() {
    if (m_holdApply) return;
    const Audition audition = auditionNow();
    const bool a = m_compare && m_compare->showA;
    if (!m_previewOn || m_live.empty() || (!dirty() && !a && audition.empty())) {
        m_livePreview.end();
        if (m_playAsked >= 0.0) playNowInGame();
        return;
    }
    LivePreview::Wanted wanted;
    for (size_t i = 0; i < m_live.size(); ++i)
        if (m_liveOn[i] && m_live[i].protocol == kLiveProtocol) wanted.games.push_back(m_live[i]);
    wanted.audition = audition;
    const std::optional<EventDef> trial = std::exchange(m_trial, std::nullopt); // a look into the list of versions stays here
    wanted.text = heardText();
    m_trial = trial;
    const std::vector<Instance> games = wanted.games;
    m_livePreview.want(std::move(wanted));
    if (m_playAsked < 0.0) return;
    const bool ready = std::all_of(games.begin(), games.end(), [this](const Instance& g) { return m_livePreview.report(g.pid).current; });
    if (ready) {
        playNowInGame();
    } else if (m_time - m_playAsked > 2.0 || (dirty() && playNeedsNow() == PlayNeeds::Save)) { // it doesn't answer, or its first answer was no
        m_playAsked = -1.0;
        m_liveError = tr("The game has no preview of the newest edit. Save, then play it there.");
    }
}

const char* App::previewText(PreviewState state) {
    switch (state) {
    case PreviewState::Off: return "";
    case PreviewState::On: return tr("hears your edits");
    case PreviewState::Old: return tr("This game needs a newer engine. Save to hear changes");
    case PreviewState::Taken: return tr("Another tool is previewing");
    case PreviewState::Refused: return tr("The game didn't take the edit");
    case PreviewState::TooLarge: return tr("Too large to preview. Save to hear changes");
    case PreviewState::NoAudio: return tr("The game has no audio");
    case PreviewState::NoAnswer: return tr("The game doesn't answer");
    }
    return "";
}

void App::drawLive() {
    bool* open = m_shell.dock.panel("Live"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconConnect, "Live").c_str(), open);
    if (m_live.empty()) {
        mkkit::emptyState(tr("No running game or editor for this project."));
        ImGui::SetItemTooltip("%s", tr("Run a development build of the game (or the MealKit editor) for this project: it appears here. Saving updates it at once."));
        ImGui::End();
        return;
    }
    for (size_t i = 0; i < m_live.size(); ++i) {
        const Instance& in = m_live[i];
        bool on = m_liveOn[i];
        const std::string label = trf("%s (pid %u, engine %s)", in.kind.c_str(), static_cast<unsigned>(in.pid), in.engine.c_str()) + "##live" + std::to_string(i);
        if (checkbox(label.c_str(), &on)) m_liveOn[i] = on;
        if (in.protocol != kLiveProtocol) {
            ImGui::SameLine();
            ImGui::TextColored(mkkit::danger(), tr("protocol %u (tool %u)"), in.protocol, kLiveProtocol);
        }
        const LivePreview::Report report = m_livePreview.report(in.pid);
        if (on && m_previewOn && report.state != PreviewState::Off) {
            const bool good = report.state == PreviewState::On;
            const std::string text = previewText(report.state) + (report.warnings.empty() ? std::string() : ", " + trf("%d warning(s)", static_cast<int>(report.warnings.size())));
            form::sameLineIfFits(ImGui::CalcTextSize(text.c_str()).x);
            ImGui::TextColored(good ? mkkit::good() : mkkit::warning(), "%s", text.c_str());
            std::string detail = report.error;
            for (const std::string& w : report.warnings) detail += (detail.empty() ? "" : "\n") + w;
            if (!detail.empty()) ImGui::SetItemTooltip("%s", detail.c_str());
        }
    }
    checkbox(tr("Hear edits before saving"), &m_previewOn);
    ImGui::SetItemTooltip("%s", tr("Unsaved edits, mute and solo go to the running game at once. Its files stay as they are, and it goes back to them when this is off."));
    ImGui::BeginDisabled(!eventSelected());
    const bool saves = dirty() && playNeedsNow() == PlayNeeds::Save;
    if (iconButton(kIconLaunch, tr("Play in game"), false, saves ? tr("(saves first)") : nullptr)) playInGame(saves);
    ImGui::EndDisabled();
    if (!m_liveError.empty()) ImGui::TextColored(mkkit::danger(), "%s", m_liveError.c_str());

    if (!m_liveState.empty()) {
        const Json& j = m_liveJson;
        form::section(tr("Game audio"));
        ImGui::TextDisabled(tr("%d event(s), %d mixed, %d virtual"), static_cast<int>(j["events"].num()), static_cast<int>(j["stats"]["realVoices"].num()),
                            static_cast<int>(j["stats"]["virtualVoices"].num()));
        for (const Json& v : j["voices"].array)
            ImGui::Text("%s%s  %.2f  %.1f m", v["event"].str().c_str(), v["virtual"].flag() ? tr(" (virtual)") : "", v["audibility"].num(), v["distance"].num());
        std::vector<LineInfo> lines;
        for (const Json& l : j["lines"].array)
            lines.push_back({l["event"].str(), l["playing"].flag(), static_cast<uint32_t>(l["priority"].num()), static_cast<float>(l["waited"].num())});
        drawLines(lines);
        form::section(tr("Game buses"));
        for (const Json& b : j["buses"].array) {
            char overlay[48];
            std::snprintf(overlay, sizeof(overlay), "%s %.2f", b["name"].str().c_str(), b["peak"].num());
            ImGui::ProgressBar(static_cast<float>(std::min(b["peak"].num(), 1.0)), ImVec2(-FLT_MIN, 0), overlay);
        }
    }
    ImGui::End();
}

// Before a quit or another project: nothing is saved or dropped without the answer
void App::drawUnsavedDialog() {
    if (!m_quitAsked && m_nextProject.empty()) return;
    const auto proceed = [this] {
        if (m_quitAsked) m_quitConfirmed = true;
        else openProject(std::exchange(m_nextProject, std::string()));
    };
    if (!dirty()) {
        proceed();
        return;
    }
    switch (mkkit::unsavedDialog({std::string("assets/") + kEventsFile}, iconFont)) {
    case mkkit::UnsavedAnswer::Save:
        if (save()) proceed(); // else the notice says why, and the question stays
        break;
    case mkkit::UnsavedAnswer::Discard: proceed(); break;
    case mkkit::UnsavedAnswer::Cancel:
        m_quitAsked = false;
        m_nextProject.clear();
        break;
    case mkkit::UnsavedAnswer::None: break;
    }
}

} // namespace mkaudio::tool
