#pragma once

#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"
#include "mkaudio/Mixer.h"

#include <mkkit/ProjectIcons.h>
#include <mkkit/Projects.h>
#include <mkkit/Shell.h>
#include <mkkit/Status.h>
#include <mkkit/UndoStack.h>

#include <mkcontract/Client.h>
#include <mkcontract/Json.h>

#include <cstdint>
#include <deque>
#include <filesystem>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <vector>

// MkAudio: authoring tool for sound designers. Edits the project's assets/sounds.events (read by the game as is),
// previews with the runtime (mkaudio::Mixer), and plays in a running game/editor and watches state over the live connection.
namespace mkaudio::tool {

// Live connection (MealKit tool contract, MealKit-Contract mkcontract_client)
using mkcontract::Json;
using mkcontract::live::findInstances;
using mkcontract::live::HttpResult;
using mkcontract::live::Instance;
using mkcontract::live::request;
using mkcontract::live::urlEncode;
inline constexpr uint32_t kLiveProtocol = mkcontract::live::kProtocol; // protocol in mealkit-tool.txt

class App {
public:
    bool init(const std::string& projectDir, const std::string& userDir); // project picker screen if empty
    mkkit::Shell& shell() { return m_shell; }                             // command line --command, --palette
    void shutdown();
    // Every frame (between ImGui NewFrame and Render). When the window is about to close, requestQuit(); canQuit() if nothing is edited or the user decides
    void frame(double dt);
    void requestQuit() { m_quitAsked = true; }
    bool canQuit() const { return m_quitConfirmed; }
    std::string title() const;
    // Project passed from another thread (folder picker dialog)
    void setPendingProject(const std::string& dir);
    void select(const std::string& event); // selects the event with this name (command line --select)
    void* window = nullptr; // SDL_Window* (dialog parent)
    SDL_Renderer* renderer = nullptr;
    bool iconFont = false;  // the icon font merged into the UI font (mkkit/Fonts.h)
    std::string languageOverride; // --lang: used instead of the suite language, which isn't followed then

private:
    // Flat square icon button with its name in the tooltip (engine docs/TOOL_DESIGN.md section 1); the name as the label without the icon font
    bool iconButton(const char* glyph, const char* name, bool small = false);
    // Language icon at the right end of the menu bar: the languages by their own names (engine docs/TOOL_DESIGN.md section 4 "Language")
    void drawLanguageButton();
    // Panel tab title "glyph  Name###Name" (engine docs/TOOL_DESIGN.md section 1 "Panel tabs"): the id after ### stays the same in every
    // language and without the icon font, so the saved dock layout keeps working
    std::string panelTitle(const char* glyph, const char* name) const;
    // Project/file
    bool openProject(const std::string& dir);
    std::string assetsDir() const;
    std::string eventsPath() const;
    std::string resolveClip(const std::string& name) const;
    void scanClips();
    bool load();
    bool save();
    void importTable();
    void checkExternalChange();
    void applyToMixer();
    void snapshot(); // undo record
    void undo(bool redo);

    // Commands: menus, shortcuts, palette and the shortcuts window (engine docs/TOOL_DESIGN.md section 4 "Commands")
    void buildCommands(const std::string& userDir);
    void paletteItems(const char* query, const mkkit::Palette::Add& add);
    void openProjectDialog();
    void takePick(mkkit::ProjectPick pick);      // from the start screen or the project menu
    void requestProject(const std::string& dir); // asks about unsaved work first
    bool dirty() const;
    bool broken(const EventDef& e) const; // no clips, or a clip file is missing: the game plays nothing
    void newEvent();
    void duplicateEvent();
    void deleteEvent();
    bool eventSelected() const;
    void playPreview();
    mkkit::Shell m_shell;
    bool m_eventsFocused = false; // Delete removes the selected event only from the list

    // Screen
    void drawMenu();
    void drawStart();
    void drawEventList();
    void drawEventEditor();
    void drawBuses();
    void drawMusic();
    void drawMix();
    void drawPreview();
    void drawLoudness();
    void drawLive();
    void drawUnsavedDialog();
    void drawStatusBar();
    void layoutDocks(unsigned dockspace);

    // Live connection
    void refreshLive(bool force);
    void playInGame(const EventDef& e);
    void reloadInGames();

    std::string m_project; // UTF-8
    mkcontract::ProjectInfo m_info; // of m_project
    mkkit::ProjectPicker m_picker;
    mkkit::ProjectIcons m_icons;
    bool m_remember = false;   // opened projects join the suite's recent list (not in a --frames run)
    std::string m_nextProject; // waits for the answer about unsaved work
    EventFile m_file;
    std::string m_savedText;    // contents last read or written (edited = the current text differs)
    std::string m_appliedText;  // contents put into the preview mixer
    std::filesystem::file_time_type m_fileTime{};
    double m_fileCheck = 0.0;
    bool m_externalChange = false;
    std::vector<ParseMessage> m_messages;
    std::vector<std::string> m_clipFiles; // paths relative to assets (.wav .ogg)
    mkkit::Notices m_notices; // what just happened, bottom right (a failure stays until closed)
    void notify(std::string text, bool failed = false) { m_notices.add(std::move(text), failed); }

    mkkit::History<std::string> m_history; // snapshots of the file's text
    std::string m_lastSnapshot;

    int m_selected = -1;
    int m_previewFor = -1; // event the preview parameters were set for (reset to the range start when the selection changes)
    char m_filter[64] = {};
    bool m_focusFilter = false; // the "Search" command
    char m_rename[64] = {};
    int m_renaming = -1;

    Mixer m_mixer;
    bool m_audio = false;
    Handle m_preview;

    // Waveforms of clip files: read on a worker, one at a time (music takes a moment to decode), and again when the file changes
    struct Wave {
        std::vector<float> peaks; // kWaveBins values 0..1, empty while it is read or when it can't be
        double seconds = 0.0;
        std::filesystem::file_time_type time{};
        double checked = 0.0;
        bool queued = false, failed = false;
    };
    struct WaveJob {
        std::string file;
        std::vector<float> peaks;
        double seconds = 0.0;
        bool ok = false;
    };
    const Wave* wave(const std::string& clip); // null: no such file
    void updateWaves();
    void clipWave(const std::string& clip, float height); // a full width waveform; a click plays the clip alone
    std::map<std::string, Wave> m_waves; // by resolved path
    std::deque<std::string> m_waveQueue;
    std::future<WaveJob> m_waveJob; // after m_mixer: it reads through the mixer, so it must end first
    // Loudness panel: every event and music track rendered alone (mkaudio/Golden.h), on a worker, one at a time
    struct Measured {
        std::string name;
        bool music = false, ok = false;
        LoudnessInfo info;
        std::string error;
    };
    void measureAll();
    void updateMeasures();
    std::vector<Measured> m_measured, m_measureQueue;
    EventFile m_measureFile;    // with resolved clips; the worker reads it, so it only changes while no job runs
    std::string m_measuredText; // the events as they were measured
    bool m_measureAsked = false;
    std::future<Measured> m_measureJob;
    Handle m_clipSound;             // the clip played alone
    std::string m_clipPlaying;      // its resolved path
    double m_clipStart = 0.0;
    float m_param = 0.0f;
    float m_distance = 3.0f;
    float m_occlusion = 0.0f;
    float m_stemParam = 0.0f;
    ReverbParams m_reverb;
    int m_musicSelected = -1;
    char m_musicRename[64] = {};
    int m_musicRenaming = -1;
    char m_snapRename[64] = {};
    int m_snapRenaming = -1;

    std::vector<Instance> m_live;
    std::vector<bool> m_liveOn;
    std::string m_liveState; // audio/state of the selected game (JSON)
    Json m_liveJson;
    double m_liveCheck = 0.0, m_stateCheck = 0.0;
    std::string m_liveError;

    double m_time = 0.0;
    bool m_layoutDone = false, m_resetLayout = false;
    bool m_quitAsked = false, m_quitConfirmed = false;
    std::string m_pendingProject;
    std::vector<std::string> m_audioLog; // the mixer's warnings, shown next frame
    std::mutex m_pendingMutex;
};

} // namespace mkaudio::tool
