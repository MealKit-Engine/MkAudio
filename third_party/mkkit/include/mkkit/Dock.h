#pragma once

// The dock space of a work screen, with one panel filling it when asked (engine docs/TOOL_DESIGN.md section 4 "Panels"): a double
// click on a tab, "Maximize Panel" (Shift+Space, the panel under the mouse), and the button at the end of the maximized panel's tab row
// brings the layout back. Shell.h owns one and adds the command; an app calls overViewport instead of ImGui::DockSpaceOverViewport.
#include <imgui.h>

#include <string>
#include <vector>

struct ImGuiContextHook;
struct ImGuiWindow;

namespace mkkit {

class DockArea {
public:
    bool iconFont = true; // false (it didn't load): the restore button shows its name

    DockArea() = default;
    ~DockArea();
    DockArea(const DockArea&) = delete;
    DockArea& operator=(const DockArea&) = delete;

    // ImGui::DockSpaceOverViewport. With ImGuiDockNodeFlags_PassthruCentralNode and nothing docked in the middle (a 3D view drawn
    // behind the panels), the view itself can be maximized too: every panel is hidden (viewMaximized)
    ImGuiID overViewport(ImGuiID id, ImGuiDockNodeFlags flags);

    // For a host that submits its own dock space: begin() before it, and its result added to the dock space's flags; end() after
    // it, before the panels are drawn
    ImGuiDockNodeFlags begin(ImGuiID mainId, bool view = false);
    void end();

    // From the next begin() on (the rest of this frame keeps its layout)
    void toggle();                       // back to the layout, or the panel under the mouse, else the focused one
    void toggle(const char* windowName); // back to the layout, or this window

    bool maximized() const { return m_view || !m_name.empty(); }
    bool panelMaximized() const { return !m_name.empty(); } // the view behind the panels is covered
    bool viewMaximized() const { return m_view; }
    bool used() const { return m_main != 0; }

    // Before the app lays its panels out again or loads a layout: the old one isn't brought back
    void reset();

    // Panels the user can close. name: the window's id without ### and its command's name. Gives Begin's p_open (the tab's close
    // button), or nullptr while closed: the app then draws nothing of it. Which ones are closed is kept in the layout file
    //     bool* open = m_shell.dock.panel("Files"); if (!open) return;
    bool* panel(const char* name);
    // Before Begin of a panel a newer version of the app brings: people whose saved layout doesn't have it find it as a tab beside this one
    void firstBeside(const char* name) const;
    void show(const char* name);  // opened if closed, and in front: instead of ImGui::SetWindowFocus
    void close(const char* name);
    void openAll();               // with "Reset layout"
    bool isOpen(const char* name) const;
    // The layout to keep (Dear ImGui's ini text): the one from before maximizing
    std::string layoutText() const;
    // Takes over a layout kept with layoutText from the next frame on, with the panels that were closed in it (Shell.h "Layouts")
    void load(std::string layout);

private:
    friend class Shell;
    struct Panel {
        std::string name;
        bool open = true, saved = true; // saved: what the layout file was last told
    };
    struct Panels {
        std::vector<Panel> list;
        bool keep = false; // the layout of before maximizing is being read: what was closed since stays closed
        Panel& find(const char* name);
    };
    void attach(); // context hook and layout file section; before the first frame, which reads the file
    static void beforeFrame(ImGuiContext* context, ImGuiContextHook* hook);
    void maximize(const char* windowName);
    void restore(const char* focus = nullptr);
    void keepLayoutFile(bool keep);
    bool hiddenPanel(const ImGuiWindow* window) const;
    const char* target() const; // the window toggle() maximizes; "" the view, nullptr nothing

    Panels m_panels;
    ImGuiID m_main = 0;
    bool m_hasView = false;     // the middle of the dock space shows the app's own picture
    std::string m_name;         // the maximized window, empty: none
    bool m_view = false;        // the view is maximized
    bool m_restoring = false;   // the old layout is read before the next frame
    bool m_loading = false;     // with m_restoring: it is another one, load()
    std::string m_layout;       // ini text from before maximizing
    const char* m_iniFile = nullptr; // io.IniFilename while a panel is maximized: that state is never written to the user's layout
    bool m_asked = false;
    std::string m_askedName;    // with m_asked: this window; empty: the one toggle() finds
    std::string m_focus;        // brought to the front for m_focusFrames (its dock tab exists a frame later)
    int m_focusFrames = 0;
    ImGuiID m_lastPanel = 0;    // the docked window that had the focus, for the command run from a menu
    ImGuiContext* m_context = nullptr;
    ImGuiID m_hook = 0;
};

} // namespace mkkit
