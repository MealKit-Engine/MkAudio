#include "mkkit/Settings.h"

#include "mkkit/Appearance.h"
#include "mkkit/Commands.h"
#include "mkkit/Controls.h"
#include "mkkit/Form.h"
#include "mkkit/KitText.h"
#include "mkkit/Language.h"
#include "mkkit/Strings.h"

#include <imgui_internal.h> // GetTopMostPopupModal

#include <algorithm>
#include <cmath>
#include <cstring>

namespace mkkit {
namespace {

namespace form = mktool::form;
constexpr float kField = 220.0f; // at 100%

bool percentCombo(const char* id, float& value) {
    static constexpr int kSteps[] = {75, 90, 100, 110, 125, 150, 175, 200};
    const int now = static_cast<int>(std::lround(value * 100.0f));
    bool changed = false;
    if (ImGui::BeginCombo(id, format("%d%%", now).c_str())) {
        for (const int step : kSteps)
            if (ImGui::Selectable(format("%d%%", step).c_str(), step == now) && step != now) value = static_cast<float>(step) / 100.0f, changed = true;
        ImGui::EndCombo();
    }
    return changed;
}

} // namespace

const char* settingsWriteProblem() { return kitText(trn("Can't write the settings. They are used until you close the program.")); }

SettingChange sharedSettings() {
    SettingChange change = SettingChange::None;
    const auto took = [&](bool saved) { change = saved ? SettingChange::Saved : SettingChange::NotSaved; };

    form::label(kitText(trn("Language")), nullptr, kField);
    const char* shown = "English";
    for (const Language& l : languages())
        if (l.code == language()) shown = l.name.c_str();
    if (ImGui::BeginCombo("##language", shown)) {
        for (const Language& l : languages()) { // each in its own language, never translated
            if (!ImGui::Selectable(l.name.c_str(), l.code == language()) || l.code == language()) continue;
            const bool saved = saveLanguage(l.code);
            if (!saved) setLanguage(l.code);
            took(saved);
        }
        ImGui::EndCombo();
    }

    using Pick = Appearance::Pick;
    Appearance look = appearance();
    bool changed = false;
    const std::pair<Pick, const char*> themes[] = {{Pick::Dark, trn("Dark")}, {Pick::Light, trn("Light")}, {Pick::Contrast, trn("High contrast")},
                                                   {Pick::System, trn("Same as the system")}};
    form::label(kitText(trn("Theme")), nullptr, kField);
    const char* theme = "";
    for (const auto& [pick, name] : themes)
        if (pick == look.theme) theme = kitText(name);
    if (ImGui::BeginCombo("##theme", theme)) {
        for (const auto& [pick, name] : themes)
            if (ImGui::Selectable(kitText(name), pick == look.theme) && pick != look.theme) look.theme = pick, changed = true;
        ImGui::EndCombo();
    }
    form::label(kitText(trn("Size of everything")), kitText(trn("Text, controls and the space between them, on top of the display's own scale")), kField);
    changed |= percentCombo("##scale", look.scale);
    form::label(kitText(trn("Text size")), kitText(trn("Text alone")), kField);
    changed |= percentCombo("##text", look.textScale);
#if defined(__linux__)
    if (!goldenRun()) { // the approved pictures are for every system
        form::label(kitText(trn("Wayland window")), kitText(trn("Opens in a native Wayland window instead of XWayland where the desktop has one. From the next start")), kField);
        changed |= checkbox("##wayland", &look.wayland);
    }
#endif
    if (changed) took(saveAppearance(look));
    return change;
}

void SettingsWindow::open(const char* page) {
    m_open = m_focus = true;
    if (!page) return;
    m_page = 0;
    for (std::size_t i = 0; i < pages.size(); ++i)
        if (std::strcmp(pages[i].name, page) == 0) m_page = i + 1;
}

void SettingsWindow::draw(Commands& commands, const std::function<void()>& showShortcuts) {
    if (!m_open) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const float font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(vp->GetWorkCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(font * (pages.empty() ? 30.0f : 40.0f), vp->WorkSize.x * 0.9f), std::min(font * (pages.empty() && !extra ? 16.0f : 26.0f), vp->WorkSize.y * 0.8f)), ImGuiCond_Appearing);
    if (m_focus) ImGui::SetNextWindowFocus();
    m_focus = false;
    const std::string title = std::string(commands.label("Settings")) + "###MkKitSettings";
    if (ImGui::Begin(title.c_str(), &m_open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
        m_page = std::min(m_page, pages.size());
        if (!pages.empty()) {
            ImGui::BeginChild("##pages", ImVec2(font * 10.0f, 0.0f));
            const auto item = [&](const char* name, std::size_t index) {
                if (ImGui::Selectable(name, m_page == index, 0, ImVec2(0.0f, ImGui::GetFrameHeight()))) m_page = index;
                if (m_page == index) selectionBar(ImGui::GetItemRectMin(), ImGui::GetItemRectMax());
            };
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0.04f, 0.5f));
            item(kitText(trn("General")), 0);
            for (std::size_t i = 0; i < pages.size(); ++i) item(commands.label(pages[i].name), i + 1);
            ImGui::PopStyleVar();
            ImGui::EndChild();
            ImGui::SameLine();
        }
        ImGui::BeginChild("##page", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding);
        if (m_page == 0) {
            if (const SettingChange change = sharedSettings(); change != SettingChange::None) m_failed = change == SettingChange::NotSaved;
            ImGui::PushTextWrapPos(0.0f);
            if (m_failed) ImGui::TextColored(warning(), "%s", settingsWriteProblem());
            else ImGui::TextDisabled("%s", kitText(trn("The editor, MkManager and every tool use these.")));
            ImGui::PopTextWrapPos();
            if (extra) extra();
            ImGui::Spacing();
            if (showShortcuts && actionButton(nullptr, commands.label("Keyboard Shortcuts"), {.iconFont = false})) showShortcuts();
        } else {
            pages[m_page - 1].draw();
        }
        const bool idle = !ImGui::IsAnyItemActive() && !ImGui::GetTopMostPopupModal();
        ImGui::EndChild();
        if (idle && ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && cancelPressed()) m_open = false;
    }
    ImGui::End();
}

} // namespace mkkit
