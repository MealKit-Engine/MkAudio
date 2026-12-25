#pragma once

#include "LiveDrops.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"
#include "mkaudio/Mixer.h"

#include <imgui.h> // ImVec2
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
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <optional>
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
    bool iconButton(const char* glyph, const char* name, bool small = false, const char* about = nullptr, bool active = false); // about: what it does, or why it is off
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
    bool load(bool say = false); // say: a notice when it went well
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
    mkkit::Shell m_shell;
    bool m_eventsFocused = false; // Delete removes the selected event only from the list

    // Screen
    void drawMenu();
    void drawStart();
    void drawEventList();
    void drawEventEditor();
    void drawEventSound(EventDef& e);
    void drawEventRules(EventDef& e);
    // Presets (EventPresets.cpp). The Event panel shows the selected preset, or else the selected event
    struct PresetEdit { // one drag or click: what was there before it, and what of it found no place
        std::vector<EventDef> presets, events;
        std::string name;
        std::vector<std::string> lost, known; // known: didn't fit before it either
    };
    bool presetShown() const;
    void selectEvent(int index);
    void selectPreset(int index);
    const EventDef* baseOf(const EventDef& e, bool preset) const; // null: none, unknown, or one made from itself
    void editPreset(const std::function<void(EventDef&)>& draw);
    void settlePreset();
    void sayLost(const std::vector<std::string>& lost);
    void newPreset();
    void duplicatePreset();
    void deletePreset();
    void makePreset(); // from the selected event
    void newEventFrom(const std::string& preset);
    void drawPresetRow(EventDef& e, bool preset);
    void drawPresetList();
    // What the event plays (EventStructure.cpp): a tree of clips, groups and tracks. Parts are named by the keys of Structure.h
    void drawClips(EventDef& e);
    void drawPart(EventDef& e, const std::string& key, int depth);
    void drawPartMenu(const EventDef& e, const std::string& key);
    void partMenuItems(const EventDef& e, const std::string& key);
    void drawPartSettings(EventDef& e, const std::string& key, bool weight);
    void drawDriver(EventDef& e, NodeDef* group);
    void dropPart(const EventDef& e, const std::string& holder, size_t index, Part part, float y, bool inside = false);
    void groupPicks();
    void moveParts(EventDef& e, std::vector<std::string> keys, const std::string& holder, size_t index, Part part);
    void removeParts(EventDef& e, std::vector<std::string> keys);
    void deletePartsKey();
    std::string addHolder(const EventDef& e) const;
    std::vector<std::string*> heldParts();
    bool partPicked(const std::string& key) const;
    void pickPart(const std::string& key, bool add);
    void checkParts(const EventDef& e);
    void runPartOp(EventDef& e);
    const PartInfo* partNow(const EventDef& e, const std::string& node, const std::string& clip) const;
    bool partPlays(const EventDef& e, const std::string& id) const;
    std::vector<std::string> m_partPicks; // selected, here and in the timeline
    std::string m_partOpen;               // its settings show
    int m_partsFor = -1;                  // the event or preset they are of
    std::function<void(EventDef&)> m_partOp; // a change that waits until everything is drawn
    // The Timeline panel (Timeline.cpp)
    struct Block {
        std::string key; // empty: stands for several parts
        NodeDef node;
        double start = 0.0, seconds = 0.0, pitch = 1.0; // pitch: seconds of the file in a second
        int row = 0;                                    // in its lane, when parts overlap
        bool movable = false;
    };
    struct Lane {
        std::string track; // empty: a start or end part, or what lies beside the tracks
        Part part = Part::Body;
        std::vector<Block> blocks;
        int rows = 1;
    };
    enum class LineDrag : uint8_t { None, Seek, Length, Loop, Marker, Move, From, To, FadeIn, FadeOut };
    struct DragPart { // as it was at the press
        std::string key;
        NodeDef node;
        double pitch = 1.0, start = 0.0, seconds = 0.0;
        bool movable = false;
    };
    struct Line {
        double scale = 0.0, from = 0.0, all = 1.0; // pixels per second (0: all of it fits), seconds at the left end, seconds to fit
        int shown = -1;                            // m_partsFor they are of
        LineDrag drag = LineDrag::None;
        bool moved = false;
        std::string key;             // of the part under the mouse
        double grab = 0.0;           // seconds under the mouse at the press
        int lane = -1, marker = -1;
        std::vector<DragPart> parts; // what moves
        std::map<std::string, int> rows; // of the parts, and of the lanes: they stay during a drag
        std::vector<int> laneRows;
        std::string menuKey, menuHolder;
        double menuAt = 0.0;
        char name[64] = {}; // of the marker in the popup
        bool askMarker = false;
    };
    void drawTimeline();
    void drawTimelineOf(EventDef& e);
    void drawTimelineBar(EventDef& e);
    void drawLaneHead(EventDef& e, const Lane& lane, float width, float height);
    void drawBlock(const EventDef& e, const Block& b, ImVec2 a, ImVec2 z, float left, float right, bool hovered);
    void dragParts(EventDef& e, size_t first, double by, const std::function<double(double)>& snap);
    void addClipAt(const std::string& holder, const std::string& file, double at);
    void addMarker(EventDef& e, double at);
    void openMarker(const EventDef& e, int index);
    void drawMarkerPopup(EventDef& e);
    double clipSeconds(const std::string& clip);
    double partSeconds(const EventDef& e, const NodeDef& n, double pitch, uint32_t depth = 0);
    std::vector<Lane> timelineLanes(const EventDef& e);
    double timelineLength(const EventDef& e);
    bool blockPlays(const EventDef& e, const Block& b) const;
    Line m_line;
    bool m_timelineShown = false;
    // Parameters, curves and modulators (EventParams.cpp)
    void drawEventParams(EventDef& e);
    void drawShortParam(EventDef& e);
    void drawParamList(EventDef& e, const std::vector<ParamDef>* baseParams);
    void drawStates(EventDef& e, ParamDef& p, const ParamDef* base);
    void drawCurveList(EventDef& e);
    void addCurve(EventDef& e, const std::string& from, const std::string& target);
    void drawModulatorList(EventDef& e, const std::vector<ModulatorDef>* baseModulators);
    void drawModulatorGraph(const ModulatorDef& m);
    bool partHeader(const std::string& name, const std::string& detail, bool own, bool open, bool& remove, bool& back);
    bool kindTitle(const char* title, bool own); // true: back to the preset
    int m_presetSelected = -1;
    bool m_presetsOpen = false;
    std::optional<PresetEdit> m_presetEdit;
    std::function<void()> m_after; // what the event editor does once it is drawn, since it changes the lists or the selection
    // What differs from the preset is bold, and its menu has "Back to the preset". m_base: the preset of the event being drawn, or null
    const EventDef* m_base = nullptr;
    template <class... T>
    bool own(const EventDef& e, T EventDef::*... field) const {
        return m_base && ((e.*field != m_base->*field) || ...);
    }
    bool backMenu(const char* id, bool own, bool anyButton = false);
    float settingLabel(const char* name, const char* tooltip, bool own, bool& back);
    // form::label() of the row that sets these fields
    template <class... T>
    float setting(EventDef& e, const char* name, const char* tooltip, T EventDef::*... field) {
        bool back = false;
        const float width = settingLabel(name, tooltip, own(e, field...), back);
        if (back) ((e.*field = m_base->*field), ...);
        return width;
    }
    // For the item just drawn, when it isn't a row with a name (a checkbox, a title)
    template <class... T>
    void settingMenu(EventDef& e, const char* id, T EventDef::*... field) {
        if (backMenu(id, own(e, field...))) ((e.*field = m_base->*field), ...);
    }
    // The same for a part of the event; base: that part of the preset, or null
    template <class D, class... T>
    float settingIn(D& d, const D* base, const char* name, const char* tooltip, T D::*... field) {
        bool back = false;
        const float width = settingLabel(name, tooltip, base && ((d.*field != base->*field) || ...), back);
        if (back) ((d.*field = base->*field), ...);
        return width;
    }
    std::string clipCombo(const char* id, const char* preview);
    std::string clipList(); // the same in a popup that is open
    void drawBuses();
    void drawMusic();
    void drawMix();
    void drawPreview();
    void drawLoudness();
    void drawProfiler();
    void drawProblems();
    void drawLive();
    void drawUnsavedDialog();
    void drawStatusBar();
    void layoutDocks(unsigned dockspace);

    // Live connection
    void refreshLive(bool force);
    void playInGame(); // the selected event; saves first, since the game hears the saved file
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
    int m_previewFor = -1; // event m_params is for (emptied when the selection changes)
    char m_filter[64] = {};
    bool m_focusFilter = false; // the "Search" command
    char m_rename[64] = {};
    int m_renaming = -1;

    Mixer m_mixer;
    bool m_audio = false;

    // Transport (Transport.cpp): what plays on the sound deck (the selected event, or one clip alone) and on the music deck
    enum class DeckKind : uint8_t { None, Event, Clip, Music };
    struct Deck {
        DeckKind kind = DeckKind::None;
        std::string name;    // event, path of the clip, or track
        Handle handle;       // not for music
        uint32_t clip = 0;   // of the event
        double start = 0.0;  // play begins here (seconds)
        double at = 0.0;     // the playhead
        double began = 0.0;  // m_time of the start
        bool active = false; // playing or paused
        bool paused = false, waiting = false;
        Part part = Part::Body; // which one plays, with a timeline
        double length = 0.0;    // of the timeline, 0: it has none
        bool ending = false;    // stopped: its end part plays
    };
    Deck m_sound, m_music;
    bool m_loop = false;
    int m_soundFor = -1;         // the event m_sound is about
    bool m_musicFocused = false; // the play shortcut is about the music
    void updateDecks();
    void playEvent(double from);
    void playClip(const std::string& path, double from);
    void playMusic(const std::string& name, double from);
    void toggleSound();
    void toggleMusic(const std::string& name);
    void togglePlay();
    void playFromStart();
    void sayLine();
    void stopAll();
    bool stopToEnd();
    void seekDeck(Deck& deck, double seconds);
    void setLoop(bool on);
    bool endless(const std::string& event) const;
    bool transport(const Deck& deck, bool enabled, double length);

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
    const Wave* waveOf(const std::string& path);
    void updateWaves();
    enum class WavePick : uint8_t { None, Pressed, Dragged, Released };
    WavePick waveStrip(const Wave* w, float height, double at, double start, double& seconds);
    void waveMenu(const std::function<void()>& fromStart, bool loop = true);
    WavePick timelineStrip(const EventDef& e, float height, double& seconds);
    // The waveform of a clip: a press plays it alone from there, a drag moves it. now: where it is in the playing event, or null
    void clipWave(const std::string& clip, float height, const PartInfo* now = nullptr);
    bool clipButton(const std::string& clip); // true: it started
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
    void matchLoudness(const Measured* only); // nullptr: every event
    float m_matchTarget = -18.0f;             // LUFS
    void updateMeasures();
    std::vector<Measured> m_measured, m_measureQueue;
    EventFile m_measureFile;    // with resolved clips; the worker reads it, so it only changes while no job runs
    std::string m_measuredText; // the events as they were measured
    bool m_measureAsked = false;
    std::future<Measured> m_measureJob;
    // Problems panel (Panels.cpp): mkaudio/Check.h on a worker, since it opens every clip
    struct CheckJob {
        std::string text; // the events as they were checked
        std::vector<Problem> problems;
    };
    void checkProblems();
    void updateProblems();
    void goTo(const Problem& p);
    std::vector<Problem> m_problems;
    std::string m_checkedText;
    bool m_checkAsked = false;
    std::future<CheckJob> m_checkJob;
    // Profiler panel (Panels.cpp): the last 30 seconds of the preview or of the running game
    struct Sample {
        struct Row {
            uint16_t name = 0; // in m_sampleNames
            uint8_t mixed = 0, silent = 0;
        };
        double time = 0.0;
        uint32_t mixed = 0, silent = 0;
        float ms = 0.0f, peak = 0.0f;
        std::vector<Row> rows;
    };
    void sampleProfile();
    std::deque<Sample> m_samples;
    std::vector<std::string> m_sampleNames;
    bool m_profiling = false, m_profileGame = false, m_profilePaused = false, m_liveFresh = false;
    // Export Event to WAV
    void exportDialog();
    void exportWav(const std::string& path);
    std::string m_exportEvent, m_pendingExport; // the path comes from another thread (m_pendingMutex)
    // Values for the parameters of the selected event, by name. One that isn't here has its default, or is measured (ParamDef::source)
    std::map<std::string, float> m_params;
    static std::vector<ParamDef> previewParams(const EventDef& e);
    std::optional<float> givenParam(const ParamDef& p) const;
    float previewParam(const EventDef& e, const ParamDef& p) const;
    float modulatorNow(const ModulatorDef& m) const;
    const ValueInfo* liveValue(const std::string& event, const std::string& name, ValueKind kind) const;
    void updateValues();
    void withParams(const EventDef& e, const std::function<void(std::initializer_list<Param>)>& play) const;
    void drawPreviewParams(const EventDef& e);
    std::vector<PartInfo> m_parts;   // the clips of the sound on the deck, this frame
    std::vector<ValueInfo> m_values; // the same for its values
    std::map<std::string, std::deque<std::pair<double, float>>> m_trails; // of its modulators: m_time, value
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
    uint32_t m_livePid = 0; // the game m_liveJson and m_liveDrops are about
    LiveDrops m_liveDrops; // for the Profiler, only while it shows the running game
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
