#include "mkkit/Shell.h"

#include "mkkit/Controls.h"
#include "mkkit/Form.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <mkcontract/Files.h>

#include <imgui_internal.h> // GetTopMostPopupModal

#include <algorithm>
#include <cstring>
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
    const bool ownSettings = std::any_of(table.begin(), table.end(), [](const Command& c) { return std::strcmp(c.name, "Settings") == 0; });
    if (!ownSettings) table.push_back({.name = trn("Settings"), .chord = keys::kSettings, .run = [this] { settings.open(); }, .section = trn("Edit"), .flags = kWhileTyping});
    table.push_back({.name = trn("Manual"), .chord = keys::kManual, .run = [this] { openManual(); }, .section = trn("Edit"), .flags = kWhileTyping,
                     .available = [this] { return !help.page.empty(); }});
    table.push_back({.name = trn("Save Layout As..."), .run = [this] { m_askLayout = true; }, .section = trn("View"),
                     .available = [this] { return dock.used() && !m_layoutFolder.empty(); }});
    dock.attach();
    commands.translate = translate;
    commands.set(std::move(table));
    shortcuts.iconFont = dock.iconFont = iconFont;
    if (shortcuts.sections.empty()) shortcuts.sections = {trn("File"), trn("Edit"), trn("View")};
    if (userDir.empty()) return;
    m_layoutFolder = userDir + "layouts/";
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
    settings.draw(commands, [this] { showShortcuts(); });
    drawLayoutName();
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

// ---------------------------------------------------------------- Layouts

std::vector<std::string> Shell::layouts() const {
    std::vector<std::string> names;
    if (m_layoutFolder.empty()) return names;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(mkcontract::pathOf(m_layoutFolder), ec), end; !ec && it != end; it.increment(ec))
        if (it->path().extension() == ".ini") names.push_back(mkcontract::utf8Of(it->path().stem()));
    std::sort(names.begin(), names.end());
    return names;
}

std::string Shell::saveLayout(const std::string& name) {
    const auto bad = [](unsigned char c) { return c < 32 || std::strchr("<>:\"/\\|?*", c); };
    if (name.empty() || name.front() == '.' || name.front() == ' ' || name.back() == ' ' || name.back() == '.' || std::any_of(name.begin(), name.end(), bad))
        return kitText(trn("A name can't be empty or have any of these: < > : \" / \\ | ? *"));
    if (m_layoutFolder.empty()) return settingsWriteProblem();
    std::error_code ec;
    std::filesystem::create_directories(mkcontract::pathOf(m_layoutFolder), ec);
    return mkcontract::writeFile(m_layoutFolder + name + ".ini", dock.layoutText()) ? std::string() : kitText(trn("Can't write the layout (disk full or no access)"));
}

bool Shell::loadLayout(const std::string& name) {
    std::string text;
    if (m_layoutFolder.empty() || !mkcontract::readFile(m_layoutFolder + name + ".ini", text) || text.empty()) return false;
    dock.load(std::move(text));
    return true;
}

void Shell::deleteLayout(const std::string& name) {
    std::error_code ec;
    if (!m_layoutFolder.empty()) std::filesystem::remove(mkcontract::pathOf(m_layoutFolder + name + ".ini"), ec);
}

void Shell::viewItems() {
    if (dock.used() && !m_layoutFolder.empty() && ImGui::BeginMenu(kitText(trn("Layouts")))) {
        const std::vector<std::string> names = layouts();
        for (const std::string& name : names)
            if (ImGui::MenuItem((name + "##" + name).c_str())) loadLayout(name);
        if (!names.empty()) ImGui::Separator();
        commands.menuItem("Save Layout As...");
        if (!names.empty() && ImGui::BeginMenu(kitText(trn("Delete layout")))) {
            for (const std::string& name : names)
                if (ImGui::MenuItem((name + "##" + name).c_str())) deleteLayout(name);
            ImGui::EndMenu();
        }
        ImGui::EndMenu();
    }
    commands.menuItem("Settings");
}

void Shell::drawLayoutName() {
    const std::string title = std::string(kitText(trn("Save the layout"))) + "###mkkit_layout";
    if (m_askLayout) {
        m_askLayout = false;
        m_layoutProblem.clear();
        ImGui::OpenPopup(title.c_str());
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(kitText(trn("Name")));
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 18.0f);
    bool save = ImGui::InputText("##name", m_layoutName, sizeof(m_layoutName), ImGuiInputTextFlags_EnterReturnsTrue);
    const std::vector<std::string> names = layouts();
    const bool replaces = std::find(names.begin(), names.end(), m_layoutName) != names.end();
    if (!m_layoutProblem.empty()) ImGui::TextColored(danger(), "%s", m_layoutProblem.c_str());
    else if (replaces) ImGui::TextDisabled("%s", kitText(trn("Replaces the layout of that name")));
    ImGui::Spacing();
    save |= actionButton(nullptr, kitText(trn("Save")), {.primary = true, .iconFont = false});
    ImGui::SameLine();
    if (actionButton(nullptr, kitText(trn("Cancel")), {.iconFont = false}) || cancelPressed()) ImGui::CloseCurrentPopup();
    if (save && (m_layoutProblem = saveLayout(m_layoutName)).empty()) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- Help

std::string manualUrl(const std::string& page, const std::string& section) {
    return std::string("https://mealkit.readthedocs.io/") + (std::strcmp(language(), "ko") == 0 ? "ko" : "en") + "/latest/" + page +
           (section.empty() ? "" : "#" + section);
}

void Shell::openManual() {
    std::string page = help.page, section = help.section;
    // From a menu the menu itself has the focus: the dock space knows the panel from before
    const ImGuiWindow* focused = dock.used() ? ImGui::FindWindowByID(dock.m_lastPanel) : ImGui::GetCurrentContext()->NavWindow;
    const std::string window = focused ? focused->RootWindow->Name : "";
    for (const auto& [panel, place] : help.panels) {
        const std::string id = std::string("###") + panel, to = place;
        if (window.size() < id.size() || window.compare(window.size() - id.size(), id.size(), id) != 0) continue;
        const std::size_t hash = std::min(to.find('#'), to.size());
        if (hash > 0) page = to.substr(0, hash);
        section = hash < to.size() ? to.substr(hash + 1) : std::string();
    }
    const std::string url = manualUrl(page, section);
    const ImGuiPlatformIO& io = ImGui::GetPlatformIO();
    m_manualFailed = io.Platform_OpenInShellFn && io.Platform_OpenInShellFn(ImGui::GetCurrentContext(), url.c_str()) ? std::string() : url;
}

void Shell::helpMenu() {
    if (!ImGui::BeginMenu(kitText(trn("Help")))) return;
    commands.menuItem("Manual");
    commands.menuItem("Keyboard Shortcuts");
    if (!help.about.empty()) {
        ImGui::Separator();
        ImGui::TextDisabled("%s", help.about.c_str());
    }
    ImGui::EndMenu();
}

void Shell::drawShortcutWindow() {
    if (!m_manualFailed.empty()) { // no browser: at least say where it is
        bool open = true;
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        if (ImGui::Begin((std::string(commands.label("Manual")) + "###MkKitManual").c_str(), &open,
                         ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(kitText(trn("No browser opened. The manual is here:")));
            ImGui::TextUnformatted(m_manualFailed.c_str());
            if (actionButton(nullptr, kitText(trn("Copy")), {.iconFont = false})) ImGui::SetClipboardText(m_manualFailed.c_str());
        }
        ImGui::End();
        if (!open) m_manualFailed.clear();
    }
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
