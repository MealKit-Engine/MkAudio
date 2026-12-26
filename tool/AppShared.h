#pragma once

// What App.cpp and the panels in their own files share: glyphs, paths, clips of an event, docking of a panel a saved layout doesn't know.
#include "Mixing.h" // the buses
#include "mkaudio/Mixer.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// Glyphs from engine docs/TOOL_DESIGN.md section 2 (Fluent UI System Icons, names in comments)
inline constexpr const char* kIconAdd = "\xEF\x84\x89";    // add
inline constexpr const char* kIconRemove = "\xEE\xAF\x90"; // subtract remove from a list
inline constexpr const char* kIconCopy = "\xEF\x8C\xAB";   // copy
inline constexpr const char* kIconUp = "\xEF\x86\x9B";     // arrow_up move up
inline constexpr const char* kIconPlay = "\xEF\x98\x85";   // play
inline constexpr const char* kIconStop = "\xEF\x9C\xAA";   // stop
inline constexpr const char* kIconPause = "\xEF\x96\xA1";  // pause
inline constexpr const char* kIconLoop = "\xEF\x85\xB1";   // arrow_repeat_all loop: the preview, an event, a music track
inline constexpr const char* kIconMore = "\xEE\xA0\xA4";   // more_horizontal
inline constexpr const char* kIconLaunch = "\xEF\x96\x82"; // open open in its program
inline constexpr const char* kIconRefresh = "\xEF\x84\xBD"; // arrow_clockwise start over
// Panel tabs (engine docs/TOOL_DESIGN.md section 2 "Panels")
inline constexpr const char* kIconAudio = "\xEE\xAD\x82";     // speaker_2 Events
inline constexpr const char* kIconInspector = "\xEE\xA2\xBD"; // panel_right Event
inline constexpr const char* kIconLayers = "\xEF\x93\x8B";    // layer MapLayers: Buses
inline constexpr const char* kIconPreview = "\xEF\x8D\x99";   // desktop
inline constexpr const char* kIconMusic = "\xEE\xA1\x94";     // music_note_2 MusicNote
inline constexpr const char* kIconVolume = "\xEE\xAD\x82";    // speaker_2 Mix
inline constexpr const char* kIconLoudness = "\xEF\x93\x87";  // the Stats glyph: Loudness
inline constexpr const char* kIconConnect = "\xEE\xA6\x99";   // plug_connected Live
inline constexpr const char* kIconProblems = "\xEF\xA1\xA9";  // warning Problems
inline constexpr const char* kIconProfiler = "\xEE\xB6\x83";  // timeline Profiler
inline constexpr const char* kIconTimeline = "\xEE\xB6\x83";  // timeline Timeline
inline constexpr const char* kIconBoard = "\xEE\x85\x96";     // board Soundboard
inline constexpr const char* kIconTopView = "\xEF\x9E\x81";   // target Top view
inline constexpr const char* kIconFolderAdd = "\xEF\x90\x98"; // folder New folder
inline constexpr const char* kIconHistory = "\xEF\x91\xBE";   // history versions of an event
inline constexpr const char* kIconCompare = "\xEE\xAD\xA0";   // split_vertical compare two versions
// Parts of an event
inline constexpr const char* kIconOptions = "\xEF\x96\x87"; // options the settings of a row
inline constexpr const char* kIconFit = "\xEE\xBA\x8C";     // zoom_fit all of the timeline
inline constexpr const char* kIconFlag = "\xEF\x90\x8B";    // flag marker

inline std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

inline std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

// Loudness over time, mirrored around the middle. played (0..1): the part before it is drawn in the accent color (App.cpp)
void drawWave(ImDrawList& draw, ImVec2 min, ImVec2 max, const std::vector<float>& peaks, float step, float played = -1.0f);

// 1 up to min, 0 at max: the runtime's own curve (App.cpp). d: the distance of the preview
void attenuationPlot(Falloff falloff, float minDistance, float maxDistance, float d);

// The dialogue lines playing and waiting as a section of the current panel; nothing when there are none (Transport.cpp)
void drawLines(const std::vector<LineInfo>& lines);

// Sounds without a file (SynthEditor.cpp)
const char* synthKeyText(std::string_view key); // "Strength"
std::string synthText(const SynthDef& def);     // "Wind"

// Events that are made of parts (EventPresets.cpp)
const char* containerText(Container c);
int clipCount(const EventDef& e); // in the plain list and in the parts
const ClipRef* clipAt(const EventDef& e, size_t index); // of the plain list, or the first of the parts; null: no clip

std::string textOf(const EventDef& e); // everything an event holds: the same text, the same event (EventPresets.cpp)

// Objects of one kind as the file has them: the same text, the same objects
template <class T>
std::string kindText(std::vector<T> EventDef::*kind, std::vector<T> items) {
    EventDef e;
    e.name = "x";
    e.*kind = std::move(items);
    return textOf(e);
}
template <class T>
bool differs(std::vector<T> EventDef::*kind, const std::vector<T>& a, const std::vector<T>& b) {
    return kindText(kind, a) != kindText(kind, b);
}

template <class T>
const T* named(const std::vector<T>* items, const std::string& name) {
    if (!items) return nullptr;
    const auto at = std::find_if(items->begin(), items->end(), [&](const T& i) { return i.name == name; });
    return at == items->end() ? nullptr : &*at;
}

// Fields of the event editor (EventParams.cpp). idField: the name of a part of an event, applied when typing ends, and only if it is free; true when
// it changed. music: words with a meaning in music are refused too. dragged: a value the mouse just changed gets a short number, a typed one stays
bool idField(std::string& id, const std::function<bool(const std::string&)>& free, std::string& error, bool music = false);
void dragged(float& v, float range);

// A name field that only takes valid, unused names; the renaming happens when editing ends. status: why not (App.cpp)
bool nameField(const char* label, std::string& name, char* buf, size_t size, int& editing, int index, const std::function<bool(const std::string&)>& taken,
               std::string& status, const char* tooltip = nullptr);

// The buses to choose from, with `master` also that one (App.cpp)
bool busCombo(const char* label, std::string& bus, const EventFile& file, bool allowNone, bool master = false);

// The semibold font while a value isn't its preset's (EventPresets.cpp)
struct OwnFont {
    explicit OwnFont(bool own);
    ~OwnFont();
    OwnFont(const OwnFont&) = delete;
    OwnFont& operator=(const OwnFont&) = delete;

private:
    bool m_on;
};

// Windows added after a layout was saved (imgui.ini) open as tabs next to the Event window
inline void dockWithEvent() {
    if (const ImGuiWindow* event = ImGui::FindWindowByName("###Event"); event && event->DockId) ImGui::SetNextWindowDockID(event->DockId, ImGuiCond_FirstUseEver);
}

} // namespace mkaudio::tool
