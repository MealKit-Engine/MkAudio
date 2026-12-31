#pragma once

// Lets a tool's window rest: drawing the same picture 60 or 144 times a second keeps a graphics card and a processor core busy for nothing, next to the
// engine and the game that need them. runSdlApp uses it; an app with its own loop can too.
//   idle.input();                                          // for every event
//   idle.drawn(drawDataHash(*ImGui::GetDrawData()), still); // after ImGui::Render
//   if (int ms = idle.pause(now, focused)) SDL_WaitEventTimeout(nullptr, ms); // before the next frame: input wakes it at once
#include <cstdint>

struct ImDrawData;

namespace mkkit {

// Of everything Dear ImGui is about to draw: equal means the same picture, as long as the textures in it stay the same
std::uint64_t drawDataHash(const ImDrawData& data);

class IdleLoop {
public:
    void input() { m_active = true; }
    // still: the app shows nothing that moves without changing the hash (a preview drawn into a texture does)
    void drawn(std::uint64_t hash, bool still) {
        if (!still || hash != m_hash) m_active = true;
        m_hash = hash;
    }
    // Milliseconds to wait for input before the next frame, 0 = none (go on at the display's rate). now: seconds.
    // Nothing changed for half a second: 10 frames a second. The window has no focus: 30 at most, also while something moves
    int pause(double now, bool focused) {
        if (m_active || m_since < 0.0) m_since = now;
        m_active = false;
        if (now - m_since >= kStillSeconds) return 100;
        return focused ? 0 : 33;
    }

private:
    static constexpr double kStillSeconds = 0.5;
    std::uint64_t m_hash = 0;
    double m_since = -1.0; // the last change
    bool m_active = true;
};

} // namespace mkkit
