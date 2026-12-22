#include "mkkit/Shell.h"

#include "mkkit/Controls.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"

#include <imgui_internal.h> // GetTopMostPopupModal

#include <algorithm>
#include <filesystem>
#include <fstream>

namespace mkkit {

void Shell::setup(Translate translate, const std::string& userDir, bool iconFont, std::vector<Command> table) {
    table.push_back({.name = trn("Command Palette"), .chord = keys::kPalette, .run = [this] { palette.open(); },
                     .section = trn("Edit"), .flags = kWhileTyping | kNotInPalette});
    table.push_back({.name = trn("Keyboard Shortcuts"), .chord = keys::kShortcuts,
                     .run = [this] { m_showShortcuts = !m_showShortcuts, m_focus = m_showShortcuts; }, .section = trn("Edit"),
                     .flags = kWhileTyping});
    table.push_back({.name = trn("Maximize Panel"), .chord = keys::kMaximize, .run = [this] { dock.toggle(); }, .section = trn("View"),
                     .available = [this] { return dock.used(); }});
    dock.attach();
    commands.translate = translate;
    commands.set(std::move(table));
    shortcuts.iconFont = dock.iconFont = iconFont;
    if (shortcuts.sections.empty()) shortcuts.sections = {trn("File"), trn("Edit"), trn("View")};
    if (userDir.empty()) return;
    commands.loadShortcuts(userDir + "shortcuts.txt");
    const std::string recent = userDir + "palette_recent.txt";
    const std::filesystem::path path(std::u8string(recent.begin(), recent.end()));
    std::ifstream in(path, std::ios::binary);
    for (std::string line; std::getline(in, line) && palette.recent().size() < 8;)
        if (!line.empty()) palette.recent().push_back(line);
    palette.onRecent = [this, path] {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        for (const std::string& line : palette.recent()) out << line << '\n';
    };
}

void Shell::commandLine(const std::vector<std::string>& queued, const char* paletteQuery) {
    for (const std::string& name : queued) commands.queue(name);
    if (paletteQuery) palette.open(paletteQuery);
}

void Shell::frame(const Palette::Source& source, bool blocked) {
    commands.runShortcuts(blocked || palette.isOpen());
    drawShortcutWindow();
    palette.draw(commands, nullptr, source);
}

void Shell::panelItems(std::initializer_list<const char*> names) {
    for (const char* name : names) {
        const Command* c = commands.find(name);
        IM_ASSERT(c && "a panel without its command");
        if (!c || !Commands::available(*c)) continue;
        const std::string text = std::string(commands.label(name)) + "###" + name, keys = Commands::chordText(c->chord);
        const bool open = dock.isOpen(name);
        if (!ImGui::MenuItem(text.c_str(), keys.empty() ? nullptr : keys.c_str(), open, Commands::enabled(*c))) continue;
        if (open) dock.close(name);
        else commands.run(name);
    }
}

void Shell::drawShortcutWindow() {
    if (!m_showShortcuts) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(font * 36.0f, vp->WorkSize.x * 0.9f), vp->WorkSize.y * 0.75f), ImGuiCond_Appearing);
    if (m_focus) {
        ImGui::SetNextWindowFocus();
        m_focus = false;
    }
    const std::string title = std::string(commands.label("Keyboard Shortcuts")) + "###Shortcuts";
    if (ImGui::Begin(title.c_str(), &m_showShortcuts, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        const bool recording = commands.recording(); // before the list: the Esc that cancels a pick doesn't close the window
        drawShortcutList(commands, shortcuts);
        if (!recording && !ImGui::IsAnyItemActive() && !ImGui::GetTopMostPopupModal() &&
            ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && cancelPressed())
            m_showShortcuts = false;
    }
    ImGui::End();
}

} // namespace mkkit
