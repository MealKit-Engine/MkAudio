#include "App.h"
#include "EffectEditor.h"
#include "AppShared.h"
#include "Strings.h"
#include "SynthEdit.h"
#ifdef MKAUDIO_TOOL_STEAM
#include "mkaudio/SteamSpatializer.h"
#endif
#ifdef MKAUDIO_TOOL_OPUS
#include "mkaudio/Opus.h"
#endif

#include <mkkit/Style.h>
#include <mkkit/Controls.h>
#include <mkkit/Crash.h>
#include <mkkit/CrashNotice.h>
#include <mkkit/Fonts.h>
#include <mkkit/FuzzyMatch.h>
#include <mkkit/HistoryPanel.h>
#include <mkkit/Form.h>
#include <mkkit/Dialogs.h>
#include <mkkit/KitText.h>
#include <mkkit/Language.h>
#include <mkkit/List.h>
#include <mkkit/StatusBar.h>
#include <mkkit/TextChange.h>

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
#include <iterator>
#include <sstream>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr const char* kEventsFile = "sounds.events"; // relative to assets
constexpr const char* kLayoutMark = "###Layout2"; // a new number lays every saved layout out again
constexpr struct {
    const char *panel, *mark; // closed at first. mark: in imgui.ini, this layout knows it
} kClosed[] = {{"Soundboard", "###Closed1"}, {"Top view", "###Closed1"}, {"Materials", "###Closed2"}, {"Dialogue", "###Closed3"}, {"Recordings", "###Closed3"}};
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

#ifdef MKAUDIO_TOOL_STEAM
// The measured ears of the headphones: of the project, else beside the program
static std::vector<std::filesystem::path> earFiles(const std::string& projectDir) {
    const char* base = SDL_GetBasePath();
    std::vector<std::filesystem::path> out;
    if (!projectDir.empty()) out.push_back(pathOf(projectDir) / "assets" / "hrtf" / "cipic_124.sofa");
    if (base) out.push_back(pathOf(base) / "hrtf" / "cipic_124.sofa");
    return out;
}
#endif

void App::startAudio(const std::string& projectDir) {
    Desc d;
    d.noDevice = mkkit::goldenRun(); // the same window with and without a sound card
    d.streamFromMemory = true; // another program may render over a file while it plays
    d.log = [this](LogLevel, const std::string& text) {
        std::lock_guard<std::mutex> lock(m_pendingMutex); // waveforms are read on another thread
        m_audioLog.push_back(text);
    };
    d.languageOf = [this](const std::string& file) { return m_project.empty() ? std::string() : spokenIn(pathOf(assetsDir()), file); }; // one line can be there only in the fallback
#ifdef MKAUDIO_TOOL_STEAM
    // Without them there are no directions for headphones
    for (const std::filesystem::path& file : earFiles(projectDir)) {
        std::ifstream in(file, std::ios::binary);
        if (!in || d.spatializer) continue;
        d.spatializer = steamSpatializer(std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()));
    }
    m_ears = d.spatializer != nullptr;
#endif
#ifdef MKAUDIO_TOOL_OPUS
    d.decoders = opusDecoders();
#endif
    m_audio = m_mixer.init(d);
    m_cpuOn = false;
    if (!m_audio) {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        m_audioLog.clear(); // the mixer's own words for the same thing
        notify(tr("No audio output device: preview is off"), true);
    }
    m_canHeadphones = m_audio && m_mixer.setHeadphones(true); // whether it can: it stays off until asked for
    if (m_canHeadphones) m_mixer.setHeadphones(false);
}

bool App::init(const std::string& projectDir, const std::string& userDir) {
    m_userDir = userDir;
    if (!m_userDir.empty()) clearHeard();
    buildCommands(userDir);
    mkkit::loadLanguage();
    if (!languageOverride.empty()) setLanguage(languageOverride);
    startAudio(projectDir);
    m_remember = !userDir.empty();
    m_icons.setRenderer(renderer);
    m_picker.icon = [this](const mkcontract::ProjectInfo& p) { return m_icons.get(p); };
    m_picker.iconFont = iconFont;
    m_picker.self = "MkAudio";
    m_picker.launch = [this](const std::string& name, const std::vector<std::string>& args) {
        std::string error;
        if (!mkkit::launch(args, error)) notify(trf("Cannot start %s: %s", name.c_str(), error.c_str()), true);
    };
    loadVoicePrograms();
    if (!projectDir.empty()) openProject(projectDir);
    return true;
}

void App::shutdown() {
    m_recovery.close();
    m_livePreview.stop(); // the games go back to the saved file
    stopCallbacks();
    stopVoices();
    dropSession();
    m_cpuShown = false;
    updateProfiling();
    flushSwitches();
    m_clipThumbs.reset();
    m_mixer.shutdown();
    discard(m_encodedFile); // now that nothing has them open
    discard(m_synthFile);
    m_icons.clear();
}

bool App::dirty() const { return !m_project.empty() && (m_texts != m_savedTexts || writeEvents(m_file) != m_savedText); }

bool App::broken(const EventDef& e) const {
    bool any = synthCount(e) > 0, missing = false;
    const auto other = [&](const ClipRef& c) { // "event:" clips: the event has to be there
        if (!isEventClip(c)) return;
        any = true;
        missing = missing || std::none_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == c.name.substr(kEventClip.size()); });
    };
    for (const ClipRef& c : e.clips) other(c);
    for (const NodeDef& n : e.nodes) {
        other(n.clip);
        for (const ClipRef& c : n.clips) other(c);
    }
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
    if (dirty() || sessionUnsaved()) m_nextProject = dir; // drawUnsavedDialog
    else openProject(std::string(dir));
}

std::string App::title() const {
    if (m_project.empty()) return "MkAudio";
    return std::string(dirty() ? "* " : "") + utf8Of(pathOf(m_project).filename()) + " - MkAudio";
}

void App::select(const std::string& event) {
    for (size_t i = 0; i < m_file.events.size(); ++i)
        if (m_file.events[i].name == event) selectEvent(static_cast<int>(i));
}

bool App::openProject(const std::string& dir) {
    const std::filesystem::path root = pathOf(dir);
    std::error_code ec;
    if (!std::filesystem::is_directory(root / "assets", ec)) {
        if (std::filesystem::is_directory(root, ec)) m_startHere = dir; // a new folder: ask before writing in it
        else notify(trf("Not a MealKit project (no assets folder): %s", dir.c_str()), true);
        return false;
    }
    m_mixer.stopAll();
    m_mixer.stopMusic(0.1f);
    dropSession();
    m_cpuShown = false;
    updateProfiling();
    flushSwitches(); // the other project has other games
    m_banksOff.clear();
    m_encoded = {};
    m_synthShown.clear();
    m_synthAsk = m_pedalOn = false;
    m_synthOut = {};
    m_pedalFor.clear();
    m_settingsRead = 0.0;
#ifdef MKAUDIO_TOOL_STEAM
    if (const std::vector<std::filesystem::path> files = earFiles(dir); m_audio && !m_ears && std::any_of(files.begin(), files.end(), [](const auto& f) { std::error_code no; return std::filesystem::exists(f, no); })) {
        // The mixer takes them only when it starts. Two workers read through it
        if (m_waveJob.valid()) m_waveJob.wait();
        if (m_fineJob.valid()) m_fineJob.wait();
        stopCallbacks();
        m_clipThumbs.reset();
        m_mixer.shutdown();
        startAudio(dir);
        m_headphones = false;
        m_appliedText.clear();
        m_spectrumOf.clear();
        m_heard = {};
        m_heardRows.clear();
        if (m_audio) m_mixer.setReverb(m_reverb, 0.0f);
    }
#endif
    m_sound = m_music = {};
    m_musicTry = {};
    m_wall.clear();
    m_surfaces.clear();
    m_musicParams.clear();
    m_sectionShown.clear();
    m_playlistShown.clear();
    m_soundFor = -1;
    m_project = utf8Of(std::filesystem::absolute(root, ec));
    mkkit::crashInfo("project", m_project);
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
    m_callbacks.clear();
    stopVoices();
    m_texts.clear();
    m_savedTexts.clear();
    m_textBase.clear();
    m_textsAsked.clear();
    m_import.reset();
    m_voiceLanguage.clear();
    m_ifFor.clear();
    m_sayGiven.clear();
    refreshVoices();
    load();
    m_recovery.open(m_userDir, m_project);
    scanClips();
    refreshLive(true);
    return true;
}

std::string App::assetsDir() const { return utf8Of(pathOf(m_project) / "assets"); }
std::string App::eventsPath() const { return utf8Of(pathOf(m_project) / "assets" / kEventsFile); }

std::string App::resolveClip(const std::string& name) const { return resolveVoice(pathOf(m_project) / "assets", name, m_voiceLanguage, m_voiceFallback); }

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
        if (mkkit::goldenRun()) m_waveJob.wait();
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
        m_clipFiles.push_back(withoutLanguage(rel)); // as events name it
    }
    std::sort(m_clipFiles.begin(), m_clipFiles.end());
    m_clipFiles.erase(std::unique(m_clipFiles.begin(), m_clipFiles.end()), m_clipFiles.end());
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
    m_texts = m_savedTexts;
    foldTexts();
    m_lastSnapshot = stateText();
    m_lastEvents = m_savedEvents = m_file.events;
    m_manyEdit.reset();
    m_livePreview.saved();
    m_renaming = -1;
    m_presetEdit.reset();
    showAgain(shown);
    if (m_selected < 0 && !m_file.events.empty()) m_selected = 0;
    if (m_musicSelected < 0 && !m_file.music.empty()) m_musicSelected = 0;
    applyToMixer();
    if (m_import) planAgain();
    return true;
}

bool App::save(bool overTexts) {
    if (m_project.empty() || (!overTexts && !saveTexts(false))) return false;
    if (!saveEventFile(eventsPath(), m_file)) {
        notify(trf("Cannot write %s", eventsPath().c_str()), true);
        return false;
    }
    std::error_code ec;
    m_savedText = writeEvents(m_file);
    m_fileTime = std::filesystem::last_write_time(pathOf(eventsPath()), ec);
    m_externalChange = false;
    m_savedEvents = m_file.events;
    const std::vector<std::string> texts = textFiles();
    if (!saveTexts(true)) return false;
    notify(m_compare && m_compare->showA ? trf("Saved assets/sounds.events, with version B of %s", m_compare->event.c_str()) : texts.empty() ? std::string(tr("Saved assets/sounds.events")) : trf("Saved assets/sounds.events and %d file(s) in assets/strings", static_cast<int>(texts.size())));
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

void App::drawAssetRename() {
    using Kind = mkkit::AssetRename::Result::Kind;
    if (!m_assetRename.isOpen()) return;
    const auto result = m_assetRename.draw(dirty() || sessionUnsaved(), iconFont);
    if (result.kind == Kind::Renamed) {
        notify(mkkit::AssetRename::sentence(result.done));
        assetsRenamed();
    } else if (result.kind == Kind::Open && result.use.file != std::string("assets/") + kEventsFile) {
        if (std::string error; !mkkit::openFile(m_project, result.use.file, error)) notify(trf("Cannot open %s: %s", result.use.file.c_str(), error.c_str()), true);
    }
}

void App::undoAssetRename() {
    mkcontract::AssetRename done;
    std::string notice;
    const bool ok = mkkit::AssetRename::undo(m_project, done, notice);
    notify(notice, !ok);
    if (ok) assetsRenamed();
}

void App::assetsRenamed() {
    stopAll();
    m_history.clear(); // the steps before have the old name
    scanClips();
    load(false);
}

void App::checkExternalChange() {
    if (m_project.empty() || m_time < m_fileCheck) return;
    m_fileCheck = m_time + 0.5;
    std::error_code ec;
    const auto t = std::filesystem::last_write_time(pathOf(eventsPath()), ec);
    if (ec || t == m_fileTime) return;
    if (!dirty()) load(true); // if nothing was edited, just reread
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
    for (const EventDef& e : resolved.events)
        if (!m_banksOff.contains(e.bank)) m_mixer.loadBank(e.bank); // here every event is heard as if its bank were loaded
    m_mixer.setBuses(resolved.buses);
    addRowEvents(resolved.events);
    m_mixer.setEvents(resolved.events);
    m_mixer.setSnapshots(resolved.snapshots);
    m_mixer.setMusic(resolved.music);
}

void App::snapshot() {
    if (ImGui::IsAnyItemActive()) return; // only once while dragging (on release)
    const std::string text = stateText();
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

void App::drawHistory() {
    const auto names = [this] {
        return m_history.names(m_lastSnapshot, [](const std::string& before, const std::string& after) {
            return mkkit::describeTextChange(before, after, {"event", "preset", "mixbus", "snapshot", "music"});
        });
    };
    for (int n = mkkit::historyPanel(m_shell.dock, "Events", m_history.steps(true), names); n != 0; n += n < 0 ? 1 : -1) undo(n > 0);
}

void App::showCrash(const std::string& report) { mkkit::crashNotice(m_notices, "MkAudio", report); }

void App::undo(bool redo) {
    const std::string now = m_lastSnapshot;
    if (!m_history.step(!redo, m_lastSnapshot)) return;
    Shown shown = shownNow();
    for (const Renamed& r : m_versions.step(now, m_lastSnapshot)) {
        followRename(r.from, r.to);
        if (shown.event == r.from) shown.event = r.to;
    }
    parseEvents(m_lastSnapshot, m_file);
    m_texts = readNote(m_lastSnapshot);
    foldTexts();
    m_ifFor.clear();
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
    if (std::string answer; m_dialog.take(answer) && m_dialogThen) std::exchange(m_dialogThen, nullptr)(answer);
    if (const std::string why = m_dialog.takeProblem(); !why.empty()) notify(trf("Cannot open the file dialog: %s", why.c_str()), true);
    if (std::vector<std::string> files; m_importDialog.take(files)) importClips(files);
    if (const std::string why = m_importDialog.takeProblem(); !why.empty()) notify(trf("Cannot open the file dialog: %s", why.c_str()), true);
    {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        for (const std::string& text : m_audioLog) notify(trf("Audio: %s", text.c_str()), true);
        m_audioLog.clear();
    }
    if (m_audio) {
        updatePlaces();
        updateBoard();
        m_mixer.update(dt);
        updateDecks();
    }
    updateSwitches();
    updateSession();
    updateEncoded();
    updateSynths();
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
    if (std::exchange(m_voicesShown, false) && m_time - m_voicesRead > 2.0) refreshVoices();
    updateRecordings();
    if (!m_project.empty()) updateVoices();
    if (!m_project.empty()) watchClips();
    updateDrops();
    sampleProfile();
    if (languageOverride.empty()) mkkit::followLanguage(); // MkManager or another Mk tool changed the suite language

    m_shell.frame([this](const char* query, const mkkit::Palette::Add& add) { paletteItems(query, add); });

    drawMenu();
    if (!m_project.empty()) drawStatusBar(); // before the dock space: it takes its height off the work area
    const ImGuiID dock = m_shell.dock.overViewport(0, ImGuiDockNodeFlags_PassthruCentralNode);
    if (m_project.empty()) {
        drawStart();
    } else {
        if (!m_layoutDone || m_resetLayout) layoutDocks(dock);
        drawEventList();
        drawHistory();
        drawAssets();
        drawEventEditor();
        drawTimeline();
        drawBuses();
        drawMusic();
        drawMix();
        if (const auto op = std::exchange(m_busOp, nullptr)) op();
        drawTopView();
        drawMaterials();
        drawDialogue();
        drawRecordings();
        drawSoundboard();
        keepBoards();
        m_spectrumShown = false;
        drawLoudness();
        if (const std::string of = m_spectrumShown ? m_spectrumBus : std::string(); m_audio && of != m_spectrumOf) m_mixer.setSpectrum(m_spectrumOf = of);
        m_cpuShown = false;
        drawProfiler();
        if (const bool on = m_audio && m_cpuShown && !m_profileGame; on != m_cpuOn) m_mixer.setProfiling(m_cpuOn = on);
        updateProfiling();
        drawProblems();
        drawLive();
        drawPreview(); // last: a new window takes the focus, and in the strip at the bottom that would bring its tab to the front
        updateCallbacks();
        if ((m_line.drag == LineDrag::From || m_line.drag == LineDrag::To) && m_sound.active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_holdApply = true;
        settlePreset();
        settleMany();
        applyAudition();
        applyToMixer();
        applyOutput();
        keepUnsaved();
        snapshot();
        updateLivePreview();
    }
    drawStartHereDialog();
    drawTextsDialog();
    drawAssetRename();
    drawUnsavedDialog();
    drawDropDialog();
    drawUses();
    if (!m_project.empty()) drawImportDialog(), drawVoicePrograms(), drawSynthDialog();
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
    for (const auto& c : kClosed)
        if (!ImGui::FindWindowSettingsByID(ImHashStr(c.mark))) m_shell.dock.close(c.panel);
    for (const auto& c : kClosed) {
        if (ImGui::FindWindowSettingsByID(ImHashStr(c.mark))) continue;
        ImGui::CreateNewWindowSettings(c.mark);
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
    for (const auto& c : kClosed) m_shell.dock.close(c.panel);
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockspace, ImGui::GetMainViewport()->WorkSize);
    // Pick and hear on the left, edit in the middle, watch the mix below it
    ImGuiID left = 0, center = 0, leftBottom = 0, bottom = 0;
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Left, 0.25f, &left, &center);
    ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.39f, &leftBottom, &left);
    ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.28f, &bottom, &center);
    ImGui::DockBuilderDockWindow("###Events", left);
    ImGui::DockBuilderDockWindow("###Assets", left);
    ImGui::DockBuilderDockWindow("###History", left);
    ImGui::DockBuilderDockWindow("###Preview", leftBottom);
    for (const char* name : {"###Event", "###Music", "###Mix", "###Top view", "###Materials", "###Dialogue", "###Recordings"}) ImGui::DockBuilderDockWindow(name, center);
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
    const auto playable = [this] { return m_audio && (m_sessionFocused || eventSelected() || m_sound.active || (m_musicFocused && m_musicSelected >= 0)); };
    using namespace mkkit::keys;
    m_assets.iconFont = iconFont;
    m_assets.extensions = {".wav", ".ogg"};
    m_assets.menu = [this](const mkkit::AssetFile& f) { m_assetRename.menuItems(m_project, f.path, iconFont); };
    m_shell.help = {.page = "manual/sound.html", .section = "mkaudio", .panels = {}, .about = "MkAudio " MKAUDIO_VERSION};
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
        {.name = trn("Write name header..."), .enabled = project, .run = [this] { headerDialog(); }, .section = trn("File")},
        {.name = trn("Import table..."), .enabled = project, .run = [this] { askFile(FileAsk::ImportTable); }, .section = trn("Dialogue")},
        {.name = trn("Export table..."), .enabled = project, .run = [this] { askFile(FileAsk::ExportTable); }, .section = trn("Dialogue")},
        {.name = trn("Voice program..."), .enabled = project, .run = [this] { m_programsAsked = true; }, .section = trn("Dialogue")},
        {.name = trn("Quit"), .run = [this] { requestQuit(); }, .section = trn("File")},
        {.name = trn("Undo"), .chord = kUndo, .enabled = [this] { return m_history.canStep(true); }, .run = [this] { undo(false); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("Redo"), .chord = kRedo, .chord2 = kRedoAlt, .enabled = [this] { return m_history.canStep(false); }, .run = [this] { undo(true); },
         .section = trn("Edit"), .flags = mkkit::kRepeat},
        {.name = trn("New event"), .chord = kNew, .enabled = project, .run = [this] { newEvent(); }, .section = trn("Edit")},
        {.name = trn("Duplicate event"), .chord = kDuplicate, .enabled = eventShown, .run = [this] { duplicateEvent(); }, .section = trn("Edit")},
        {.name = trn("Copy events"), .chord = ImGuiMod_Ctrl | ImGuiKey_C, .enabled = eventShown, .run = [this] { copyPicked(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Paste events"), .chord = ImGuiMod_Ctrl | ImGuiKey_V, .enabled = project, .run = [this] { pasteCopied(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Delete event"), .chord = kDelete, .enabled = eventShown, .run = [this] { deleteEvent(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Select all events"), .chord = ImGuiMod_Ctrl | ImGuiKey_A, .enabled = project, .run = [this] { selectAllEvents(); }, .section = trn("Edit"),
         .keysApply = [this] { return m_eventsFocused; }},
        {.name = trn("Switch between A and B"), .chord = ImGuiKey_GraveAccent, .enabled = [this] { return m_compare.has_value(); }, .run = [this] { switchCompare(); },
         .section = trn("Play")},
        {.name = trn("Hear everything again"), .enabled = [this] { return !m_audition.empty(); }, .run = [this] { m_audition = {}; }, .section = trn("Play")},
        {.name = trn("Add marker at the playhead"), .chord = ImGuiKey_M, .enabled = [this] { return canAddMarker(); }, .run = [this] { addMarkerAtPlayhead(); },
         .section = trn("Edit"), .keysApply = noPopup},
        {.name = trn("Rescan Clips"), .enabled = project, .run = [this] { scanClips(); }, .section = trn("Edit")},
        {.name = trn("Undo asset rename"), .enabled = [this] { return !m_project.empty() && !dirty() && !sessionUnsaved(); }, .run = [this] { undoAssetRename(); },
         .section = trn("Edit")},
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
        window(trn("Materials")),
        window(trn("Dialogue")),
        window(trn("Recordings")),
        window(trn("Loudness")),
        window(trn("Profiler")),
        window(trn("Problems")),
        window(trn("Live")),
        window(trn("History")),
        window(trn("Assets")),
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
    askForFile([this](const std::string& folder) { requestProject(folder); });
    m_dialog.openFolder(window, m_project);
}

void App::askForFile(std::function<void(const std::string&)> then) {
    if (!m_dialog.isOpen()) m_dialogThen = std::move(then); // its answer is still for the one before
}

void App::drawAssets() {
    bool* open = m_shell.dock.panel("Assets");
    if (!open) return;
    m_shell.dock.firstBeside("Events");
    m_assets.project = m_project;
    if (!m_clipThumbs) {
        m_clipThumbs.emplace();
        // A clip's picture is its waveform
        m_clipThumbs->decode = [this](const std::string& file, mkkit::Pixels& out) {
            std::vector<float> peaks;
            double seconds = 0.0;
            constexpr int kBars = 48, kWidth = kBars * 4, kHeight = 128;
            if (!m_mixer.peaks(file, kBars, peaks, seconds) || peaks.size() < kBars) return false;
            out.width = kWidth, out.height = kHeight;
            out.rgba.assign(static_cast<size_t>(kWidth) * kHeight * 4, 0);
            for (int bar = 0; bar < kBars; ++bar) {
                const int half = std::max(1, static_cast<int>(peaks[static_cast<size_t>(bar)] * (kHeight / 2 - 2)));
                for (int y = kHeight / 2 - half; y < kHeight / 2 + half; ++y)
                    for (int x = bar * 4; x < bar * 4 + 3; ++x) {
                        unsigned char* p = &out.rgba[(static_cast<size_t>(y) * kWidth + static_cast<size_t>(x)) * 4];
                        p[0] = p[1] = p[2] = 140, p[3] = 255;
                    }
            }
            return true;
        };
        m_assets.thumbnail = [this](const std::string& file, ImVec2& size) { return m_clipThumbs ? m_clipThumbs->get(file, &size) : ImTextureRef(); };
        m_assets.note = [this](const mkkit::AssetFile& f) {
            const Wave* w = waveOf(assetsDir() + "/" + f.path);
            return w && w->seconds > 0.0 ? mkkit::format("%.2f s", w->seconds) : std::string();
        };
    }
    if (ImGui::Begin(panelTitle(nullptr, "Assets").c_str(), open, ImGuiWindowFlags_NoFocusOnAppearing)) {
        if (const auto r = m_assets.draw(); r.opened && m_audio) playClip(assetsDir() + "/" + r.opened->path, 0.0);
    }
    ImGui::End();
    // Let go over a panel, not on a field that takes files itself: the same as files from the file manager
    const ImGuiPayload* dragged = ImGui::GetDragDropPayload();
    if (!dragged || !dragged->IsDataType(mkkit::kAssetPayload) || !ImGui::IsMouseReleased(ImGuiMouseButton_Left) || ImGui::GetCurrentContext()->DragDropAcceptIdPrev) return;
    if (dropPlace(true) == DropPlace::None) return;
    m_dropped = {assetsDir() + "/" + std::string(static_cast<const char*>(dragged->Data), static_cast<size_t>(dragged->DataSize))};
    m_dropFrames = 2;
}

void App::newEvent(NewKind kind) {
    EventDef e;
    int n = 1;
    do e.name = "event" + std::to_string(n++);
    while (std::any_of(m_file.events.begin(), m_file.events.end(), [&](const EventDef& o) { return o.name == e.name; }));
    switch (kind) {
    case NewKind::OneShot: break;
    case NewKind::RandomShot:
        e.volumeRandom = 0.1f, e.pitchRandom = 0.08f;
        break;
    case NewKind::Loop:
        e.loop = true, e.fadeIn = 1.0f, e.fadeOut = 1.0f, e.maxInstances = 1;
        if (knownBus(m_file, "ambience")) e.bus = "ambience";
        break;
    case NewKind::Footstep:
        e.volumeRandom = 0.15f, e.pitchRandom = 0.1f, e.maxInstances = 4, e.cooldown = 0.05f, e.minDistance = 1.0f, e.maxDistance = 20.0f;
        break;
    }
    m_file.events.push_back(e);
    selectEvent(static_cast<int>(m_file.events.size()) - 1);
    m_filter[0] = 0; // a search would hide it
    m_revealEvent = m_focusName = true;
    m_renaming = -1;
    m_shell.dock.show("Event");
}

void App::drawNewEventMenu() {
    const auto item = [this](const char* name, const char* about, NewKind kind) {
        if (ImGui::MenuItem(name)) m_after = [this, kind] { newEvent(kind); };
        ImGui::SetItemTooltip("%s", about);
    };
    item(tr("One-shot"), tr("Plays once, as a click or a hit"), NewKind::OneShot);
    item(tr("Random one-shot"), tr("A little different each time: add a few clips"), NewKind::RandomShot);
    item(tr("Loop or ambience"), tr("Goes round until the game stops it, with fades"), NewKind::Loop);
    item(tr("Footstep"), tr("Varies in volume and pitch, not too many at once"), NewKind::Footstep);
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

void App::copyPicked() {
    std::vector<std::string> names;
    for (const int i : pickedEvents()) names.push_back(m_file.events[static_cast<size_t>(i)].name);
    if (names.empty()) return;
    ImGui::SetClipboardText(copyEvents(m_file, names, m_project).c_str());
    notify(trf("Copied %d event(s): paste them here or into another project", static_cast<int>(names.size())));
}

void App::pasteCopied() {
    const char* text = ImGui::GetClipboardText();
    Pasted pasted;
    if (!text || !pasteEvents(m_file, text, pathOf(assetsDir()), pasted)) {
        notify(tr("The clipboard has no copied events"), true);
        return;
    }
    scanClips();
    m_filter[0] = 0;
    select(pasted.events.back());
    m_also.assign(pasted.events.begin(), pasted.events.end() - 1);
    m_revealEvent = true;
    notify(trf("Pasted %d event(s), %d clip file(s) copied", static_cast<int>(pasted.events.size()), pasted.clipsCopied));
    const auto list = [](const std::vector<std::string>& names) {
        std::string out;
        for (size_t i = 0; i < names.size() && i < 4; ++i) out += (i ? ", " : "") + names[i];
        return names.size() > 4 ? out + ", ..." : out;
    };
    if (!pasted.missing.empty()) m_notices.warn(trf("Clip files not found, so not copied: %s", list(pasted.missing).c_str()));
    if (!pasted.different.empty()) m_notices.warn(trf("This project has other files of these names, which are kept: %s", list(pasted.different).c_str()));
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
        c.menuItem("Write name header...");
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
        c.menuItem("Copy events");
        c.menuItem("Paste events");
        c.menuItem("Delete event");
        c.menuItem("Select all events");
        ImGui::Separator();
        c.menuItem("Add marker at the playhead");
        c.menuItem("Rescan Clips");
        c.menuItem("Undo asset rename");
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
    if (ImGui::BeginMenu(tr("Dialogue"), !m_project.empty())) {
        c.menuItem("Import table...");
        c.menuItem("Export table...");
        ImGui::Separator();
        c.menuItem("Recordings");
        c.menuItem("Voice program...");
        ImGui::Separator();
        if (ImGui::BeginMenu(tr("Preview language"), !m_languages.empty())) {
            std::string picked;
            for (const std::string& l : m_languages)
                if (ImGui::MenuItem(l.c_str(), nullptr, l == m_voiceLanguage)) picked = l;
            if (!picked.empty()) setVoiceLanguage(picked);
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("View"))) {
        c.menuItem("Command Palette");
        c.menuItem("Keyboard Shortcuts");
        ImGui::Separator();
        m_shell.panelItems({"Events", "Event", "Preview", "Timeline", "Buses", "Music", "Mix", "Soundboard", "Top view", "Materials", "Dialogue", "Recordings", "Loudness", "Profiler", "Problems", "Live", "History", "Assets"});
        ImGui::Separator();
        c.menuItem("Maximize Panel", m_shell.dock.maximized());
        c.menuItem("Reset layout");
        m_shell.viewItems();
        ImGui::EndMenu();
    }
    m_shell.helpMenu();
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
            else mkkit::emptyState(tr("Make a sound event with New event, or drop .wav, .ogg, .mp3 or .flac files on the window."));
        } else {
            form::section(tr("While reading sounds.events"));
            for (const ParseMessage& m : m_messages) ImGui::TextDisabled(tr("line %u: %s%s"), m.line, m.error ? tr("error: ") : "", m.text.c_str());
        }
        ImGui::End();
        return;
    }

    // Every row below is "name | control" (mkkit/Form.h). The name and the play buttons stay at the top; under them a wide panel puts the settings
    // of the sound beside its clips, and each side scrolls on its own
    const float d = form::dpi();
    const auto messages = [this] {
        if (m_messages.empty()) return;
        form::section(tr("While reading sounds.events"));
        for (const ParseMessage& m : m_messages) ImGui::TextDisabled(tr("line %u: %s%s"), m.line, m.error ? tr("error: ") : "", m.text.c_str());
    };
    const auto draw = [&](EventDef& e) {
        drawEventHeader(e);
        const float gap = 24.0f * d, width = ImGui::GetContentRegionAvail().x;
        if (width >= 720.0f * d) {
            ImGui::BeginChild("##sound", ImVec2(std::floor((width - gap) * 0.5f), 0.0f));
            drawEventSound(e);
            messages();
            ImGui::EndChild();
            ImGui::SameLine(0.0f, gap);
            ImGui::BeginChild("##rules");
            drawEventRules(e);
            ImGui::EndChild();
        } else {
            ImGui::BeginChild("##both");
            drawEventSound(e);
            drawEventRules(e);
            messages();
            ImGui::EndChild();
        }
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
    m_base = nullptr;
    if (const auto after = std::exchange(m_after, nullptr)) after();
    ImGui::End();
}

// Play and stop, the name, and the versions: above what scrolls
void App::drawEventHeader(EventDef& e) {
    const bool preset = presetShown(); // e is a copy then (editPreset)
    if (const int shown = preset ? -2 - m_presetSelected : m_selected; m_renaming != shown) {
        std::snprintf(m_rename, sizeof(m_rename), "%s", e.name.c_str());
        m_renaming = shown;
    }
    const bool many = !m_others.empty();
    ImGui::BeginDisabled(!m_audio || !eventSelected());
    if (iconButton(kIconPlay, tr("Play from the start"))) playEvent(0.0);
    ImGui::SameLine();
    if (iconButton(kIconStop, tr("Stop"))) stopAll();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (many) {
        std::string names = e.name;
        for (const EventDef* o : m_others) names += "\n" + o->name;
        ImGui::AlignTextToFramePadding();
        form::fitText(trf("%d events: changes go to all", static_cast<int>(m_others.size()) + 1).c_str(), ImGui::GetContentRegionAvail().x);
        ImGui::SetItemTooltip("%s", names.c_str());
    } else {
        const float buttons = preset ? 0.0f : (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x) * 2.0f;
        ImGui::SetNextItemWidth(std::min(360.0f * form::dpi(), ImGui::GetContentRegionAvail().x - buttons));
        ImGui::BeginDisabled(!preset && showsA());
        if (!preset && std::exchange(m_focusName, false)) ImGui::SetKeyboardFocusHere();
        if (ImGui::InputText("##name", m_rename, sizeof(m_rename), ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit()) {
            const std::string name = m_rename;
            const std::vector<EventDef>& all = preset ? m_file.presets : m_file.events;
            const bool taken = name != e.name && std::any_of(all.begin(), all.end(), [&](const EventDef& o) { return o.name == name; });
            if (validName(name) && !taken) {
                if (preset) {
                    e.name = name;
                } else if (name != e.name) {
                    if (askRename(UseKind::Event, e.name, name)) {
                        eventRenamed(e.name, name);
                        e.name = name;
                    } // else the dialog renames it
                }
            } else {
                notify(taken ? trf("Name already used: %s", name.c_str()) : std::string(tr("Names use letters, digits, _ - . only")), true);
                std::snprintf(m_rename, sizeof(m_rename), "%s", e.name.c_str());
            }
        }
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", preset ? tr("Events made from it follow a new name") : trf("game code: play(\"%s\")", e.name.c_str()).c_str());
    }
    if (!preset && !many) {
        drawVersionButtons(e);
        drawCompareBar();
    }
    ImGui::Separator();
}

// What it plays: clips, volume and pitch, bus
void App::drawEventSound(EventDef& e) {
    const bool preset = presetShown();
    const bool many = !m_others.empty();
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
        if (field == &EventDef::volume) volumeSlider(id, *value, hi);
        else form::slider(id, value, lo, hi, "%.2f", flags);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(randomWidth);
        if (field == &EventDef::volume) { // a share of the volume
            float percent = *random * 100.0f;
            if (ImGui::DragFloat(randomId, &percent, 0.5f, 0.0f, 50.0f, "\xC2\xB1 %.0f%%")) *random = percent / 100.0f;
        } else {
            ImGui::DragFloat(randomId, random, 0.005f, 0.0f, 0.5f, "\xC2\xB1 %.2f"); // U+00B1 plus-minus
        }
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
    drawEventLoudness(e);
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

    drawSpace(e);

    drawEventParams(e);

    drawEventEffects(e);

    drawEventMarkers(e);

    drawEventActions(e);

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
        drawCompression(e);
    }

    drawLine(e);
    ImGui::EndDisabled();
}

// The project's audio files with a filter; the picked one, or empty. The caller sets the width
std::string App::clipCombo(const char* id, const char* preview) {
    const bool open = ImGui::BeginCombo(id, preview, ImGuiComboFlags_HeightLarge);
    if (!open) {
        std::string dropped;
        return mkkit::acceptAsset(dropped, m_assets.extensions) ? withoutLanguage(dropped) : std::string();
    }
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
        // Hear it, pick it, and how long it is
        ImGui::PushID(f.c_str());
        ImGui::BeginDisabled(!m_audio);
        if (iconButton(kIconPlay, tr("Hear it"), true)) playClip(resolveClip(f), 0.0);
        ImGui::EndDisabled();
        ImGui::SameLine();
        const float length = ImGui::CalcTextSize("000.00 s").x;
        const float room = ImGui::GetContentRegionAvail().x - length - ImGui::GetStyle().ItemSpacing.x;
        if (ImGui::Selectable(f.c_str(), false, 0, ImVec2(std::max(room, ImGui::CalcTextSize(f.c_str()).x), 0.0f))) picked = f;
        if (ImGui::IsItemVisible()) {
            const Wave* w = wave(f);
            if (w && w->seconds > 0.0) {
                ImGui::SameLine();
                ImGui::TextDisabled("%.2f s", w->seconds);
            }
        }
        ImGui::PopID();
    }
    if (m_clipFiles.empty()) ImGui::TextDisabled("%s", tr("No .wav or .ogg files under assets/"));
    // from outside the project: the only other way in was dropping them on the window, which nothing said
    if (m_offerImport) {
        ImGui::Separator();
        if (ImGui::Selectable(tr("Import files from your computer..."))) m_importDialog.openFiles(window, {{tr("Sound files"), "wav;ogg;mp3;flac"}}, true);
    }
    return picked;
}

// Name field that only takes valid, unused names (renaming happens when editing ends)
bool nameField(const char* label, std::string& name, char* buf, size_t size, int& editing, int index, const std::function<bool(const std::string&)>& taken,
               std::string& status, const char* tooltip) {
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

// ---------------------------------------------------------------- Loudness

void App::measureAll() {
    m_measured.clear();
    m_measureQueue.clear();
    m_measuredText = writeEvents(m_file);
    for (const EventDef& e : m_file.events) m_measureQueue.push_back({.name = e.name, .info = {}, .error = {}});
    for (const MusicDef& d : m_file.music)
        if (d.tracks.empty()) m_measureQueue.push_back({.name = d.name, .music = true, .info = {}, .error = {}});
    std::reverse(m_measureQueue.begin(), m_measureQueue.end()); // taken from the back
    m_measureAsked = true;
}

void App::updateMeasures() {
    if (m_measureJob.valid() && mkkit::goldenRun()) m_measureJob.wait();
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
    m_loudnessShown = false;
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
    m_loudnessShown = !ImGui::GetCurrentWindow()->SkipItems;
    if (m_audio) {
        form::section(tr("What plays now"));
        if (!m_output.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(mkkit::warning(), "%s", trf("The output preset %s is off while this shows, since the file is measured without it.", m_output.c_str()).c_str());
            ImGui::PopTextWrapPos();
        }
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
        ImGui::SetItemTooltip("%s", tr("Run a development build of the game (or MkEditor) for this project: it appears here. Saving updates it at once."));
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
// The events with the dialogue texts that aren't written yet, as an undo step holds them
void App::keepUnsaved() {
    const std::string file = std::string("assets/") + kEventsFile;
    const bool ok = m_recovery.update(m_time, [&] {
        std::vector<mkkit::RecoveryFile> files;
        if (dirty()) files.push_back({file, stateText()});
        return files;
    });
    if (!ok) m_notices.warn(mkkit::recoveryWriteProblem());
    if (mkkit::recoveryDialog(m_recovery, iconFont) != mkkit::RecoveryAnswer::Recover) return;
    for (const mkkit::RecoveryFile& f : m_recovery.take()) {
        if (f.path != file) continue;
        const Shown shown = shownNow();
        parseEvents(f.text, m_file);
        m_texts = readNote(f.text);
        foldTexts();
        showAgain(shown);
        if (m_selected < 0 && !m_file.events.empty()) m_selected = 0;
    } // snapshot() makes it one undo step
}

// A folder without assets (a new one, or not a MealKit project): offer to start sounds in it instead of only refusing
void App::drawStartHereDialog() {
    const std::string id = std::string(tr("Start sounds here?")) + "###starthere";
    if (!m_startHere.empty() && !ImGui::IsPopupOpen(id.c_str())) ImGui::OpenPopup(id.c_str());
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(id.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::Text(tr("This folder has no sounds yet: %s"), m_startHere.c_str());
    ImGui::TextUnformatted(tr("MkAudio keeps sounds in the assets folder. Make that folder to start."));
    if (mkkit::actionButton(kIconAdd, tr("Start sounds here"), {.primary = true, .iconFont = iconFont})) {
        const std::string dir = std::exchange(m_startHere, {});
        std::error_code ec;
        std::filesystem::create_directories(pathOf(dir) / "assets", ec);
        if (ec) notify(trf("Cannot write %s", "assets"), true);
        else requestProject(dir);
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Cancel")) || mkkit::cancelPressed()) {
        m_startHere.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void App::drawUnsavedDialog() {
    const bool asked = m_quitAsked || !m_nextProject.empty();
    if (!asked) m_sessionLeave = false;
    if (drawSessionLeave(asked && m_textsAsked.empty())) return;
    if (!asked || !m_textsAsked.empty()) return;
    const auto proceed = [this] {
        if (m_quitAsked) m_quitConfirmed = true;
        else openProject(std::exchange(m_nextProject, std::string()));
    };
    if (!dirty()) {
        proceed();
        return;
    }
    std::vector<std::string> unsaved;
    if (writeEvents(m_file) != m_savedText) unsaved.push_back(std::string("assets/") + kEventsFile);
    for (const std::string& language : textFiles()) unsaved.push_back("assets/strings/" + language + ".txt");
    switch (mkkit::unsavedDialog(unsaved, iconFont)) {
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
