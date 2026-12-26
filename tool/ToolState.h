#pragma once

// What the tool remembers about events by their names, and how that follows undo, redo and a reload. Without any drawing.
#include "mkaudio/Events.h"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// ---------------------------------------------------------------- What is selected

template <class Item>
std::string nameOf(const std::vector<Item>& items, int index) {
    return index >= 0 && index < static_cast<int>(items.size()) ? items[static_cast<size_t>(index)].name : std::string();
}
template <class Item>
int indexOf(const std::vector<Item>& items, std::string_view name) {
    const auto at = std::find_if(items.begin(), items.end(), [&](const Item& i) { return i.name == name; });
    return name.empty() || at == items.end() ? -1 : static_cast<int>(at - items.begin());
}

// The name of a playing sound, as the mixer has it: that of its event, also for a copy of it that only the preview has. Empty: a file alone
inline constexpr char kCopyMark = '\x02', kFileMark = '\x01';
inline std::string eventBehind(std::string_view name) { return name.empty() || name.front() == kFileMark ? std::string() : std::string(name.substr(0, name.find(kCopyMark))); }

// "synth-123.wav", "shipped-123.ogg": files in the user's folder that were made only to be heard
inline bool heardFile(std::string_view name) {
    const size_t digits = name.starts_with("synth-") ? 6 : name.starts_with("shipped-") ? 8 : 0;
    const size_t dot = name.find('.');
    return digits > 0 && dot != std::string_view::npos && dot > digits && name.substr(digits, dot - digits).find_first_not_of("0123456789") == std::string_view::npos;
}

// The place of `name` in a list that was read again. Gone: what is at its place now (`was`), -1 when the list is empty or nothing was selected
template <class Item>
int carryIndex(const std::vector<Item>& items, const std::string& name, int was) {
    if (const int at = indexOf(items, name); at >= 0) return at;
    return was < 0 ? -1 : std::min(was, static_cast<int>(items.size()) - 1);
}

// Several events: primary is the one that is shown, also are the others. When the primary one is gone another of them takes its place, so an edit
// never reaches an event that wasn't selected as long as one of them is there
template <class Item>
int carrySelection(const std::vector<Item>& items, const std::string& primary, int was, std::vector<std::string>& also) {
    std::erase_if(also, [&](const std::string& name) { return name == primary || indexOf(items, name) < 0; });
    if (indexOf(items, primary) < 0 && !also.empty()) {
        const int next = indexOf(items, also.back());
        also.pop_back();
        return next;
    }
    return carryIndex(items, primary, was);
}

// ---------------------------------------------------------------- What each event was

struct Version {
    EventDef event;
    std::string time, text, summary;
    int changes = 0; // lines
};

struct Renamed {
    std::string from, to;
};

// The versions of each event in this run. An undo is a step from one text of the file to another: a rename in it takes the versions along, and what
// a deleted event left behind under a name comes back with that event, not with another one that got its name
class Versions {
public:
    using List = std::deque<Version>;

    const List* of(const std::string& event) const {
        const auto at = m_lists.find(event);
        return at == m_lists.end() ? nullptr : &at->second;
    }
    size_t bytes() const { return m_bytes; }
    void clear() { *this = {}; }

    // first: how the event was before its first change, taken when there is nothing of it yet
    void add(const std::string& event, Version first, Version next) {
        List& list = m_lists[event];
        if (list.empty()) push(list, std::move(first));
        push(list, std::move(next));
        if (list.size() > kEach) drop(list);
        while (m_bytes > kBytes) { // the longest list gives
            const auto longest = std::max_element(m_lists.begin(), m_lists.end(), [](const auto& a, const auto& b) { return a.second.size() < b.second.size(); });
            if (longest == m_lists.end() || longest->second.size() < 2) break;
            drop(longest->second);
        }
    }

    void renamed(const std::string& from, const std::string& to) {
        if (from == to) return;
        m_open.push_back({from, to, {}});
        apply(m_open.back(), true);
    }
    // A new event: what an earlier one of this name was is not its past
    void created(const std::string& event) {
        const bool here = std::any_of(m_open.begin(), m_open.end(), [&](const Change& c) { return c.to == event; });
        if (here || !of(event)) return;
        m_open.push_back({{}, event, {}});
        apply(m_open.back(), true);
    }
    // The texts of the file before and after the edit that did it
    void commit(const std::string& before, const std::string& after) {
        if (m_open.empty()) return;
        m_steps.push_back({keyOf(before), keyOf(after), std::exchange(m_open, {}), true});
        if (m_steps.size() > kSteps) m_steps.pop_front();
    }
    // An undo or redo from one text to another. The renames it does, in order
    std::vector<Renamed> step(const std::string& now, const std::string& next) {
        std::vector<Renamed> out = takeBack(m_open); // one that never became a step of the undo list
        m_open.clear();
        const Key a = keyOf(now), b = keyOf(next);
        for (auto s = m_steps.rbegin(); s != m_steps.rend(); ++s) {
            if (s->done ? !(s->after == a && s->before == b) : !(s->before == a && s->after == b)) continue;
            if (s->done) {
                for (Renamed& r : takeBack(s->changes)) out.push_back(std::move(r));
            } else {
                for (Change& c : s->changes) {
                    apply(c, true);
                    if (!c.from.empty()) out.push_back({c.from, c.to});
                }
            }
            s->done = !s->done;
            break;
        }
        return out;
    }

private:
    static constexpr size_t kEach = 100, kBytes = 8u << 20, kSteps = 200;
    struct Change {
        std::string from, to; // from empty: a new event
        List aside;           // what was under `to`
    };
    using Key = std::pair<size_t, size_t>;
    struct Step {
        Key before, after;
        std::vector<Change> changes;
        bool done = true;
    };
    static Key keyOf(const std::string& text) { return {std::hash<std::string>{}(text), text.size()}; }

    void push(List& list, Version v) {
        m_bytes += v.text.size();
        list.push_back(std::move(v));
    }
    void drop(List& list) {
        m_bytes -= list.front().text.size();
        list.pop_front();
    }
    List take(const std::string& event) {
        const auto at = m_lists.find(event);
        if (at == m_lists.end()) return {};
        List out = std::move(at->second);
        m_lists.erase(at);
        for (const Version& v : out) m_bytes -= v.text.size();
        return out;
    }
    void put(const std::string& event, List list) {
        if (list.empty()) return;
        for (const Version& v : list) m_bytes += v.text.size();
        m_lists[event] = std::move(list);
    }
    void apply(Change& c, bool forward) {
        List here = take(c.to);
        if (c.from.empty()) { // the new event's own ones wait for a redo
            put(c.to, std::exchange(c.aside, std::move(here)));
        } else if (forward) {
            c.aside = std::move(here);
            put(c.to, take(c.from));
        } else {
            put(c.from, std::move(here));
            put(c.to, std::exchange(c.aside, {}));
        }
    }
    std::vector<Renamed> takeBack(std::vector<Change>& changes) {
        std::vector<Renamed> out;
        for (auto c = changes.rbegin(); c != changes.rend(); ++c) {
            apply(*c, false);
            if (!c->from.empty()) out.push_back({c->to, c->from});
        }
        return out;
    }

    std::map<std::string, List> m_lists; // the newest last
    size_t m_bytes = 0;                  // of their texts
    std::vector<Change> m_open;          // since the last commit()
    std::deque<Step> m_steps;
};

// ---------------------------------------------------------------- A running game that hears edits

enum class PreviewState : uint8_t {
    Off,      // no answer yet, or nothing to hear
    On,
    Old,      // an engine that doesn't know it: saving is how it hears changes
    Taken,    // another tool previews there. The next edit takes it back
    Refused,  // the file has an error; what was heard before goes on
    TooLarge, // over what the game takes
    NoAudio,
    NoAnswer,
};

// 409, in the engine's words: "another tool is previewing", or "no preview" when ours ended there
inline bool takenByAnother(std::string_view error) { return error.find("another") != std::string_view::npos; }

// "Play in game" with unsaved edits. Wait: the game gets them, or an answer is still due; Save: it can only have them from the file
enum class PlayNeeds : uint8_t { Wait, Save };
inline PlayNeeds playNeeds(bool preview, const std::vector<PreviewState>& games) {
    if (!preview) return PlayNeeds::Save;
    const bool save = std::any_of(games.begin(), games.end(), [](PreviewState s) {
        return s == PreviewState::Old || s == PreviewState::Taken || s == PreviewState::Refused || s == PreviewState::TooLarge;
    });
    return save ? PlayNeeds::Save : PlayNeeds::Wait;
}

} // namespace mkaudio::tool
