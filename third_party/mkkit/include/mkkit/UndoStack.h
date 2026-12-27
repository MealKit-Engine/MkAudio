#pragma once

// Undo of the suite's documents (the editor's stacks moved here). Header only, no Dear ImGui.
//   History<T>    two stacks of snapshots for a document the app holds itself: push() the state before a change, step()
//                 swaps it with the current one. A step has a name for the history panel (HistoryPanel.h): given to push(), or
//                 found by comparing the two states the first time the panel shows it (names())
//   UndoStack<T>  History for a panel that marks changes: mark() when its data changes, settle() each frame after drawing,
//                 so one drag or typed value becomes one step (the snapshot waits until no widget is active)
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace mkkit {

template <class T>
class History {
public:
    explicit History(std::size_t limit = 200) : m_limit(limit) {}

    void clear() {
        m_undo.clear();
        m_redo.clear();
    }
    // A step back to `before`; the redo steps are gone. The same state twice in a row is one step
    void push(T before, std::string name = {}) {
        if constexpr (requires(const T& a, const T& b) { a == b; })
            if (!m_undo.empty() && m_undo.back().state == before) return;
        m_undo.push_back({std::move(before), std::move(name)});
        if (m_undo.size() > m_limit) m_undo.erase(m_undo.begin());
        m_redo.clear();
    }
    bool canStep(bool back) const { return !(back ? m_undo : m_redo).empty(); }
    // The entry the next step would restore, nullptr if there is none
    const T* peek(bool back) const { return canStep(back) ? &(back ? m_undo : m_redo).back().state : nullptr; }
    // One step: `current` goes to the other side and becomes the restored state. false if there's nothing to do
    bool step(bool back, T& current) {
        if (!canStep(back)) return false;
        std::vector<Entry>& from = back ? m_undo : m_redo;
        Entry& entry = from.back();
        (back ? m_redo : m_undo).push_back({std::move(current), std::move(entry.name)}); // the edit between the two keeps its name
        current = std::move(entry.state);
        from.pop_back();
        return true;
    }
    // Moves the next entry to the other side as it is, for a step that isn't a snapshot (the app applies it itself)
    void flip(bool back) {
        if (!canStep(back)) return;
        std::vector<Entry>& from = back ? m_undo : m_redo;
        (back ? m_redo : m_undo).push_back(std::move(from.back()));
        from.pop_back();
    }
    std::size_t steps(bool back) const { return (back ? m_undo : m_redo).size(); }

    // The names of all steps, the oldest first: steps(true) that are done, then the undone ones. describe(before, after) names a step
    // that has none; it is asked once, but every time for the newest one, which may still be going on (a drag)
    template <class Describe>
    std::vector<std::string> names(const T& current, Describe describe) {
        std::vector<std::string> out;
        out.reserve(m_undo.size() + m_redo.size());
        for (std::size_t i = 0; i < m_undo.size(); ++i) {
            Entry& e = m_undo[i];
            const bool newest = i + 1 == m_undo.size();
            if (!e.name.empty()) out.push_back(e.name);
            else if (newest) out.push_back(describe(e.state, current));
            else out.push_back(e.name = describe(e.state, m_undo[i + 1].state));
        }
        for (std::size_t i = m_redo.size(); i-- > 0;) {
            Entry& e = m_redo[i];
            if (e.name.empty()) e.name = describe(i + 1 < m_redo.size() ? m_redo[i + 1].state : current, e.state);
            out.push_back(e.name);
        }
        return out;
    }
    // Steps that aren't snapshots (flip) carry their names from push()
    std::vector<std::string> names() const {
        std::vector<std::string> out;
        out.reserve(m_undo.size() + m_redo.size());
        for (const Entry& e : m_undo) out.push_back(e.name);
        for (std::size_t i = m_redo.size(); i-- > 0;) out.push_back(m_redo[i].name);
        return out;
    }

private:
    struct Entry {
        T state;
        std::string name; // of the edit between this state and the next one towards the present
    };
    std::size_t m_limit;
    std::vector<Entry> m_undo, m_redo; // vectors: a panel holding a stack stays nothrow movable
};

template <class T>
class UndoStack {
public:
    // A document that was just read or rebuilt
    void reset(T now) {
        m_settled = std::move(now);
        m_history.clear();
        m_pending = false;
    }
    void mark() { m_pending = true; }

    template <class Capture>
    void settle(bool widgetActive, Capture capture) {
        if (!m_pending || widgetActive) return;
        m_history.push(std::move(m_settled));
        m_settled = capture();
        m_pending = false;
    }

    bool canStep(bool back) const { return m_history.canStep(back); }
    // Moves one step and gives the snapshot to restore. false if there's nothing to do
    bool step(bool back, T& out) {
        if (!m_history.step(back, m_settled)) return false;
        out = m_settled;
        m_pending = false;
        return true;
    }

private:
    T m_settled{};
    History<T> m_history{100};
    bool m_pending = false;
};

} // namespace mkkit
