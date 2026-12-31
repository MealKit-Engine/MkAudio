#include "mkkit/Dock.h"

#include "mkkit/Controls.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"

#include <imgui_internal.h> // dock nodes, window list, context hooks, settings handlers

#include <cstring>
#include <utility>

namespace mkkit {
namespace {

constexpr const char* kIconRestore = "\xEE\x9A\x87"; // full_screen_minimize
constexpr const char* kRestoreTip = trn("Restore the layout (double-click the tab)");

ImGuiID maximizedId() { return ImHashStr("MkKitMaximized"); }

// The docked window whose tab is under the mouse. HoveredIdPreviousFrame: begin() runs before any item of this frame
const ImGuiWindow* tabUnderMouse() {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (!g.HoveredIdPreviousFrame) return nullptr;
    for (const ImGuiWindow* window : g.Windows)
        if (window->DockIsActive && window->TabId == g.HoveredIdPreviousFrame) return window;
    return nullptr;
}

bool canDock(const ImGuiWindow& window) {
    return !(window.Flags & (ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_Popup | ImGuiWindowFlags_Tooltip |
                             ImGuiWindowFlags_ChildWindow | ImGuiWindowFlags_ChildMenu | ImGuiWindowFlags_Modal));
}

} // namespace

DockArea::~DockArea() {
    if (!m_hook || ImGui::GetCurrentContext() != m_context) return;
    ImGui::RemoveContextHook(m_context, m_hook);
    static Panels last; // the context still writes the layout file when it is destroyed
    last = m_panels;
    if (ImGuiSettingsHandler* handler = ImGui::FindSettingsHandler("MkKit"); handler && handler->UserData == &m_panels) handler->UserData = &last;
}

DockArea::Panel& DockArea::Panels::find(const char* name) {
    for (Panel& p : list)
        if (p.name == name) return p;
    list.push_back({name});
    return list.back();
}

void DockArea::attach() {
    if (m_hook || !ImGui::GetCurrentContext()) return;
    m_context = ImGui::GetCurrentContext();
    ImGuiContextHook hook;
    hook.Type = ImGuiContextHookType_NewFramePre;
    hook.Callback = &DockArea::beforeFrame;
    hook.UserData = this;
    m_hook = ImGui::AddContextHook(m_context, &hook);

    // The closed panels, in Dear ImGui's layout file: "[MkKit][Panels]" and a line "Closed=<name>" for each
    ImGui::RemoveSettingsHandler("MkKit"); // an earlier one of this context
    ImGuiSettingsHandler handler;
    handler.TypeName = "MkKit";
    handler.TypeHash = ImHashStr("MkKit");
    handler.UserData = &m_panels;
    handler.ReadInitFn = [](ImGuiContext*, ImGuiSettingsHandler* h) { // a layout with no such line has every panel open
        Panels& panels = *static_cast<Panels*>(h->UserData);
        if (panels.keep) return;
        for (Panel& p : panels.list) p.open = p.saved = true;
    };
    handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* h, const char* name) -> void* {
        return std::strcmp(name, "Panels") == 0 ? h->UserData : nullptr;
    };
    handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
        Panels& panels = *static_cast<Panels*>(entry);
        if (panels.keep || std::strncmp(line, "Closed=", 7) != 0) return;
        Panel& p = panels.find(line + 7);
        p.open = p.saved = false;
    };
    handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* h, ImGuiTextBuffer* out) {
        bool any = false;
        for (const Panel& p : static_cast<Panels*>(h->UserData)->list) {
            if (p.open) continue;
            if (!std::exchange(any, true)) out->append("[MkKit][Panels]\n");
            out->appendf("Closed=%s\n", p.name.c_str());
        }
        if (any) out->append("\n");
    };
    ImGui::AddSettingsHandler(&handler);
}

bool* DockArea::panel(const char* name) {
    Panel& p = m_panels.find(name);
    if (p.open != p.saved) {
        p.saved = p.open;
        ImGui::MarkIniSettingsDirty();
    }
    return p.open ? &p.open : nullptr;
}

void DockArea::firstBeside(const char* name) const {
    const ImGuiWindow* other = ImGui::FindWindowByName((std::string("###") + name).c_str());
    if (other && other->DockId) ImGui::SetNextWindowDockID(other->DockId, ImGuiCond_FirstUseEver);
}

void DockArea::show(const char* name) {
    Panel& p = m_panels.find(name);
    const bool wasOpen = std::exchange(p.open, true);
    const std::string window = std::string("###") + name;
    if (maximized() && !m_restoring && (m_name.empty() || ImHashStr(m_name.c_str()) != ImHashStr(window.c_str()))) {
        restore(window.c_str());
    } else if (wasOpen && !m_restoring) {
        ImGui::SetWindowFocus(window.c_str());
    } else { // its dock tab exists a frame after it is drawn again
        m_focus = window;
        m_focusFrames = 3;
    }
}

void DockArea::close(const char* name) { m_panels.find(name).open = false; }

void DockArea::openAll() {
    for (Panel& p : m_panels.list) p.open = true;
}

bool DockArea::isOpen(const char* name) const {
    for (const Panel& p : m_panels.list)
        if (p.name == name) return p.open;
    return true;
}

// Dear ImGui reads a layout only between frames
void DockArea::beforeFrame(ImGuiContext*, ImGuiContextHook* hook) {
    DockArea& self = *static_cast<DockArea*>(hook->UserData);
    if (!self.m_restoring) return;
    const std::string layout = self.m_layout;
    const bool loading = self.m_loading;
    self.reset();
    self.m_panels.keep = !loading;
    ImGui::LoadIniSettingsFromMemory(layout.c_str(), layout.size());
    self.m_panels.keep = false;
    if (loading) ImGui::MarkIniSettingsDirty();
}

void DockArea::load(std::string layout) {
    attach();
    if (panelMaximized()) keepLayoutFile(true);
    m_name.clear();
    m_view = false;
    m_layout = std::move(layout);
    m_restoring = m_loading = true;
}

// The file on disk stays the user's layout while a panel is maximized, so a quit now opens with it next time
void DockArea::keepLayoutFile(bool keep) {
    ImGuiIO& io = ImGui::GetIO();
    if (!keep) {
        if (io.IniFilename) ImGui::SaveIniSettingsToDisk(io.IniFilename);
        m_iniFile = io.IniFilename;
        io.IniFilename = nullptr;
    } else if (m_iniFile) {
        io.IniFilename = m_iniFile;
        m_iniFile = nullptr;
    }
}

void DockArea::reset() {
    if (panelMaximized()) keepLayoutFile(true);
    m_name.clear();
    m_layout.clear();
    m_view = m_restoring = m_loading = m_asked = false;
}

std::string DockArea::layoutText() const {
    if (panelMaximized()) return m_layout;
    std::size_t size = 0;
    const char* text = ImGui::SaveIniSettingsToMemory(&size);
    return std::string(text, size);
}

void DockArea::toggle() {
    m_asked = true;
    m_askedName.clear();
}

void DockArea::toggle(const char* windowName) {
    m_asked = true;
    m_askedName = windowName;
}

const char* DockArea::target() const {
    const ImGuiContext& g = *ImGui::GetCurrentContext();
    if (const ImGuiWindow* tab = tabUnderMouse()) return tab->Name;
    if (const ImGuiWindow* under = g.HoveredWindow ? g.HoveredWindow->RootWindow : nullptr) {
        if (under->DockIsActive || canDock(*under)) return under->Name;
    } else if (m_hasView) {
        const ImGuiDockNode* middle = ImGui::DockBuilderGetCentralNode(m_main);
        if (middle && ImGui::IsMousePosValid() && middle->Rect().Contains(g.IO.MousePos)) return "";
    }
    if (const ImGuiWindow* last = ImGui::FindWindowByID(m_lastPanel); last && last->WasActive) return last->Name;
    return m_hasView ? "" : nullptr;
}

namespace {

ImGuiDockNode* findCentralNode(ImGuiDockNode* node) {
    if (!node || node->IsCentralNode()) return node;
    ImGuiDockNode* found = findCentralNode(node->ChildNodes[0]);
    return found ? found : findCentralNode(node->ChildNodes[1]);
}

// Taking a window out of the layout can fold a split and free its nodes. Dear ImGui sets the root's pointer to the central node
// again only when the dock space updates, which it doesn't while a panel is maximized: DockBuilderGetCentralNode (the kit's and the
// apps') would read freed memory until then.
void refreshCentralNode(ImGuiID mainId) {
    if (ImGuiDockNode* root = ImGui::DockBuilderGetNode(mainId)) root->CentralNode = findCentralNode(root);
}

} // namespace

void DockArea::maximize(const char* windowName) {
    if (!windowName) return;
    if (!*windowName) {
        m_view = true;
        ImGui::FocusWindow(nullptr); // a hidden panel must not keep the keyboard
        return;
    }
    m_layout = layoutText();
    keepLayoutFile(false);
    m_name = windowName;
    const ImGuiID id = maximizedId();
    if (!ImGui::DockBuilderGetNode(id)) {
        ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(id, ImGui::GetMainViewport()->WorkSize);
    }
    ImGui::DockBuilderDockWindow(windowName, id);
    ImGui::DockBuilderFinish(id);
    refreshCentralNode(m_main);
    m_focus = windowName;
    m_focusFrames = 3;
}

void DockArea::restore(const char* focus) {
    m_focus = focus ? focus : m_name;
    m_focusFrames = m_focus.empty() ? 0 : 3;
    if (m_view) m_view = false;
    else m_restoring = true; // this frame still shows the maximized panel
}

bool DockArea::hiddenPanel(const ImGuiWindow* window) const {
    if (!window) return false;
    const ImGuiDockNode* node = window->RootWindow->DockNode;
    return node && ImGui::DockNodeGetRootNode(const_cast<ImGuiDockNode*>(node))->ID == m_main;
}

ImGuiDockNodeFlags DockArea::begin(ImGuiID mainId, bool view) {
    ImGuiContext& g = *ImGui::GetCurrentContext();
    attach();
    m_main = mainId;
    const ImGuiDockNode* middle = view ? ImGui::DockBuilderGetCentralNode(mainId) : nullptr;
    m_hasView = middle && middle->Windows.empty();

    if (!m_restoring) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            const ImGuiWindow* floating = g.HoveredWindow;
            if (const ImGuiWindow* tab = tabUnderMouse()) {
                toggle(tab->Name);
            } else if (floating && !g.HoveredIdPreviousFrame && !floating->DockIsActive && canDock(*floating) &&
                       floating->TitleBarRect().Contains(g.IO.MousePos)) {
                toggle(floating->Name); // a floating panel's title bar does the same as a tab, instead of rolling the window up
                ImGui::SetKeyOwner(ImGuiKey_MouseLeft, maximizedId());
            }
        }
        if (panelMaximized()) {
            const ImGuiWindow* window = ImGui::FindWindowByName(m_name.c_str());
            if (window && window->DockId != maximizedId()) reset(); // dragged off: it floats and the other panels come back
            else if (window && !window->WasActive) restore("");     // closed by its tab: the others come back, nothing to focus
        }
        // A command or a click asked for another panel: it would come to the front of a layout nobody sees
        if (maximized() && !m_restoring && m_focusFrames == 0 && hiddenPanel(g.NavWindow)) {
            const std::string asked = g.NavWindow->RootWindow->Name;
            restore(asked.c_str());
        }
        if (m_asked && !m_restoring) {
            const std::string name = m_askedName;
            if (maximized()) restore();
            else maximize(name.empty() ? target() : name.c_str());
        }
        m_asked = false;
    }

    if (m_focusFrames > 0 && !m_restoring) {
        --m_focusFrames;
        ImGui::SetWindowFocus(m_focus.c_str());
    }
    if (!g.NavWindow) m_lastPanel = 0;
    else if (const ImGuiWindow* root = g.NavWindow->RootWindow; root->DockIsActive || canDock(*root)) m_lastPanel = root->ID;
    // Space also presses the item that has the keyboard: with Shift it is only the shortcut
    if (g.IO.KeyShift) ImGui::SetKeyOwner(ImGuiKey_Space, maximizedId());
    return maximized() ? ImGuiDockNodeFlags_KeepAliveOnly : ImGuiDockNodeFlags_None;
}

void DockArea::end() {
    if (!maximized()) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    if (m_view) { // no tab row to hold the button: the view's top right corner
        const float gap = 8.0f * ImGui::GetStyle().FontScaleDpi;
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x - gap, vp->WorkPos.y + gap), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
        if (ImGui::Begin("##restoreView", nullptr,
                         ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                             ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav) &&
            iconButton(kIconRestore, kitText("Restore the layout"), {.iconFont = iconFont}))
            toggle();
        ImGui::End();
        return;
    }
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::SetNextWindowViewport(vp->ID);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    // In front of the main host, whose hidden panels would otherwise still take the mouse. Clear like it: a panel may show what
    // the app drew behind the windows (the editor's viewport)
    const ImGuiWindow* shown = ImGui::FindWindowByName("##MaximizedHost");
    if (!shown || !shown->WasActive) ImGui::SetNextWindowFocus();
    ImGui::Begin("##MaximizedHost", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoNavFocus |
                     ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar(3);
    ImGui::DockSpace(maximizedId(), ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_NoDockingSplit);
    ImGui::End();
    // The way back in sight: a double click that was not meant hides every other panel
    if (ImGuiDockNode* node = ImGui::DockBuilderGetNode(maximizedId()); node && ImGui::DockNodeBeginAmendTabBar(node)) {
        const std::string label = std::string(iconFont ? kIconRestore : kitText("Restore the layout")) + "###restore";
        if (ImGui::TabItemButton(label.c_str(), ImGuiTabItemFlags_Trailing | ImGuiTabItemFlags_NoTooltip)) toggle();
        ImGui::SetItemTooltip("%s", kitText(kRestoreTip));
        ImGui::DockNodeEndAmendTabBar();
    }
}

ImGuiID DockArea::overViewport(ImGuiID id, ImGuiDockNodeFlags flags) {
    // The id DockSpaceOverViewport makes itself from 0 is only known inside its window: the one of the last frame
    const ImGuiDockNodeFlags keep = m_main || id ? begin(id ? id : m_main, (flags & ImGuiDockNodeFlags_PassthruCentralNode) != 0)
                                                 : ImGuiDockNodeFlags_None;
    m_main = ImGui::DockSpaceOverViewport(id, nullptr, flags | keep);
    end();
    return m_main;
}

} // namespace mkkit
