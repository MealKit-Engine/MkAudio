#pragma once

#include "Clipboard.h"
#include "Dialogue.h"
#include "GameSession.h"
#include "LiveDrops.h"
#include "LivePreview.h"
#include "Mixing.h"
#include "Shipping.h"
#include "Soundboard.h"
#include "ToolState.h"
#include "Uses.h"
#include "VoiceProgram.h"
#include "WaveEditor.h"

#include "mkaudio/Check.h"
#include "mkaudio/Events.h"
#include "mkaudio/Golden.h"
#include "mkaudio/Mixer.h"
#include "mkaudio/Session.h"

#include <imgui.h> // ImVec2
#include <mkkit/AssetPicker.h>
#include <mkkit/AssetRename.h>
#include <mkkit/FileDialog.h>
#include <mkkit/ProjectIcons.h>
#include <mkkit/Projects.h>
#include <mkkit/Shell.h>
#include <mkkit/Status.h>
#include <mkkit/Thumbnails.h>
#include <mkkit/Strings.h>
#include <mkkit/Recovery.h>
#include <mkkit/UndoStack.h>

#include <mkcontract/Client.h>
#include <mkcontract/Json.h>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <future>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

// MkAudio: authoring tool for sound designers. Edits the project's assets/sounds.events (read by the game as is),
// previews with the runtime (mkaudio::Mixer), and plays in a running game/editor and watches state over the live connection.
union SDL_Event;
struct SDL_Window;

namespace mkaudio::tool {

// Live connection (MealKit tool contract, MealKit-Contract mkcontract_client)
using mkcontract::Json;
using mkcontract::live::findInstances;
using mkcontract::live::HttpResult;
using mkcontract::live::Instance;
using mkcontract::live::request;
using mkcontract::live::urlEncode;
inline constexpr uint32_t kLiveProtocol = mkcontract::live::kProtocol; // protocol in mealkit-tool.txt

// A value as text, for the tooltip of one that isn't the same in all selected events; empty where that would be too much
inline std::string valueText(float v) { return mkkit::format("%.4g", static_cast<double>(v)); }
std::string valueText(bool v); // EventList.cpp
inline std::string valueText(uint32_t v) { return std::to_string(v); }
inline std::string valueText(const std::string& v) { return v.empty() ? "-" : v; }
template <class T>
std::string valueText(const T&) { return {}; }

class App {
public:
    bool init(const std::string& projectDir, const std::string& userDir); // project picker screen if empty
    mkkit::Shell& shell() { return m_shell; }                             // command line --command, --palette
    void showCrash(const std::string& report); // of MkAudio itself, the last time it ran (mkkit/CrashNotice.h)
    void shutdown();
    // Every frame (between ImGui NewFrame and Render). When the window is about to close, requestQuit(); canQuit() if nothing is edited or the user decides
    void frame(double dt);
    void onEvent(const SDL_Event& event); // files dropped on the window
    void requestQuit() { m_quitAsked = true; }
    bool canQuit() const { return m_quitConfirmed; }
    std::string title() const;
    // Nothing plays: the window may draw less often (mkkit/IdleLoop.h)
    bool quiet() const { return !m_sound.active && !m_music.active && m_mixer.stats().realVoices + m_mixer.stats().virtualVoices == 0; }
    void select(const std::string& event); // selects the event with this name (command line --select)
    enum class FileAsk : uint8_t { ImportTable, ExportTable, ExportMissing, OpenSession, SaveSession, RenderSynth };
    SDL_Window* window = nullptr; // parent of dialogs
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
    void drawStartHereDialog(); // "this folder has no sounds yet"
    std::string m_startHere;    // an opened folder without assets, being asked about
    void startAudio(const std::string& projectDir);
    bool m_ears = false; // the headphones have their measured data
    std::string assetsDir() const;
    std::string eventsPath() const;
    std::string resolveClip(const std::string& name) const;
    void scanClips();
    bool load(bool say = false); // say: a notice when it went well
    bool save(bool overTexts = false); // overTexts: also texts that another program changed
    void importTable();
    void checkExternalChange();
    void applyToMixer();
    std::string heardText(); // the events as the preview plays them: not saved, and with the version that is being compared
    void snapshot(); // undo record
    void undo(bool redo);
    void drawHistory();

    // Commands: menus, shortcuts, palette and the shortcuts window (engine docs/TOOL_DESIGN.md section 4 "Commands")
    void buildCommands(const std::string& userDir);
    void paletteItems(const char* query, const mkkit::Palette::Add& add);
    void openProjectDialog();
    void takePick(mkkit::ProjectPick pick);      // from the start screen or the project menu
    void requestProject(const std::string& dir); // asks about unsaved work first
    bool dirty() const;
    bool broken(const EventDef& e) const; // no clips, or a clip file is missing: the game plays nothing
    enum class NewKind : uint8_t { OneShot, RandomShot, Loop, Footstep };
    void newEvent(NewKind kind = NewKind::OneShot);
    void drawNewEventMenu(); // what a new event starts as
    bool m_revealEvent = false, m_focusName = false; // scroll the list to the selected one, type its name
    void duplicateEvent();
    void copyPicked(); // to the clipboard (Clipboard.h)
    void pasteCopied();
    void deleteEvent();
    bool eventSelected() const;
    mkkit::Shell m_shell;
    bool m_eventsFocused = false; // Delete removes the selected event only from the list
    std::optional<std::vector<std::string>> kept(const char* file); // of this project (UserStore.h)
    void keep(const char* file, const std::vector<std::string>& lines);
    std::vector<std::string> m_unkept; // files there that can't be read: not written then
    bool m_keepSaid = false;           // once in a run
    std::string m_userDir;        // of this tool (prefDir); empty in a --frames run: nothing is kept
    // Events panel (EventList.cpp): folders, tags and colors, several events at once, mute and solo
    struct Folder;
    static constexpr const char* kEventPayload = "audio-events"; // names, one per line
    bool eventPicked(int index) const;
    std::vector<int> pickedEvents() const; // all that are selected, in the order of the file
    void clickEvent(int index, bool add, bool range);
    void selectAllEvents();
    void eventRenamed(const std::string& from, const std::string& to); // in the editor
    void followRename(const std::string& from, const std::string& to); // what names an event, also when undo renames it
    struct Shown { // what is selected, by name, before the file is read again
        std::string event, music, preset;
        size_t presets = 0; // how many there were
    };
    Shown shownNow() const;
    void showAgain(const Shown& was);
    bool matchesFilter(const EventDef& e) const;
    void drawEventMenu();
    void drawEventRow(int index);
    void drawFolder(const Folder& folder, bool open);
    void drawFolderPopup();
    void dropOnFolder(const std::string& folder);
    void askFolder(bool rename, const std::string& path);
    void moveToFolder(const std::vector<std::string>& events, const std::string& folder);
    void renameFolder(const std::string& from, const std::string& to);
    void foldFolder(const std::string& path, bool closed);
    void readFolds();
    void playPicked();
    std::vector<std::string> eventBuses() const; // those an event can play on
    std::vector<std::string> m_also;    // selected beside m_selected, the primary one that is shown
    std::string m_anchor;               // where Shift selects from
    std::vector<int> m_listOrder;       // the events as the list shows them
    std::vector<std::string> m_closedFolders, m_newFolders; // m_newFolders: without an event yet
    int m_hoveredRow = -1;              // of the list, for dropped files
    std::optional<std::string> m_hoveredFolder;
    bool m_listHovered = false;
    bool m_folderAsked = false, m_folderRename = false, m_folderTake = false; // take: the selected events go into the new one
    std::string m_folderFrom;
    char m_folderName[128] = {}, m_newTag[64] = {};
    struct ManyEdit { // one drag or click on several events: how they were before it
        EventDef before;
        std::vector<EventDef> others;
        std::vector<std::string> lost; // events that had no place for a part of it
    };
    std::optional<ManyEdit> m_manyEdit;
    std::vector<const EventDef*> m_others; // while the editor draws the primary one
    void editMany(const std::function<void(EventDef&)>& draw);
    void settleMany();
    std::string mixedTip(const std::vector<std::pair<std::string, std::string>>& values) const;
    template <class... T>
    std::string mixed(const EventDef& e, T EventDef::*... field) const { // empty: the same in all of them
        if (std::none_of(m_others.begin(), m_others.end(), [&](const EventDef* o) { return ((e.*field != o->*field) || ...); })) return {};
        std::vector<std::pair<std::string, std::string>> values;
        const auto add = [&](const EventDef& o) {
            std::string text;
            ((text += (text.empty() ? "" : ", ") + valueText(o.*field)), ...);
            values.emplace_back(o.name, std::move(text));
        };
        add(e);
        for (const EventDef* o : m_others) add(*o);
        return mixedTip(values);
    }
    // Mute and solo: what is heard here and in a previewing game, never in the file
    Audition m_audition, m_heard; // m_heard: what the mixer has
    Audition auditionNow() const;
    std::string m_heardRows;
    void applyAudition();
    void auditionPicked(bool solo);
    void auditionLetters(const std::string& name, std::vector<std::string>& mute, std::vector<std::string>& solo);
    // Versions of an event (Versions.cpp): A against B, and what each one was in this run
    struct VersionPair { // not Compare: mkaudio has one of that name
        std::string event;
        EventDef a;
        bool showA = false;
    };
    std::optional<VersionPair> m_compare;
    std::optional<EventDef> m_trial; // played in place of the event with its name: a version from the list while it is open, or a clip's loop
    bool m_trialSeam = false;        // the latter: as long as it plays
    Versions m_versions;
    std::vector<EventDef> m_lastEvents, m_savedEvents; // at m_lastSnapshot, and as they are on disk
    void keepVersions(const std::string& before, const std::string& after);
    void startCompare();
    void switchCompare();
    void endCompare(bool keepA);
    bool comparing(const EventDef& e) const { return m_compare && m_compare->event == e.name; }
    bool showsA() const; // of the selected event: the panels are read only
    void drawVersionButtons(const EventDef& e);
    void drawCompareBar();
    void drawVersions();

    // Screen
    void drawMenu();
    void drawStart();
    void drawEventList();
    void drawEventEditor();
    void drawEventHeader(EventDef& e);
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
    // A part to change: a copy, and what puts it back. The first setting of a plain clip makes it a part
    NodeDef partCopy(EventDef& e, const std::string& key) const;
    void setPart(const std::string& key, const NodeDef& before, const NodeDef& after);
    // Clip files (ClipFiles.cpp): the waveform editor, dropped files, clips that another program renders over
    void drawClipEditor(EventDef& e, const std::string& key, const std::string& clip, const PartInfo* now);
    void playSeam(const EventDef& e, const NodeDef& n, double end);
    const FineWave* fineWave(const std::string& path);
    void updateFines();
    WaveView& waveView(const std::string& path);
    struct Fine {
        FineWave wave;
        double used = 0.0;
    };
    std::vector<Fine> m_fines;
    std::map<std::string, WaveView> m_waveViews;
    enum class DropPlace : uint8_t { List, Event, Music, Voices, None };
    struct Drop {
        std::vector<std::string> files;
        uintmax_t bytes = 0;
        DropPlace place = DropPlace::List;
        std::string folder, bus; // of the row it fell on
    };
    DropPlace dropPlace(bool exactly = false) const; // exactly: None beside the panels that take files
    void updateDrops();
    void takeDrop(const Drop& drop);
    void importClips(const std::vector<std::string>& files); // picked in the system's file dialog
    mkkit::FileDialog m_importDialog;
    bool m_offerImport = false; // the clip list being drawn can bring in files
    void drawDropDialog();
    // Names that the project uses (Rename.cpp)
    struct UsesWindow {
        UseKind kind{};
        std::string from, to; // to empty: only the list
        std::vector<NameUse> found;
        std::vector<std::string> inFile; // in sounds.events
        bool opening = false;
    };
    std::optional<UsesWindow> m_uses;
    std::vector<std::string> fileUses(UseKind kind, const std::string& name) const;
    bool askRename(UseKind kind, const std::string& from, const std::string& to); // true: nothing else names it, rename now
    void showUses(UseKind kind, const std::string& name);
    void renameInFile(UseKind kind, const std::string& from, const std::string& to);
    void renameMusic(const std::string& from, const std::string& to);
    void drawUses();
    void drawAssetRename();
    void assetsRenamed(); // reads the project again
    void undoAssetRename();
    std::vector<std::string> m_dropping, m_dropped;
    int m_dropFrames = 0;
    std::optional<Drop> m_dropAsked;
    struct ClipState {
        std::filesystem::file_time_type time{};
        uintmax_t size = 0;
        bool there = false;
        double since = -1.0, first = 0.0; // of a change that isn't read yet: its last sign, its first one
    };
    void watchClips();
    std::vector<std::string> m_watched;
    std::map<std::string, ClipState> m_clipStates;
    size_t m_watchAt = 0;
    bool reread(const std::string& path); // true: all of the file could be read, and what plays it has the new one
    std::unique_ptr<Mixer> m_clipReader;  // does that where there is no audio device
    std::map<std::string, mkkit::Notices> m_unreadable; // by clip, until it reads again
    double m_watchNext = 0.0;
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
    // Markers, the Callbacks list and the header of names (Markers.cpp)
    double playheadOf(const EventDef& e) const;
    double playheadOf(const MusicDef& d) const;
    bool canAddMarker() const;
    void addMarkerAtPlayhead();
    void showMarker(const std::string& kind, const std::string& owner, const std::string& name, bool scroll); // kind: "event", "preset", "music"
    bool drawMarkerSection(std::vector<MarkerDef>& markers, const std::vector<MarkerDef>* base, bool mixed, const std::string& owner,
                           const std::function<std::string(const std::string&)>& freeName);
    void drawEventMarkers(EventDef& e);
    void drawEventActions(EventDef& e); // Actions.cpp: what it does beside sounding ("do" lines)
    void drawMusicMarkers(size_t index); // of m_file.music
    struct MarkerRows { // as the list shows them
        std::string owner; // "event/ui.click"
        std::vector<int> order;
    };
    MarkerRows m_markerRows[2]; // of an event or preset, of a track
    struct MarkerShown {
        std::string owner, name;
        double until = 0.0;
        bool open = false, scroll = false;
    };
    MarkerShown m_markerShown;
    void drawCallbacks();
    void updateCallbacks();
    void stopCallbacks();
    std::deque<std::pair<double, Notice>> m_callbacks; // m_time, the newest first
    uint32_t m_callbackListener = 0, m_callbackKinds = 0; // kinds 0: nothing listens
    bool m_callbacksShown = false, m_callbackBeats = true;
    void headerDialog();
    void writeNames(const std::string& path);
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
    bool partHeader(const std::string& name, const std::string& detail, bool own, bool open, bool& remove, bool& back, const std::function<void()>& onName = nullptr);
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
    // mixed: what several selected events have instead; empty: all have this value
    float settingLabel(const char* name, const char* tooltip, bool own, bool& back, const std::string& mixed = {});
    // form::label() of the row that sets these fields
    template <class... T>
    float setting(EventDef& e, const char* name, const char* tooltip, T EventDef::*... field) {
        bool back = false;
        const float width = settingLabel(name, tooltip, own(e, field...), back, mixed(e, field...));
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
    // Music (MusicPanel.cpp, MusicTimeline.cpp). index: of m_file.music, where a rename reaches other tracks too
    void drawMusic();
    void drawMusicTransport(MusicDef& d, bool onDeck);
    void drawMusicInGame(const MusicDef& d);
    bool musicInGames() const;
    void musicInGame(const std::string& body); // POST audio/music
    void drawMusicTimeline(MusicDef& d, bool onDeck);
    void drawMusicRibbon(MusicDef& d, bool onDeck, WaveView& view, double length);
    static void eachBar(const MusicDef& d, const WaveView& view, double length, double scale, double room, const std::function<void(double, uint32_t)>& visit);
    void drawSections(size_t index);
    void drawConditions(const MusicDef& d, JumpDef& j);
    void drawFill(FillDef& f);
    void drawStems(MusicDef& d, bool onDeck);
    void drawStem(MusicDef& d, StemDef& s);
    void drawStemGroups(MusicDef& d);
    static void stemGroupCombo(const MusicDef& d, std::string& in, const std::string& self);
    static void orderCombo(const char* id, Container& order);
    void drawMusicParams(MusicDef& d);
    void drawEnters(MusicDef& d);
    static void drawLanding(const MusicDef& d, EnterDef& e, bool silence);
    void tryEnter(const MusicDef& d, const EnterDef& e);
    void drawPlaylist(MusicDef& d);
    void drawTrackFields(size_t index, bool playlist);
    struct MusicRibbon { // what the mouse holds of the ruler and the sections
        enum class Drag : uint8_t { None, Seek, Tempo, Start, End, Whole };
        std::string track;
        Drag drag = Drag::None, menu = Drag::None;
        int index = -1, menuIndex = -1;
        double grab = 0.0, menuAt = 0.0;
        bool moved = false;
    };
    MusicRibbon m_ribbon;
    std::string m_sectionShown;  // whose jumps the panel shows
    std::string m_playlistShown; // stays a playlist while its last track is gone
    struct MusicTry {
        std::string to;
        double when = 0.0; // m_time
    };
    MusicTry m_musicTry;                        // the switch "Try" makes after the other track played a little
    std::map<std::string, float> m_musicParams; // what the preview says for global parameters, by name
    std::vector<uint32_t> m_noMusicOrders;      // running games (pid) whose engine doesn't know audio/music
    // idField, off while several events are selected (EventParams.cpp). music: also without the words `jump` and `enter` have (reservedInMusic)
    bool partName(std::string& id, const std::function<bool(const std::string&)>& free, bool music = false);
    // Effects and sends, of a bus or an event (EffectEditor.cpp)
    void drawEffect(EffectDef& d, const EffectDef* base, const std::string& bus, float gain);
    void drawEffectList(std::vector<EffectDef>& effects, const std::vector<EffectDef>* base, size_t most, const std::string& bus, const std::vector<EffectInfo>* now,
                        const std::function<std::string(const std::string&)>& freeName, const std::function<void(const std::string&, const std::string&)>& renamed);
    void drawSendList(std::vector<SendDef>& sends, const std::vector<SendDef>* base, size_t most, const std::function<bool(const std::string&)>& can,
                      const std::function<void(const std::string&)>& removed);
    bool sendMenu(const std::vector<SendDef>& sends, const std::function<bool(const std::string&)>& can, std::string& to);
    void drawEventEffects(EventDef& e);
    void drawEventLoudness(EventDef& e);
    std::string m_effectOpen; // the newest one: its values show
    // The Buses panel (MixerView.cpp): strips or a table
    enum class BusView : uint8_t { Auto, Faders, Table };
    static constexpr float kTallStrip = 108.0f, kLowStrip = 206.0f; // wide, at 100%. Low: the fader beside the effects
    struct Held { // the peak of a meter
        float db = -90.0f;
        double since = 0.0;
    };
    struct BusPopup { // effect empty: the fixed ones
        std::string bus, effect;
        bool open = false; // asked for in this frame
    };
    void drawBuses();
    void drawVcas(); // MixerView.cpp: the faders over several buses
    void drawVcaPick(BusDef& b);
    void drawMixer(const std::vector<BusInfo>& live);
    void drawBusTable(const std::vector<BusInfo>& live);
    void drawStrip(const Strip& strip, BusDef& b, const BusInfo& now, ImVec2 size, bool low, const std::vector<HdrInfo>& hdr, const std::vector<VoiceInfo>& voices);
    void drawFader(BusDef& b, const BusInfo& now, float height, const std::vector<HdrInfo>& hdr, const std::vector<VoiceInfo>& voices);
    void drawSlots(BusDef& b, const BusInfo& now);
    void drawBusPopup(const std::vector<BusInfo>& live);
    void drawFixedEffects(BusDef& b);
    void drawFreeOrder(const BusDef& b);
    std::string busSummary(const BusDef& b, const BusInfo& now) const;
    bool loopsBack(const BusDef& b, const std::string& to) const;
    void removeSend(const std::string& bus, const std::string& to);
    void removeBus(const std::string& name);
    BusView m_busView = BusView::Auto;
    BusPopup m_busPopup;
    std::pair<std::string, std::string> m_effectDrag; // the bus and effect of a slot that is dragged
    std::map<std::string, Held> m_heldPeaks;
    std::function<void()> m_busOp; // a change of the buses that waits until everything is drawn
    // The Mix panel (MixPanel.cpp): snapshots and output presets. "Set from here": what is moved in the mixer goes into m_recording
    void drawMix();
    void drawSnapshot(size_t index, const SnapshotInfo* now);
    void drawSets(SnapshotDef& s);
    void drawValues(); // what game values move buses and snapshots (BusDef::curves, SnapshotDef::curves)
    // One bus or snapshot of it. bus: null for a snapshot
    void drawValuesOf(std::vector<ParamDef>& params, std::vector<CurveDef>& curves, const BusDef* bus);
    void renameSnapshot(const std::string& from, const std::string& to);
    void drawOutput();
    void applyOutput();
    SnapshotDef* recording();
    void record(const std::string& snapshot); // empty: ends it
    BusDef busShown(const std::string& name);
    void putBus(const BusDef& shown, const BusDef& edited);
    std::string m_recording, m_output; // m_output: the preset that is listened through, while nothing measures
    bool m_loudnessShown = false;      // this frame
    void drawPreview();
    void drawLoudness();
    void drawSpectrum(); // Spectrum.cpp
    bool m_spectrumShown = false; // this frame
    std::string m_spectrumBus = "master", m_spectrumOf; // m_spectrumOf: what the mixer measures now, empty: nothing
    std::vector<float> m_spectrum, m_spectrumPeaks; // dB of each band
    void drawProfiler();
    void drawProblems();
    void drawLive();
    void drawUnsavedDialog();
    void keepUnsaved(); // for a crash, and the question about what one left (mkkit/Recovery.h)
    mkkit::Recovery m_recovery;
    void drawStatusBar();
    void layoutDocks(unsigned dockspace);

    // Soundboard.cpp, and TopView.cpp: where the listener and the sounds are
    Board* board(); // null: there is none
    void loadBoards();
    void keepBoards();
    std::string rowEvent(size_t row) const;
    void addRowEvents(std::vector<EventDef>& events) const;
    std::string rowKey() const;
    void playRow(size_t row);
    void playBoard();
    void stopRows();
    void updateBoard();
    void addRows(const std::vector<std::string>& events);
    void drawSoundboard();
    std::vector<Board> m_boards;
    std::vector<std::string> m_savedBoards;
    int m_board = -1, m_boardRow = -1;
    double m_boardFrom = -1.0; // m_time of "Play all"
    bool m_boardInGame = false;
    char m_boardName[64] = {};
    void placeAt(float distance);
    void updatePlaces();
    void drawTopView();
    Vec3 m_listener{}, m_place{0.0f, 0.0f, 3.0f}; // m_place: of the sound on the deck
    float m_facing = 0.0f;                        // of the listener, radians from +z to +x
    float m_placeFacing = 3.14159265f;            // the same of the sound on the deck. Heard with a cone
    // Space (SpacePanel.cpp)
    void drawSpace(EventDef& e);
    void drawDistanceCurves(EventDef& e);
    void drawCone(EventDef& e);
    void drawSpacePreview(const EventDef& e, bool playing);
    void drawMaterials();
    void drawProfilerSpace();
    void sendOcclusion();
    void sendDirection();
    bool m_coneOuter = false; // the angle of the dial that is dragged
    std::string m_wall;       // material between the listener and the sound; empty: the event's own values
    std::string m_wallSent;   // its values as the mixer has them
    bool m_headphones = false, m_canHeadphones = false;
    std::vector<std::string> m_surfaces; // what objects in the scenes are made of (Space.h), read with each check
    // Dialogue (Dialogue.cpp). Texts of assets/strings that aren't written yet are m_texts, and part of the undo steps
    void refreshVoices();
    void setVoiceLanguage(const std::string& language);
    void languageCombo();
    void foldTexts();
    void rememberText(const std::string& language, const std::string& key);
    void setText(const std::string& language, const std::string& key, const std::string& text);
    std::string stateText() const; // the events and those texts: an undo step
    std::vector<std::string> textFiles() const; // languages whose file Save would write
    bool saveTexts(bool write);
    void drawTextsDialog();
    void drawLine(EventDef& e);
    void addCue(EventDef& e, float seconds) const;
    std::string freeCueKey(const EventDef& e) const;
    std::vector<ParamDef> lineParams(const std::string& dialogue) const;
    bool postToGames(const char* route, const std::string& body);
    void sayDialogue(bool inGame);
    void drawDialogue();
    void askFile(FileAsk what);
    void tookFile(FileAsk what, const std::string& path);
    void drawImportDialog();
    void planAgain();
    std::optional<ImportPlan> m_import;
    Table m_importTable; // that it is made from
    std::vector<TableNote> m_importNotes;
    std::string m_importState; // stateText() it is made for
    Texts m_diskTexts, m_texts, m_savedTexts, m_allTexts; // of the files; changed here; as last written; what is shown
    std::map<std::string, std::map<std::string, std::optional<std::string>>> m_textBase; // before the first change here
    std::vector<std::string> m_textsAsked;
    std::vector<std::string> m_languages, m_voiceLanguages; // of texts and voices; of voices
    std::string m_voiceLanguage, m_voiceFallback;
    double m_voicesRead = 0.0;
    bool m_voicesShown = false; // something on the screen is about them
    std::string m_ifFor, m_ifText, m_ifParsed, m_ifError; // the condition that is typed
    bool m_ifHeld = false;
    std::string m_sayDialogue, m_saySpeaker;
    Given m_sayGiven;
    // Recordings and placeholder voices (Recordings.cpp). Files are named below assets/voices, with the language
    struct VoiceFile {
        std::filesystem::file_time_type time{};
        uintmax_t size = 0;
        std::string hash;
        double seconds = 0.0;
        bool ok = false;
    };
    struct VoiceScan {
        std::string assets; // the project it is about
        std::map<std::string, VoiceFile> files;
        Placeholders placeholders;
    };
    struct VoiceTask {
        std::string file, language, speaker, text;
    };
    const std::vector<std::string>& recordedLanguages() const;
    void updateRecordings();
    Recording recordingNow(const std::string& file) const;
    Recording recordingOnDisk(const std::string& file) const;
    std::vector<std::vector<std::string>> missingTable() const;
    void voiceWritten(const std::string& file);
    void putRecording(const std::string& file, const std::string& from);
    void drawRecordings();
    void loadVoicePrograms();
    const VoiceProgram* voiceProgram(const std::string& language) const;
    void queueVoice(const VoiceTask& task);
    void queueMissingVoices();
    void stopVoices();
    void updateVoices();
    void drawVoicePrograms();
    VoiceScan m_voiceScan;
    std::future<VoiceScan> m_voiceJob;
    double m_scanNext = 0.0;
    bool m_scanAsked = false, m_recordingsShown = false, m_programsAsked = false;
    std::string m_voiceCell; // under the mouse, for a dropped file
    char m_voiceFilter[64] = {}, m_newLanguage[16] = {};
    int m_voiceShow = 0, m_voicesMade = 0;
    std::vector<VoiceProgram> m_voicePrograms;
    std::optional<std::vector<VoiceProgram>> m_programEdit;
    std::deque<VoiceTask> m_voiceQueue; // the first one runs
    std::unique_ptr<VoiceRun> m_voiceRun;
    std::string m_voiceOut, m_voiceText; // files the program writes and reads
    ImVec2 m_topAt{0.0f, 0.0f};                   // in the middle of the view
    float m_topScale = 0.0f;                      // pixels of a meter, 0: all of it fits
    int m_topPick = -1, m_topDrag = -4;

    // Live connection
    void refreshLive(bool force);
    void playInGame(bool saves); // the selected event. saves: the button said that it saves first where the game can't have the edits without
    PlayNeeds playNeedsNow() const;
    void reloadInGames(const std::vector<std::string>& clips = {});
    LivePreview m_livePreview;
    bool m_previewOn = true;    // edits are heard in the games before they are saved
    double m_playAsked = -1.0;  // "Play in game" waits for the game to have the newest edit: since then
    void updateLivePreview();
    void playNowInGame();
    static const char* previewText(PreviewState state);
    bool m_holdApply = false;   // this frame: an edit that would make a playing clip click waits for the end of the drag

    std::string m_project; // UTF-8
    mkcontract::ProjectInfo m_info; // of m_project
    mkkit::ProjectPicker m_picker;
    mkkit::AssetRename m_assetRename;
    mkkit::ProjectIcons m_icons;
    bool m_remember = false;   // opened projects join the suite's recent list (not in a --frames run)
    std::string m_nextProject; // waits for the answer about unsaved work
    EventFile m_file;
    std::string m_savedText;    // contents last read or written (edited = the current text differs)
    std::string m_appliedRows;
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
    static constexpr uint32_t kWaveBins = 1024;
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
    void waveMenu(const std::function<void()>& fromStart, bool loop = true, const std::function<void()>& more = nullptr);
    WavePick timelineStrip(const EventDef& e, float height, double& seconds);
    // Sounds without a file (SynthEditor.cpp)
    struct SynthJob {
        std::string part, look; // look: SynthEdit.h synthLook
        SynthDef def;
        uint32_t seed = 0;
        Wave wave;
    };
    const Wave* synthWave(const std::string& part, const SynthDef& def);
    const Wave* soundWave(const EventDef& e, const std::string& name);
    void updateSynths();
    void playSynth(const SynthDef& def, double from);
    bool synthPlays(const SynthDef& def) const; // alone
    void synthButton(const SynthDef& def);
    void synthStrip(const std::string& part, const SynthDef& def, float height, const PartInfo* now);
    bool synthMenu(SynthDef& picked, std::string& wish);
    void addSynthTo(const std::string& holder, const SynthDef& def, const std::string& wish);
    void drawSynth(const EventDef& e, NodeDef& n, const NodeDef* base);
    void drawPedal(const EventDef& e, const NodeDef& n);
    void tookSynth(const std::string& path);
    void drawSynthDialog();
    std::map<std::string, Wave> m_synthWaves;        // by look
    std::map<std::string, std::string> m_synthShown; // part -> look, for while the next is made
    std::vector<SynthJob> m_synthWanted;
    std::future<SynthJob> m_synthJob;
    uint32_t m_synthSeed = 1; // of the example that is seen and heard when a synth has no seed
    std::string m_synthFile, m_synthHeard; // played alone, and its look
    std::vector<std::string> m_discarded;  // files that are still to be deleted
    void discard(std::string& file);
    void clearHeard() const;
    struct {
        std::string event, id; // event empty: of a preset
        SynthDef def;
        std::string file;
    } m_synthOut;
    bool m_synthAsk = false;
    float m_revs = 0.0f; // of the gas pedal, 0..1
    bool m_pedalOn = false;
    std::string m_pedalFor;
    // The waveform of a clip: a press plays it alone from there, a drag moves it. now: where it is in the playing event, or null
    void clipWave(const std::string& clip, float height, const PartInfo* now = nullptr);
    bool clipButton(const std::string& clip); // true: it started
    std::map<std::string, Wave> m_waves; // by resolved path
    std::deque<std::string> m_waveQueue;
    std::future<FineWave> m_fineJob;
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
        std::vector<std::string> surfaces;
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
    // Recorded sessions, CPU, banks, how clips are shipped (SessionPanel.cpp)
    enum class SessionState : uint8_t { None, Preview, Game, Fetching }; // Fetching: stopped, the rest is still coming from the game
    struct SessionPart {
        bool ok = false, refused = false; // refused: failed at once, GameSigns
        int status = 0;
        uint64_t first = 0, next = 0;
        std::string head, data;
    };
    struct Encoded {
        std::string clip, codec, bytes, error;
        double before = 0.0, after = 0.0;
        bool ok = false, old = false;
    };
    const Instance* watchedGame() const; // the first that is ticked
    void startSession();
    void stopSession();
    void updateSession();
    void finishSession();
    void openSession();
    void dropSession();
    void playSession(bool on);
    void tookSession(FileAsk what, const std::string& path);
    void drawSessionButtons();
    void drawSession();
    void drawCpu();
    void drawBanks();
    void drawCompression(EventDef& e);
    void encodeClip(const std::string& clip, const std::string& codec);
    void updateEncoded();
    void createPlayed(const std::string& name, PlayedKind kind);
    bool sessionUnsaved() const; // also one that is being made
    bool drawSessionLeave(bool ask); // before the project goes: true while it asks
    void updateSwitches();
    void flushSwitches(); // the last chance to send them
    void updateProfiling();
    GameSwitches m_switches;
    GameSwitches::Ask m_switchAsked; // that m_switchJob is about
    std::future<int> m_switchJob;
    SessionState m_sessionState = SessionState::None;
    std::unique_ptr<SessionRecorder> m_recorder;
    std::unique_ptr<SessionReader> m_session; // that is looked at
    std::string m_sessionBytes, m_sessionHead;
    uint64_t m_sessionChunk = 0;  // to ask the game for next
    uint32_t m_sessionPid = 0, m_sessionStream = 0;
    size_t m_sessionPushed = 0;   // samples of the sound given to the stream
    double m_sessionAt = 0.0, m_sessionPoll = 0.0, m_sessionAnswer = 0.0;
    std::vector<float> m_sessionVoices; // over the time bar
    std::future<SessionPart> m_sessionJob;
    bool m_sessionShown = false, m_sessionSaved = true, m_sessionSound = false, m_sessionPlays = false, m_sessionLost = false, m_sessionRecordNext = false, m_sessionFocused = false;
    bool m_sessionEnds = false;    // the request that runs was sent after the game had stopped recording
    bool m_sessionRefused = false; // the last one failed at once
    bool m_sessionReplace = false; // the user agreed that "Open" takes the place of the one that isn't saved
    bool m_sessionLeave = false;   // the project may go without saving it
    bool m_cpuShown = false, m_cpuOn = false;
    uint32_t m_cpuPid = 0; // the game that measures it for us
    double m_cpuAsk = 0.0;
    std::set<std::string> m_banksOff; // unloaded here
    std::string m_settingsText; // mealkit.project
    double m_settingsRead = 0.0;
    std::future<Encoded> m_encodeJob;
    Encoded m_encoded;
    std::string m_encodedFile;
    // Export Event to WAV
    void exportDialog();
    void exportWav(const std::string& path);
    std::string m_exportEvent;
    // Values for the parameters of the selected event, by name. One that isn't here has its default, or is measured (ParamDef::source)
    std::map<std::string, float> m_params;
    std::map<std::string, float> m_gameValues; // what the Mix panel set to listen to curves of buses and snapshots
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
    // One file dialog at a time, and what its answer is for
    void askForFile(std::function<void(const std::string&)> then);
    mkkit::FileDialog m_dialog;
    std::function<void(const std::string&)> m_dialogThen;
    void drawAssets(); // the project's sound files: to hear, and to drag into an event, the music, a recording or another tool
    mkkit::AssetPicker m_assets;
    // Waveforms of the Assets panel, read on a thread of their own. Made in drawAssets, gone before the mixer is
    std::optional<mkkit::Thumbnails> m_clipThumbs;
    std::vector<std::string> m_audioLog; // the mixer's warnings, shown next frame
    std::mutex m_pendingMutex;
};

} // namespace mkaudio::tool
