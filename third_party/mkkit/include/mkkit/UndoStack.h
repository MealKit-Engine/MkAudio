#pragma once

// Undo of the suite's documents (the editor's stacks moved here). Header only, no Dear ImGui.
//   History<T>    two stacks of snapshots for a document the app holds itself: push() the state before a change, step()
//                 swaps it with the current one
//   UndoStack<T>  History for a panel that marks changes: mark() when its data changes, settle() each frame after drawing,
//                 so one drag or typed value becomes one step (the snapshot waits until no widget is active)
#include <cstddef>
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
    void push(T before) {
        if constexpr (requires(const T& a, const T& b) { a == b; })
            if (!m_undo.empty() && m_undo.back() == before) return;
        m_undo.push_back(std::move(before));
        if (m_undo.size() > m_limit) m_undo.erase(m_undo.begin());
        m_redo.clear();
    }
    bool canStep(bool back) const { return !(back ? m_undo : m_redo).empty(); }
    // The entry the next step would restore, nullptr if there is none
    const T* peek(bool back) const { return canStep(back) ? &(back ? m_undo : m_redo).back() : nullptr; }
    // One step: `current` goes to the other side and becomes the restored state. false if there's nothing to do
    bool step(bool back, T& current) {
        if (!canStep(back)) return false;
        std::vector<T>& from = back ? m_undo : m_redo;
        (back ? m_redo : m_undo).push_back(std::move(current));
        current = std::move(from.back());
        from.pop_back();
        return true;
    }
    // Moves the next entry to the other side as it is, for a step that isn't a snapshot (the app applies it itself)
    void flip(bool back) {
        if (!canStep(back)) return;
        std::vector<T>& from = back ? m_undo : m_redo;
        (back ? m_redo : m_undo).push_back(std::move(from.back()));
        from.pop_back();
    }

private:
    std::size_t m_limit;
    std::vector<T> m_undo, m_redo; // vectors: a panel holding a stack stays nothrow movable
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
