#pragma once

// The parts of an event in the event file (format 3): header lines ("clip boom sounds/boom.wav"), dotted keys ("boom.volume 0.8") and what an event
// inherits from its preset. Events.cpp has the blocks and the plain keys.
#include "mkaudio/Events.h"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace mkaudio {

constexpr size_t kMaxItems = 1024; // parts of one kind in one event

struct EventLine {
    uint32_t number = 0;
    std::string_view key, value;
};
using EventNote = std::function<void(uint32_t line, bool error, std::string text)>; // one message

// Reads the part lines of one event block into an event that holds its preset's values (or the defaults)
class ItemReader {
public:
    // Reads the header lines. They replace the inherited parts of their kind
    ItemReader(EventDef& event, const std::vector<EventLine>& lines, const EventNote& note);
    bool read(const EventLine& line); // the other lines, in file order. false: not a part line

private:
    enum class Kind : uint8_t { Param, Modulator, Curve, Node, Marker, Effect, Send, Condition, Cue, Action };
    static constexpr size_t kKinds = 10;
    struct Slot {
        Kind kind;
        size_t index;
        uint32_t line; // of its header
    };
    static int kindOf(std::string_view header); // -1: not a header
    static int kindNamed(std::string_view plural);
    void index();
    void declare(EventDef& own, Kind kind, const EventLine& line);
    void set(const EventLine& line, size_t dot);

    EventDef& m_event;
    const EventNote& m_note;
    std::unordered_map<std::string, Slot> m_ids;
    bool m_indexed = false, m_full[kKinds] = {};
};

// The part lines of an event: all of them, or what differs from its preset
void writeItems(std::string& out, const EventDef& event, const EventDef* base);
bool hasItems(const EventDef& event);
// The part half of applyChange. The bases are the presets, or null
void applyItems(const EventDef& before, const EventDef* beforeBase, const EventDef& after, const EventDef* afterBase, EventDef& target, const EventDef* targetBase,
                const std::function<void(const std::string& text)>& lost);

// "parameter" and "curve" lines of a mixbus or snapshot block, with the "<id>.<key>" lines of the parameters (Events.cpp)
void readValueItems(std::vector<ParamDef>& params, std::vector<CurveDef>& curves, const std::vector<EventLine>& lines, const char* what, const EventNote& note);
void writeValueItems(std::string& out, const std::vector<ParamDef>& params, const std::vector<CurveDef>& curves);

// A curve's target: what of the sound it moves, and the part or effect it is of (empty: the event). "send.<bus>" is one value, whatever dots the bus has
struct CurveTarget {
    std::string_view part, value;
};
CurveTarget splitTarget(std::string_view target);

// Which preset is made from which
struct PresetGraph {
    explicit PresetGraph(const std::vector<EventDef>& presets);
    int find(const std::string& name) const; // -1: none
    // The preset an event is made from: null without one, or if it isn't there
    const EventDef* baseOf(const EventDef& event) const;
    // The same for a preset. One that leads back to itself has no base
    const EventDef* baseOfPreset(size_t index) const;

    const std::vector<EventDef>& presets;
    std::unordered_map<std::string, uint32_t> names;
    std::vector<int> bases;      // by index, -1: none
    std::vector<bool> loops;     // leads back to itself
    std::vector<uint32_t> order; // every preset after its base
};

} // namespace mkaudio
