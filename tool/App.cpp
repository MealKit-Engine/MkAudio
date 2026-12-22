#include "App.h"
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
constexpr uint32_t kWaveBins = 1024;
constexpr const char* kOldTable = "sounds.table";    // MealKit engine 0.5 format (loaded and migrated)
// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
constexpr const char* kIconAdd = "\xEF\x84\x89";    // add
constexpr const char* kIconRemove = "\xEE\xAF\x90"; // subtract remove from a list
constexpr const char* kIconCopy = "\xEF\x8C\xAB";   // copy
constexpr const char* kIconUp = "\xEF\x86\x9B";     // arrow_up move up
constexpr const char* kIconPlay = "\xEF\x98\x85";   // play
constexpr const char* kIconStop = "\xEF\x9C\xAA";   // stop
constexpr const char* kIconLaunch = "\xEF\x96\x82"; // open open in its program
// Panel tabs (engine docs/TOOL_DESIGN.md section 2 "Panels")
constexpr const char* kIconAudio = "\xEE\xAD\x82";     // speaker_2 Events
constexpr const char* kIconInspector = "\xEE\xA2\xBD"; // panel_right Event
constexpr const char* kIconLayers = "\xEF\x93\x8B";    // layer MapLayers: Buses
constexpr const char* kIconPreview = "\xEF\x8D\x99";   // desktop
constexpr const char* kIconMusic = "\xEE\xA1\x94";     // music_note_2 MusicNote
constexpr const char* kIconVolume = "\xEE\xAD\x82";    // speaker_2 Mix
constexpr const char* kIconLoudness = "\xEF\x93\x87"; // the Stats glyph: Loudness
constexpr const char* kIconRefresh = "\xEF\x84\xBD";  // arrow_clockwise start over
constexpr const char* kIconConnect = "\xEE\xA6\x99";   // plug_connected Live
const char* const kStandardBuses[] = {"master", "music", "sfx", "ui", "voice"}; // buses the runtime creates from the start

// Checkbox and radio colors (engine docs/TOOL_DESIGN.md 3.1, 3.2): a gray 4 box on a gray 2 panel is about 1.25:1, so an unchecked
// box gets a gray 9 outline (gray 11 hovered) and a checked one the accent fill with a gray 12 mark. Same as MkRender tool/App.cpp

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

bool readFile(const std::filesystem::path& p, std::string& out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    std::ostringstream text;
    text << in.rdbuf();
    out = text.str();
    return true;
}

// One curve: a straight line from value atMin to atMax over parameter min (left) to max (right). Drag the endpoints up/down to change it. t = preview position (0..1)
bool curveEditor(const char* id, float& atMin, float& atMax, float lo, float hi, float t, const char* format) {
    bool changed = false;
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 70.0f * ImGui::GetStyle().FontScaleDpi);
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
    const float pad = 8.0f;
    auto yOf = [&](float v) { return p1.y - pad - (std::clamp(v, lo, hi) - lo) / (hi - lo) * (size.y - 2 * pad); };
    const ImVec2 a(p0.x + pad, yOf(atMin)), b(p1.x - pad, yOf(atMax));
    dl->AddLine(a, b, ImGui::GetColorU32(ImGuiCol_PlotLines), 2.0f);
    const float tx = a.x + (b.x - a.x) * t;
    dl->AddLine(ImVec2(tx, p0.y + 2), ImVec2(tx, p1.y - 2), ImGui::GetColorU32(ImGuiCol_TextDisabled));
    for (int i = 0; i < 2; ++i) {
        float& v = i == 0 ? atMin : atMax;
        const ImVec2 c = i == 0 ? a : b;
        ImGui::SetCursorScreenPos(ImVec2(c.x - 7, c.y - 7));
        ImGui::PushID(id);
        ImGui::InvisibleButton(i == 0 ? "##min" : "##max", ImVec2(14, 14));
        const bool active = ImGui::IsItemActive(), hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (active) {
            const float delta = -ImGui::GetIO().MouseDelta.y / (size.y - 2 * pad) * (hi - lo);
            v = std::clamp(v + delta, lo, hi);
            changed = true;
        }
        dl->AddCircleFilled(c, active || hovered ? 6.0f : 4.5f, ImGui::GetColorU32(active ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab));
        if (hovered || active) ImGui::SetTooltip(format, static_cast<double>(v));
    }
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + 4));
    ImGui::Dummy(ImVec2(0, 0));
    return changed;
}

// Distance attenuation graph: 1 up to min, 0 at max (same linear model as the runtime). d = preview distance
void attenuationPlot(float minDistance, float maxDistance, float d) {
    const ImVec2 size(ImGui::GetContentRegionAvail().x, 60.0f * ImGui::GetStyle().FontScaleDpi);
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + size.x, p0.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, p1, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
    const float range = std::max(maxDistance * 1.2f, 1.0f), pad = 6.0f;
    auto xOf = [&](float v) { return p0.x + pad + v / range * (size.x - 2 * pad); };
    const float top = p0.y + pad, bottom = p1.y - pad;
    const ImU32 color = ImGui::GetColorU32(ImGuiCol_PlotLines);
    dl->AddLine(ImVec2(xOf(0), top), ImVec2(xOf(minDistance), top), color, 2.0f);
    dl->AddLine(ImVec2(xOf(minDistance), top), ImVec2(xOf(maxDistance), bottom), color, 2.0f);
    dl->AddLine(ImVec2(xOf(maxDistance), bottom), ImVec2(xOf(range), bottom), color, 2.0f);
    dl->AddLine(ImVec2(xOf(std::min(d, range)), p0.y + 2), ImVec2(xOf(std::min(d, range)), p1.y - 2), ImGui::GetColorU32(ImGuiCol_TextDisabled));
    ImGui::Dummy(size);
}

// Loudness over time, mirrored around the middle. played (0..1): the part before it is drawn in the accent color
void drawWave(ImDrawList& draw, ImVec2 min, ImVec2 max, const std::vector<float>& peaks, float step, float played = -1.0f) {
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

bool knownBus(const EventFile& f, const std::string& name) {
    for (const char* b : kStandardBuses)
        if (name == b) return true;
    for (const BusDef& b : f.buses)
        if (b.name == name) return true;
    return false;
}

} // namespace

// ---------------------------------------------------------------- Start/end

bool App::init(const std::string& projectDir, const std::string& userDir) {
    buildCommands(userDir);
    Desc d;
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
    m_mixer.shutdown();
    m_icons.clear();
}

bool App::dirty() const { return !m_project.empty() && writeEvents(m_file) != m_savedText; }

bool App::broken(const EventDef& e) const {
    return e.clips.empty() || std::any_of(e.clips.begin(), e.clips.end(), [this](const ClipRef& c) { return resolveClip(c.name).empty(); });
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
        if (m_file.events[i].name == event) m_selected = static_cast<int>(i);
}

bool App::openProject(const std::string& dir) {
    const std::filesystem::path root = pathOf(dir);
    std::error_code ec;
    if (!std::filesystem::is_directory(root / "assets", ec)) {
        notify(trf("Not a MealKit project (no assets folder): %s", dir.c_str()), true);
        return false;
    }
    m_mixer.stopAll();
    m_project = utf8Of(std::filesystem::absolute(root, ec));
    mkcontract::readProject(m_project, m_info); // without mealkit.project the folder's name is shown
    if (m_remember && m_info.valid) mkcontract::addRecentProject(m_project);
    m_selected = m_previewFor = m_musicSelected = -1;
    m_renaming = m_musicRenaming = m_snapRenaming = -1;
    m_history.clear();
    m_waves.clear();
    m_waveQueue.clear();
    m_measured.clear();
    m_measureQueue.clear();
    m_measuredText.clear();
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
    if (path.empty()) return nullptr;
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

void App::clipWave(const std::string& clip, float height) {
    const Wave* w = wave(clip);
    if (!w) return;
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    form::label("");
    const ImVec2 min = ImGui::GetCursorScreenPos();
    const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, 1.0f), std::floor(height * dpi));
    const ImVec2 max(min.x + size.x, min.y + size.y);
    const std::string path = resolveClip(clip);
    if (ImGui::InvisibleButton("##wave", size)) {
        m_clipSound = m_mixer.playFile(path);
        m_clipPlaying = path;
        m_clipStart = m_time;
    }
    ImGui::SetItemTooltip("%s", w->failed ? tr("This file can't be read") : tr("Click to hear this clip alone"));
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(min, max, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), 4.0f * dpi);
    const std::string length = w->failed ? std::string(tr("This file can't be read")) : w->peaks.empty() ? std::string() : mkkit::format("%.2f s", w->seconds);
    const ImVec2 text = ImGui::CalcTextSize(length.c_str());
    const float pad = 6.0f * dpi;
    const bool playing = path == m_clipPlaying && w->seconds > 0.0 && m_time - m_clipStart < w->seconds && m_mixer.playing(m_clipSound);
    drawWave(draw, ImVec2(min.x + pad, min.y + 3.0f * dpi), ImVec2(max.x - text.x - pad * 2.0f, max.y - 3.0f * dpi), w->peaks, 3.0f * dpi,
             playing ? static_cast<float>((m_time - m_clipStart) / w->seconds) : -1.0f);
    draw.AddText(ImVec2(max.x - text.x - pad, min.y + (size.y - text.y) * 0.5f), ImGui::GetColorU32(w->failed ? mkkit::danger() : mkkit::gray(11)), length.c_str());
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

bool App::load() {
    m_messages.clear();
    m_externalChange = false;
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
        notify(trf("Loaded assets/sounds.events: %d event(s)", static_cast<int>(m_file.events.size())));
    }
    m_lastSnapshot = m_savedText;
    if (m_selected >= static_cast<int>(m_file.events.size())) m_selected = -1;
    if (m_selected < 0 && !m_file.events.empty()) m_selected = 0;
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
    notify(tr("Saved assets/sounds.events"));
    reloadInGames(); // running games/editors also reread by file time, but are notified so changes are heard right away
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
    m_selected = m_file.events.empty() ? -1 : 0;
    notify(trf("Imported %d event(s) from assets/sounds.table: save to write sounds.events", static_cast<int>(m_file.events.size())));
}

void App::checkExternalChange() {
    if (m_project.empty() || m_time < m_fileCheck) return;
    m_fileCheck = m_time + 0.5;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(pathOf(eventsPath()), ec);
    if (ec || t == m_fileTime) return;
    if (writeEvents(m_file) == m_savedText) load(); // if nothing was edited, just reread
    else m_externalChange = true;
}

void App::applyToMixer() {
    const std::string text = writeEvents(m_file);
    if (!m_audio || text == m_appliedText) return;
    m_appliedText = text;
    EventFile resolved = m_file;
    resolveClips(resolved, [this](const std::string& name) { return resolveClip(name); });
    m_mixer.setBuses(resolved.buses);
    m_mixer.setEvents(resolved.events);
    m_mixer.setSnapshots(resolved.snapshots);
    m_mixer.setMusic(resolved.music);
}

void App::snapshot() {
    if (ImGui::IsAnyItemActive()) return; // only once while dragging (on release)
    const std::string text = writeEvents(m_file);
    if (text == m_lastSnapshot) return;
    m_history.push(m_lastSnapshot);
    m_lastSnapshot = text;
}

void App::undo(bool redo) {
    if (!m_history.step(!redo, m_lastSnapshot)) return;
    parseEvents(m_lastSnapshot, m_file);
    if (m_selected >= static_cast<int>(m_file.events.size())) m_selected = static_cast<int>(m_file.events.size()) - 1;
    if (m_musicSelected >= static_cast<int>(m_file.music.size())) m_musicSelected = static_cast<int>(m_file.music.size()) - 1;
    m_musicRenaming = m_snapRenaming = -1;
}

// ---------------------------------------------------------------- Every frame

bool App::iconButton(const char* glyph, const char* name, bool small) {
    const bool clicked = mkkit::iconButton(glyph, name, {.iconFont = iconFont, .small = small});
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
        std::string pending;
        {
            std::lock_guard<std::mutex> lock(m_pendingMutex);
            pending.swap(m_pendingProject);
            for (const std::string& text : m_audioLog) notify(trf("Audio: %s", text.c_str()), true);
            m_audioLog.clear();
        }
        if (!pending.empty()) requestProject(pending);
    }
    if (m_audio) m_mixer.update(dt);
    checkExternalChange();
    updateWaves();
    updateMeasures();
    refreshLive(false);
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
        drawBuses();
        drawMusic();
        drawMix();
        drawLoudness();
        drawPreview();
        drawLive();
        applyToMixer();
        snapshot();
    }
    drawUnsavedDialog();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float gap = 12.0f * ImGui::GetStyle().FontScaleDpi;
    m_notices.drawToast(ImVec2(vp->WorkPos.x + vp->WorkSize.x - gap, vp->WorkPos.y + vp->WorkSize.y - gap), iconFont);
}

void App::layoutDocks(unsigned dockspace) {
    m_layoutDone = true;
    if (!std::exchange(m_resetLayout, false) && ImGui::DockBuilderGetNode(dockspace) && ImGui::DockBuilderGetNode(dockspace)->IsSplitNode() && ImGui::FindWindowSettingsByID(ImHashStr("###Events")))
        return; // imgui.ini has a layout (one saved before the ### panel ids is laid out again)
    m_shell.dock.reset(); // a maximized panel goes back into the new layout
    m_shell.dock.openAll();
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    ImGuiID left = 0, center = 0, right = 0, rightBottom = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.22f, &left, &center);
    ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.36f, &right, &center);
    ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.45f, &rightBottom, &right);
    ImGui::DockBuilderDockWindow("###Events", left);
    ImGui::DockBuilderDockWindow("###Event", center);
    ImGui::DockBuilderDockWindow("###Music", center);
    ImGui::DockBuilderDockWindow("###Mix", center);
    ImGui::DockBuilderDockWindow("###Loudness", center);
    ImGui::DockBuilderDockWindow("###Preview", right);
    ImGui::DockBuilderDockWindow("###Buses", rightBottom);
    ImGui::DockBuilderDockWindow("###Live", rightBottom);
    ImGui::DockBuilderFinish(dockspace);
}

void App::buildCommands(const std::string& userDir) {
    const auto project = [this] { return !m_project.empty(); };
    const auto event = [this] { return eventSelected(); };
    const auto window = [this, project](const char* name) {
        return mkkit::Command{.name = name, .enabled = project, .run = [this, name] { m_shell.dock.show(name); }, .section = trn("View")};
    };
    using namespace mkkit::keys;
    m_shell.setup(&tr, userDir, iconFont, {
        {.name = trn("Open Project Folder..."), .chord = kOpen, .run = [this] { openProjectDialog(); }, .section = trn("File")},
        {.name = trn("Save"), .chord = kSave, .enabled = project, .run = [this] { save(); }, .section = trn("File"), .flags = mkkit::kWhileTyping},
        {.name = trn("Reload from Disk"), .enabled = project, .run = [this] { load(); }, .section = trn("File")},
        {.name = trn("Import assets/sounds.table"),
         .enabled = [this] {
             std::error_code ec;
             return !m_project.empty() && std::filesystem::exists(pathOf(m_project) / "assets" / kOldTable, ec);
         },
         .run = [this] { importTable(); }, .section = trn("File")},
        {.name = trn("Quit"), .run = [this] { requestQuit(); }, .section = trn("File")},
        {.name = trn("Undo"), .chord = kUndo, .enabled = [this] { return m_history.canStep(true); }, .run = [this] { undo(false); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("Redo"), .chord = kRedo, .chord2 = kRedoAlt, .enabled = [this] { return m_history.canStep(false); }, .run = [this] { undo(true); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("New event"), .chord = kNew, .enabled = project, .run = [this] { newEvent(); }, .section = trn("Edit")},
        {.name = trn("Duplicate event"), .chord = kDuplicate, .enabled = event, .run = [this] { duplicateEvent(); }, .section = trn("Edit")},
        {.name = trn("Delete event"), .chord = kDelete, .enabled = event, .run = [this] { deleteEvent(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Rescan Clips"), .enabled = project, .run = [this] { scanClips(); }, .section = trn("Edit")},
        {.name = trn("Search"), .chord = kFind, .enabled = project,
         .run = [this] {
             m_shell.dock.show("Events");
             m_focusFilter = true;
         },
         .section = trn("Edit"), .flags = mkkit::kWhileTyping},
        {.name = trn("Play preview"), .enabled = event, .run = [this] { playPreview(); }, .section = trn("View")},
        {.name = trn("Stop all"), .enabled = project, .run = [this] { m_mixer.stopAll(); }, .section = trn("View")},
        {.name = trn("Measure loudness"), .enabled = [this] { return !m_project.empty() && m_measureQueue.empty(); },
         .run = [this] {
             m_shell.dock.show("Loudness");
             measureAll();
         },
         .section = trn("View")},
        window(trn("Events")),
        window(trn("Event")),
        window(trn("Preview")),
        window(trn("Buses")),
        window(trn("Music")),
        window(trn("Mix")),
        window(trn("Loudness")),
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
                m_selected = i;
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
    m_selected = static_cast<int>(m_file.events.size()) - 1;
}

void App::duplicateEvent() {
    if (!eventSelected()) return;
    EventDef e = m_file.events[static_cast<size_t>(m_selected)];
    e.name += "_copy";
    m_file.events.insert(m_file.events.begin() + m_selected + 1, e);
    ++m_selected;
}

void App::deleteEvent() {
    if (!eventSelected()) return;
    m_file.events.erase(m_file.events.begin() + m_selected);
    m_selected = std::min(m_selected, static_cast<int>(m_file.events.size()) - 1);
}

void App::playPreview() {
    if (!eventSelected()) return;
    const EventDef& e = m_file.events[static_cast<size_t>(m_selected)];
    m_preview = m_mixer.play(e.name, {0, 0, m_distance}, {{e.param.c_str(), m_param}});
    m_mixer.setOcclusion(m_preview, m_occlusion);
}

void App::drawMenu() {
    if (!ImGui::BeginMainMenuBar()) return;
    mkkit::Commands& c = m_shell.commands;
    if (ImGui::BeginMenu(tr("File"))) {
        c.menuItem("Open Project Folder...");
        c.menuItem("Save");
        c.menuItem("Reload from Disk");
        c.menuItem("Import assets/sounds.table");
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
        ImGui::Separator();
        c.menuItem("Rescan Clips");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        m_shell.panelItems({"Events", "Event", "Preview", "Buses", "Music", "Mix", "Loudness", "Live"});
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
            m_selected = at;
            m_shell.dock.show("Event");
            return;
        }
    });
    problems.tooltip = tr("Events with no clip or a missing clip file. Click for the next one.");
    mkkit::StatusItem live;
    if (!m_live.empty())
        live = {.text = trf("%d connected", static_cast<int>(m_live.size())), .tooltip = tr("Running games and editors of this project"),
                .click = [this] { m_shell.dock.show("Live"); }};
    mkkit::statusBar({mkkit::unsavedStatus(dirty() ? 1 : 0, [this] { save(); }), std::move(problems), {.text = std::string("assets/") + kEventsFile}},
                     {std::move(live), {.text = trf("%d event(s)", total)}});
}

// ---------------------------------------------------------------- Event list

void App::drawEventList() {
    m_eventsFocused = false;
    bool* open = m_shell.dock.panel("Events"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconAudio, "Events").c_str(), open);
    m_eventsFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const auto matches = [this](const EventDef& e) { return !m_filter[0] || e.name.find(m_filter) != std::string::npos; };
    const int total = static_cast<int>(m_file.events.size());
    const int shown = static_cast<int>(std::count_if(m_file.events.begin(), m_file.events.end(), matches));
    mkkit::searchField("##filter", trf("Search (%s)", m_shell.commands.shortcutOf("Search").c_str()).c_str(), m_filter, sizeof(m_filter),
                       {.shown = shown, .total = total, .focus = std::exchange(m_focusFilter, false)});
    if (iconButton(kIconAdd, tr("New event"))) newEvent();
    ImGui::SameLine();
    ImGui::BeginDisabled(!eventSelected());
    if (iconButton(kIconCopy, tr("Duplicate event"))) duplicateEvent();
    ImGui::SameLine();
    if (iconButton(kIconRemove, tr("Delete event"))) deleteEvent();
    ImGui::EndDisabled();
    ImGui::Separator();
    if (m_externalChange) {
        ImGui::TextColored(mkkit::warning(), tr("sounds.events changed on disk"));
        if (ImGui::SmallButton(tr("Reload (lose my changes)"))) load();
        ImGui::Separator();
    }
    ImGui::BeginChild("##list");
    if (m_file.events.empty())
        mkkit::emptyState(tr("No events yet."), [this] {
            if (mkkit::actionButton(kIconAdd, tr("New event"), {.primary = true, .iconFont = iconFont})) newEvent();
        });
    else if (shown == 0)
        mkkit::noMatches();
    for (int i = 0; i < static_cast<int>(m_file.events.size()); ++i) {
        const EventDef& e = m_file.events[static_cast<size_t>(i)];
        if (!matches(e)) continue;
        ImGui::PushID(i);
        const bool noClip = e.clips.empty(), bad = broken(e);
        const mkkit::ListRowResult row = mkkit::listRow({.id = "event",
                                                         .name = e.name,
                                                         .detail = trf("%d clip(s), %s", static_cast<int>(e.clips.size()), e.bus.c_str()),
                                                         .state = bad ? std::string(noClip ? tr("no clip") : tr("missing clip")) : std::string(),
                                                         .stateColor = mkkit::danger(),
                                                         .picture = [&](ImDrawList& draw, ImVec2 min, float size) {
                                                             const ImVec2 max(min.x + size, min.y + size);
                                                             draw.AddRectFilled(min, max, ImGui::GetColorU32(mkkit::gray(3)), size * 0.14f);
                                                             const Wave* w = noClip ? nullptr : wave(e.clips.front().name);
                                                             const float pad = size * 0.125f;
                                                             if (w) drawWave(draw, ImVec2(min.x + pad, min.y + pad), ImVec2(max.x - pad, max.y - pad), w->peaks, size * 0.094f);
                                                         },
                                                         .selected = i == m_selected});
        ImGui::PopID();
        if (row.clicked) m_selected = i;
        if (row.opened) {
            m_selected = m_previewFor = i;
            m_param = e.paramMin;
            m_preview = m_mixer.play(e.name, {0, 0, m_distance}, {{e.param.c_str(), m_param}});
        }
        if (ImGui::BeginPopupContextItem()) {
            m_selected = i; // the commands act on the selected event
            mkkit::Commands& c = m_shell.commands;
            c.menuItem("Play preview", false, kIconPlay);
            c.menuItem("Duplicate event", false, kIconCopy);
            c.menuItem("Delete event", false, kIconRemove);
            ImGui::EndPopup();
            if (m_file.events.size() != static_cast<size_t>(total)) break; // the list changed under us
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------- Event editing

void App::drawEventEditor() {
    bool* open = m_shell.dock.panel("Event"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconInspector, "Event").c_str(), open);
    if (m_selected < 0 || m_selected >= static_cast<int>(m_file.events.size())) {
        if (m_messages.empty()) {
            if (!m_file.events.empty()) mkkit::emptyState(tr("Select or add an event."));
        } else {
            form::section(tr("While reading sounds.events"));
            for (const ParseMessage& m : m_messages) ImGui::TextDisabled(tr("line %u: %s%s"), m.line, m.error ? tr("error: ") : "", m.text.c_str());
        }
        ImGui::End();
        return;
    }
    EventDef& e = m_file.events[static_cast<size_t>(m_selected)];

    // Name (game code: ctx.audio.play("name", ...)); every row below is "name | control" (mkkit/Form.h)
    if (m_renaming != m_selected) {
        std::snprintf(m_rename, sizeof(m_rename), "%s", e.name.c_str());
        m_renaming = m_selected;
    }
    form::label(tr("Name"));
    if (ImGui::InputText("##name", m_rename, sizeof(m_rename), ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
        const std::string name = m_rename;
        const bool taken = std::any_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return &o != &e && o.name == name; });
        if (validName(name) && !taken) e.name = name;
        else {
            notify(taken ? trf("Name already used: %s", name.c_str()) : std::string(tr("Names use letters, digits, _ - . only")), true);
            std::snprintf(m_rename, sizeof(m_rename), "%s", e.name.c_str());
        }
    }
    form::label("");
    ImGui::TextDisabled(tr("game code: play(\"%s\")"), e.name.c_str());

    // ---- Clips
    form::section(tr("Clips"));
    int container = static_cast<int>(e.container);
    const char* containers[] = {tr("random"), tr("switch"), tr("blend")};
    form::label(tr("Container"));
    if (ImGui::Combo("##container", &container, containers, 3)) e.container = static_cast<Container>(container);
    ImGui::SetItemTooltip("%s", e.container == Container::Random   ? tr("one clip at random, never the same twice")
                                : e.container == Container::Switch ? tr("the parameter picks clip 0, 1, 2...")
                                                                   : tr("all clips crossfaded along the parameter"));
    int removeAt = -1, moveUp = -1;
    for (size_t i = 0; i < e.clips.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        const bool missing = resolveClip(e.clips[i].name).empty();
        char index[16];
        std::snprintf(index, sizeof(index), "%zu", i);
        form::label(index);
        ImGui::AlignTextToFramePadding();
        if (missing) ImGui::TextColored(mkkit::danger(), tr("%s (missing)"), e.clips[i].name.c_str());
        else ImGui::TextUnformatted(e.clips[i].name.c_str());
        // Row actions at the right end
        const float buttons = ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - buttons);
        ImGui::BeginDisabled(i == 0);
        if (iconButton(kIconUp, tr("Move up"), true)) moveUp = static_cast<int>(i);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"), true)) removeAt = static_cast<int>(i);
        clipWave(e.clips[i].name, 36.0f);
        ImGui::PopID();
    }
    if (removeAt >= 0) e.clips.erase(e.clips.begin() + removeAt);
    if (moveUp > 0) std::swap(e.clips[static_cast<size_t>(moveUp)], e.clips[static_cast<size_t>(moveUp) - 1]);
    form::label(e.clips.empty() ? tr("Clips") : "");
    if (ImGui::BeginCombo("##addclip", tr("+ Add clip from assets/"), ImGuiComboFlags_HeightLarge)) {
        static char clipFilter[64] = {};
        ImGui::InputTextWithHint("##cf", tr("Filter"), clipFilter, sizeof(clipFilter));
        for (const std::string& f : m_clipFiles) {
            if (clipFilter[0] && f.find(clipFilter) == std::string::npos) continue;
            if (ImGui::Selectable(f.c_str())) e.clips.push_back({f, {}});
        }
        if (m_clipFiles.empty()) ImGui::TextDisabled(tr("No .wav or .ogg files under assets/"));
        ImGui::EndCombo();
    }

    // ---- Volume/pitch: the value, then its +/- random beside it
    form::section(tr("Volume and pitch"));
    const auto valueAndRandom = [&](const char* name, const char* id, float* value, float lo, float hi, ImGuiSliderFlags flags, const char* randomId,
                                    float* random) {
        const float width = form::label(name);
        const float randomWidth = std::min(110.0f * form::dpi(), width * 0.38f);
        ImGui::SetNextItemWidth(width - randomWidth - ImGui::GetStyle().ItemSpacing.x);
        form::slider(id, value, lo, hi, "%.2f", flags);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(randomWidth);
        ImGui::DragFloat(randomId, random, 0.005f, 0.0f, 0.5f, "\xC2\xB1 %.2f"); // U+00B1 plus-minus
        ImGui::SetItemTooltip("%s", tr("+/- random"));
    };
    valueAndRandom(tr("Volume"), "##volume", &e.volume, 0.0f, 2.0f, 0, "##v", &e.volumeRandom);
    valueAndRandom(tr("Pitch"), "##pitch", &e.pitch, 0.25f, 4.0f, ImGuiSliderFlags_Logarithmic, "##p", &e.pitchRandom);

    // ---- Parameters and curves
    form::section(tr("Parameter"));
    char param[64];
    std::snprintf(param, sizeof(param), "%s", e.param.c_str());
    form::label(tr("Name"));
    if (ImGui::InputTextWithHint("##param", tr("e.g. speed"), param, sizeof(param))) e.param = param;
    ImGui::SetItemTooltip(tr("No parameter: the curves below are not used. Game code passes it as {{\"name\", value}}."));
    form::label(tr("Range"));
    ImGui::DragFloatRange2("##range", &e.paramMin, &e.paramMax, 0.05f);
    const float lo = std::min(e.paramMin, e.paramMax), hi = std::max(e.paramMin, e.paramMax);
    const float t = (e.param.empty() || hi == lo) ? 0.0f : std::clamp((m_param - e.paramMin) / (e.paramMax - e.paramMin), 0.0f, 1.0f);
    if (!e.param.empty()) {
        ImGui::Text(tr("Volume curve (%.2f -> %.2f)"), e.volumeAtMin, e.volumeAtMax);
        curveEditor("vol", e.volumeAtMin, e.volumeAtMax, 0.0f, 2.0f, t, "%.2f");
        ImGui::Text(tr("Pitch curve (%.2f -> %.2f)"), e.pitchAtMin, e.pitchAtMax);
        curveEditor("pitch", e.pitchAtMin, e.pitchAtMax, 0.25f, 2.0f, t, "%.2f");
        ImGui::Text(tr("Low-pass curve (%.0f -> %.0f Hz, 0 = off)"), e.lowpassAtMin, e.lowpassAtMax);
        curveEditor("lpf", e.lowpassAtMin, e.lowpassAtMax, 0.0f, 20000.0f, t, "%.0f Hz");
    }

    // ---- 3D
    form::section("3D");
    form::label("");
    checkbox(tr("Positioned in the world"), &e.spatial);
    if (e.spatial) {
        form::label(tr("Distance (full, silent)"));
        ImGui::DragFloatRange2("##distance", &e.minDistance, &e.maxDistance, 0.1f, 0.0f, 1000.0f, "%.1f m", "%.1f m");
        attenuationPlot(e.minDistance, e.maxDistance, m_distance);
        const char* occlusionTip = tr("The game checks a line from the listener to the sound; fully blocked uses these values.");
        form::label(tr("Behind a wall: volume"), occlusionTip);
        form::slider("##occlusionVolume", &e.occlusionVolume, 0.0f, 1.0f, "%.2f");
        form::label(tr("Behind a wall: low-pass"), occlusionTip);
        form::slider("##occlusionLowpass", &e.occlusionLowpass, 0.0f, 20000.0f, e.occlusionLowpass > 0.0f ? tr("%.0f Hz") : tr("off"),
                     ImGuiSliderFlags_Logarithmic);
    }

    // ---- Playback
    form::section(tr("Playback"));
    form::label(tr("Bus"));
    if (ImGui::BeginCombo("##bus", e.bus.c_str())) {
        for (const char* b : kStandardBuses)
            if (std::string(b) != "master" && ImGui::Selectable(b, e.bus == b)) e.bus = b;
        for (const BusDef& b : m_file.buses)
            if (ImGui::Selectable(b.name.c_str(), e.bus == b.name)) e.bus = b.name;
        ImGui::EndCombo();
    }
    if (!knownBus(m_file, e.bus)) {
        form::label("");
        ImGui::TextColored(mkkit::warning(), tr("not defined (made under master)"));
    }
    form::label("");
    checkbox(tr("Loop"), &e.loop);
    ImGui::SameLine();
    checkbox(tr("Stream from disk (music)"), &e.stream);
    int priority = static_cast<int>(e.priority), maxInstances = static_cast<int>(e.maxInstances);
    form::label(tr("Priority"));
    if (form::slider("##priority", &priority, 0, 100)) e.priority = static_cast<uint32_t>(priority);
    form::label(tr("Max at once"));
    if (form::slider("##max", &maxInstances, 1, 32)) e.maxInstances = static_cast<uint32_t>(maxInstances);
    int steal = static_cast<int>(e.steal);
    const char* steals[] = {tr("stop oldest"), tr("stop quietest"), tr("don't play")};
    form::label(tr("When full"));
    if (ImGui::Combo("##steal", &steal, steals, 3)) e.steal = static_cast<Steal>(steal);
    form::label(tr("Cooldown"));
    ImGui::DragFloat("##cooldown", &e.cooldown, 0.01f, 0.0f, 60.0f, "%.2f s");

    // ---- Subtitles
    form::section(tr("Subtitle"));
    char subtitle[96];
    std::snprintf(subtitle, sizeof(subtitle), "%s", e.subtitle.c_str());
    form::label(tr("String key"));
    if (ImGui::InputTextWithHint("##subtitle", tr("e.g. sub.door"), subtitle, sizeof(subtitle))) e.subtitle = subtitle;
    if (!e.subtitle.empty()) {
        form::label(tr("Shown for"));
        ImGui::DragFloat("##shownFor", &e.subtitleSeconds, 0.05f, 0.2f, 30.0f, "%.1f s");
    }

    if (!m_messages.empty()) {
        form::section(tr("While reading sounds.events"));
        for (const ParseMessage& m : m_messages) ImGui::TextDisabled(tr("line %u: %s%s"), m.line, m.error ? tr("error: ") : "", m.text.c_str());
    }
    ImGui::End();
}

namespace {

// Name field that only takes valid, unused names (renaming happens when editing ends)
bool nameField(const char* label, std::string& name, char* buf, size_t size, int& editing, int index, const std::function<bool(const std::string&)>& taken,
               std::string& status) {
    if (editing != index) {
        std::snprintf(buf, size, "%s", name.c_str());
        editing = index;
    }
    form::label(label); // the visible part, before any "##"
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

bool busCombo(const char* label, std::string& bus, const EventFile& file, bool allowNone) {
    bool changed = false;
    if (ImGui::BeginCombo(label, bus.empty() ? tr("(none)") : bus.c_str())) {
        if (allowNone && ImGui::Selectable(tr("(none)"), bus.empty())) {
            bus.clear();
            changed = true;
        }
        for (const char* b : kStandardBuses)
            if (std::string(b) != "master" && ImGui::Selectable(b, bus == b)) {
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

// Windows added after a layout was saved (imgui.ini) open as tabs next to the Event window
void dockWithEvent() {
    if (const ImGuiWindow* event = ImGui::FindWindowByName("###Event"); event && event->DockId) ImGui::SetNextWindowDockID(event->DockId, ImGuiCond_FirstUseEver);
}

} // namespace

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
    if (ImGui::BeginTable("##buses", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(tr("Bus"));
        ImGui::TableSetupColumn(tr("Parent"));
        ImGui::TableSetupColumn(tr("Mix volume"));
        ImGui::TableSetupColumn(tr("Level"));
        ImGui::TableSetupColumn(tr("Effects"));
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
            ImGui::TextUnformatted(b);
            ImGui::TableNextColumn();
            ImGui::TextDisabled(std::string(b) == "master" ? "-" : "master");
            ImGui::TableNextColumn();
            ImGui::TextDisabled("1.00");
            ImGui::TableNextColumn();
            meter(b);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton((std::string(tr("none...")) + "##" + b).c_str())) addBus = b;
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
            if (iconButton(kIconRemove, tr("Remove"), true)) removeAt = static_cast<int>(i);
            ImGui::SameLine();
            ImGui::TextUnformatted(b.name.c_str());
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
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            form::slider("##mix", &b.volume, 0.0f, 1.5f, "%.2f");
            ImGui::TableNextColumn();
            meter(b.name);
            ImGui::TableNextColumn();
            std::string summary = b.reverb ? "reverb" : "";
            if (!b.duckBy.empty()) summary += (summary.empty() ? "" : ", ") + std::string("ducked by ") + b.duckBy;
            if (b.limiter) summary += (summary.empty() ? "" : ", ") + std::string("limiter");
            const BusInfo now = infoOf(b.name);
            if (now.limiter && now.limiterGain < 0.999f) summary += mkkit::format(" (%.1f dB)", static_cast<double>(20.0f * std::log10(std::max(now.limiterGain, 1e-4f))));
            if (now.duck < 0.999f) summary += " (now " + std::to_string(static_cast<int>(now.duck * 100.0f + 0.5f)) + "%)";
            if (ImGui::SmallButton(summary.empty() ? tr("none...") : (summary + "...").c_str())) ImGui::OpenPopup("fx");
            if (ImGui::BeginPopup("fx")) {
                ImGui::Dummy(ImVec2(320.0f * form::dpi(), 0.0f)); // a popup sizes to its content: room for the two columns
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
    ImGui::SetNextItemWidth(160);
    ImGui::InputTextWithHint("##newbus", tr("bus name"), name, sizeof(name));
    ImGui::SetItemTooltip(tr("Standard buses can be added by name to change their mix volume or parent."));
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

// ---------------------------------------------------------------- Preview

void App::drawPreview() {
    bool* open = m_shell.dock.panel("Preview"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconPreview, "Preview").c_str(), open);
    if (!m_audio) {
        ImGui::TextDisabled(tr("No audio output device."));
        ImGui::End();
        return;
    }
    const EventDef* e = (m_selected >= 0 && m_selected < static_cast<int>(m_file.events.size())) ? &m_file.events[static_cast<size_t>(m_selected)] : nullptr;
    if (e && m_previewFor != m_selected) {
        m_previewFor = m_selected;
        m_param = e->paramMin;
    }
    ImGui::BeginDisabled(!e);
    if (iconButton(kIconPlay, tr("Play  (or double-click an event)")) && e) {
        playPreview();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (iconButton(kIconStop, tr("Stop"))) m_mixer.stop(m_preview, 0.1f);
    ImGui::SameLine();
    if (ImGui::Button(tr("Stop all"))) m_mixer.stopAll(); // no glyph of its own: words (engine docs/TOOL_DESIGN.md section 1)
    if (e && !e->param.empty()) {
        const float lo = std::min(e->paramMin, e->paramMax), hi = std::max(e->paramMin, e->paramMax);
        form::label(e->param.c_str());
        if (form::slider("##param", &m_param, lo, hi)) m_mixer.setParam(m_preview, e->param, m_param);
    }
    form::label(tr("Distance"));
    if (form::slider("##distance", &m_distance, 0.0f, 100.0f, "%.1f m")) m_mixer.setPosition(m_preview, {0, 0, m_distance});
    form::label(tr("Occlusion"));
    if (form::slider("##occlusion", &m_occlusion, 0.0f, 1.0f, "%.2f")) m_mixer.setOcclusion(m_preview, m_occlusion);

    const Stats& st = m_mixer.stats();
    form::section(tr("Voices"));
    ImGui::TextDisabled(tr("%u mixed, %u virtual, %.3f ms"), st.realVoices, st.virtualVoices, st.updateMs);
    std::vector<VoiceInfo> voices;
    m_mixer.voices(voices);
    for (const VoiceInfo& v : voices)
        ImGui::Text("%s%s  %.2f  %.1f m", v.event[0] == '\x01' ? utf8Of(pathOf(m_clipPlaying).filename()).c_str() : v.event.c_str(), // the mixer's own event for playFile
                    v.virtualVoice ? tr(" (virtual)") : v.loop ? tr(" (loop)") : "", v.audibility, v.distance);
    form::section(tr("Culled (newest first)"));
    const auto& culls = m_mixer.culls();
    int shown = 0;
    for (auto it = culls.rbegin(); it != culls.rend() && shown < 12; ++it, ++shown) ImGui::TextDisabled("%s  %s", it->event.c_str(), it->reason);
    ImGui::End();
}

// ---------------------------------------------------------------- Music

void App::drawMusic() {
    bool* open = m_shell.dock.panel("Music"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    ImGui::Begin(panelTitle(kIconMusic, "Music").c_str(), open);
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
    // Track list on the left, the selected track on the right
    ImGui::BeginChild("##tracks", ImVec2(160, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX);
    for (int i = 0; i < static_cast<int>(m_file.music.size()); ++i)
        if (ImGui::Selectable(m_file.music[static_cast<size_t>(i)].name.c_str(), i == m_musicSelected)) m_musicSelected = i;
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##track");
    if (m_musicSelected < 0 || m_musicSelected >= static_cast<int>(m_file.music.size())) {
        mkkit::emptyState(tr("Add a track. Game code: ctx.audio.playMusic(\"name\")."));
        ImGui::EndChild();
        ImGui::End();
        return;
    }
    MusicDef& d = m_file.music[static_cast<size_t>(m_musicSelected)];
    std::string error;
    if (nameField((std::string(tr("Name")) + "##music").c_str(), d.name, m_musicRename, sizeof(m_musicRename), m_musicRenaming, m_musicSelected,
                  [&](const std::string& n) { return std::any_of(m_file.music.begin(), m_file.music.end(), [&](const MusicDef& o) { return &o != &d && o.name == n; }); },
                  error))
        notify(error, true);
    form::label("");
    ImGui::TextDisabled(tr("game code: playMusic(\"%s\")"), d.name.c_str());

    form::section(tr("Stems (same length, played together)"));
    int removeAt = -1;
    for (size_t i = 0; i < d.stems.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        char index[16];
        std::snprintf(index, sizeof(index), "%zu", i);
        form::label(index);
        ImGui::AlignTextToFramePadding();
        const bool missing = resolveClip(d.stems[i].name).empty();
        if (missing) ImGui::TextColored(mkkit::danger(), tr("%s (missing)"), d.stems[i].name.c_str());
        else ImGui::Text("%s%s", d.stems[i].name.c_str(), i == 0 ? tr("  (always on)") : "");
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::GetFrameHeight());
        if (iconButton(kIconRemove, tr("Remove"), true)) removeAt = static_cast<int>(i);
        clipWave(d.stems[i].name, 28.0f);
        ImGui::PopID();
    }
    if (removeAt >= 0) d.stems.erase(d.stems.begin() + removeAt);
    form::label(d.stems.empty() ? tr("Stems") : "");
    if (ImGui::BeginCombo("##addstem", tr("+ Add stem from assets/"), ImGuiComboFlags_HeightLarge)) {
        static char stemFilter[64] = {};
        ImGui::InputTextWithHint("##sf", tr("Filter"), stemFilter, sizeof(stemFilter));
        for (const std::string& f : m_clipFiles) {
            if (stemFilter[0] && f.find(stemFilter) == std::string::npos) continue;
            if (ImGui::Selectable(f.c_str())) d.stems.push_back({f, {}});
        }
        ImGui::EndCombo();
    }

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

    form::section(tr("Stem parameter"));
    char param[64];
    std::snprintf(param, sizeof(param), "%s", d.stemParam.c_str());
    form::label(tr("Name"));
    if (ImGui::InputTextWithHint("##stemparam", tr("e.g. tension"), param, sizeof(param))) d.stemParam = param;
    ImGui::SetItemTooltip(tr("No parameter: every stem plays. With one, stems after the first come in one by one as it rises."));
    form::label(tr("Range"));
    ImGui::DragFloatRange2("##stem", &d.paramMin, &d.paramMax, 0.05f);
    form::label(tr("Stem fade"));
    ImGui::DragFloat("##stemfade", &d.stemFade, 0.01f, 0.0f, 10.0f, "%.2f s");

    form::section(tr("Output"));
    form::label(tr("Volume"));
    form::slider("##musicvolume", &d.volume, 0.0f, 2.0f, "%.2f");
    form::label(tr("Bus"));
    busCombo("##musicbus", d.bus, m_file, false);
    form::label("");
    checkbox((std::string(tr("Loop")) + "##music").c_str(), &d.loop);

    if (m_audio) {
        form::section(tr("Preview"));
        if (iconButton(kIconPlay, tr("Play track"))) m_mixer.playMusic(d.name);
        ImGui::SameLine();
        if (iconButton(kIconStop, tr("Stop music"))) m_mixer.stopMusic(0.5f);
        const MusicInfo info = m_mixer.music();
        ImGui::SameLine();
        if (info.track.empty()) ImGui::TextDisabled(tr("not playing"));
        else ImGui::Text(tr("%s  bar %u  beat %.1f%s%s"), info.track.c_str(), info.bar + 1, info.beat + 1.0f, info.next.empty() ? "" : "  -> ", info.next.c_str());
        if (!d.stemParam.empty()) {
            form::label(d.stemParam.c_str());
            if (form::slider("##stemPreview", &m_stemParam, std::min(d.paramMin, d.paramMax), std::max(d.paramMin, d.paramMax)))
                m_mixer.setGlobalParam(d.stemParam, m_stemParam);
        }
        const EventDef* e = (m_selected >= 0 && m_selected < static_cast<int>(m_file.events.size())) ? &m_file.events[static_cast<size_t>(m_selected)] : nullptr;
        ImGui::BeginDisabled(!e);
        if (ImGui::Button(e ? (tr("Stinger: ") + e->name + tr(" on the next beat")).c_str() : tr("Stinger (select an event)"))) m_mixer.stinger(e->name, Quantize::Beat);
        ImGui::SameLine();
        if (ImGui::Button(tr("next bar")) && e) m_mixer.stinger(e->name, Quantize::Bar);
        ImGui::EndDisabled();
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
        ImGui::SameLine(220);
        if (m_audio) {
            bool on = m_mixer.snapshot(s.name);
            if (checkbox(tr("preview"), &on)) m_mixer.setSnapshot(s.name, on);
            ImGui::SameLine();
            ImGui::ProgressBar(weight, ImVec2(80, 0), "");
            ImGui::SameLine();
        }
        if (iconButton(kIconRemove, tr("Delete snapshot"), true)) removeAt = static_cast<int>(i);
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
                const float rest = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x * 2.0f;
                ImGui::SetNextItemWidth(rest * 0.5f);
                form::slider("##volume", &sb.volume, 0.0f, 1.5f, tr("volume %.2f"));
                ImGui::SameLine();
                ImGui::SetNextItemWidth(rest * 0.5f);
                form::slider("##lowpass", &sb.lowpass, 0.0f, 20000.0f, sb.lowpass > 0.0f ? tr("low-pass %.0f Hz") : tr("low-pass off"),
                             ImGuiSliderFlags_Logarithmic);
                ImGui::SameLine();
                if (iconButton(kIconRemove, tr("Remove bus value"), true)) removeBus = static_cast<int>(k);
                ImGui::PopID();
            }
            if (removeBus >= 0) s.buses.erase(s.buses.begin() + removeBus);
            if (iconButton(kIconAdd, tr("Add bus value"), true)) s.buses.push_back({"music", 1.0f, 0.0f});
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
        ImGui::SetItemTooltip(tr("Reverb values come from reverb zones in the scene. Try them here on buses with reverb on (Buses window)."));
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
                    m_selected = static_cast<int>(event - m_file.events.begin());
                    if (play) playPreview();
                } else if (r->music && play) {
                    m_mixer.playMusic(r->name);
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
    m_stateCheck = m_time + 0.5;
    m_liveState.clear();
    for (size_t i = 0; i < m_live.size(); ++i) {
        if (!m_liveOn[i]) continue;
        const HttpResult r = request(m_live[i], "GET", "audio/state", {}, 200);
        if (r.status == 200) {
            m_liveState = r.body;
            m_liveJson = {};
            if (!Json::parse(m_liveState, m_liveJson)) m_liveState.clear();
        }
        break; // state is watched only for the first selected one
    }
}

void App::playInGame(const EventDef& e) {
    std::string body = "event=" + urlEncode(e.name);
    if (!e.param.empty()) body += "&p." + urlEncode(e.param) + "=" + std::to_string(m_param);
    int sent = 0;
    for (size_t i = 0; i < m_live.size(); ++i) {
        if (!m_liveOn[i]) continue;
        if (request(m_live[i], "POST", "audio/play", body).status == 200) ++sent;
    }
    m_liveError = sent ? std::string() : std::string(tr("No running game answered (is it a development build of this project?)"));
}

void App::reloadInGames() {
    for (size_t i = 0; i < m_live.size(); ++i)
        if (m_liveOn[i]) request(m_live[i], "POST", "audio/reload");
}

void App::drawLive() {
    bool* open = m_shell.dock.panel("Live"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconConnect, "Live").c_str(), open);
    if (m_live.empty()) {
        mkkit::emptyState(tr("No running game or editor for this project."));
        ImGui::SetItemTooltip(tr("Run a development build of the game (or the MealKit editor) for this project: it appears here. Saving updates it at once."));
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
    }
    const EventDef* e = (m_selected >= 0 && m_selected < static_cast<int>(m_file.events.size())) ? &m_file.events[static_cast<size_t>(m_selected)] : nullptr;
    const bool dirty = writeEvents(m_file) != m_savedText;
    ImGui::BeginDisabled(!e);
    if (iconButton(kIconLaunch, tr("Play in game")) && e) {
        if (dirty) save(); // the game hears the saved file
        playInGame(*e);
    }
    if (dirty) ImGui::SetItemTooltip("%s\n%s", tr("Play in game"), tr("(saves first)"));
    ImGui::EndDisabled();
    if (!m_liveError.empty()) ImGui::TextColored(mkkit::danger(), "%s", m_liveError.c_str());

    if (!m_liveState.empty()) {
        const Json& j = m_liveJson;
        form::section(tr("Game audio"));
        ImGui::TextDisabled(tr("%d event(s), %d mixed, %d virtual"), static_cast<int>(j["events"].num()), static_cast<int>(j["stats"]["realVoices"].num()),
                            static_cast<int>(j["stats"]["virtualVoices"].num()));
        for (const Json& v : j["voices"].array)
            ImGui::Text("%s%s  %.2f  %.1f m", v["event"].str().c_str(), v["virtual"].flag() ? tr(" (virtual)") : "", v["audibility"].num(), v["distance"].num());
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
