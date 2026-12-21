#include "mkkit/Projects.h"

#include "MealKitLogo.h"

#include "mkkit/Controls.h"
#include "mkkit/Fonts.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cmath>

namespace mkkit {
namespace {

constexpr const char* kIconFolder = "\xEF\x90\x98"; // folder
constexpr std::size_t kMostProjects = 12;

} // namespace

PngBytes projectLogoPng() { return {kMealKitLogoPng, sizeof(kMealKitLogoPng)}; }

void projectPicture(ImDrawList& draw, ImVec2 min, float size, ImTextureID icon, const std::string& name) {
    const float rounding = size * 0.22f; // the same curve at any size
    const ImVec2 max(min.x + size, min.y + size);
    if (icon) {
        draw.AddImageRounded(ImTextureRef(icon), min, max, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding);
        return;
    }
    draw.AddRectFilled(min, max, ImGui::GetColorU32(gray(5)), rounding);
    // The first character, whole: a name may start with Hangul
    std::size_t length = name.empty() ? 0 : 1;
    while (length && length < name.size() && (static_cast<unsigned char>(name[length]) & 0xC0) == 0x80) ++length;
    const std::string letter = length ? name.substr(0, length) : std::string("?");
    FontScope font(size / ImGui::GetStyle().FontScaleDpi * 0.5f, true);
    const ImVec2 text = ImGui::CalcTextSize(letter.c_str());
    draw.AddText(ImVec2(min.x + (size - text.x) * 0.5f, min.y + (size - text.y) * 0.5f), ImGui::GetColorU32(textStrong()), letter.c_str());
}

void ProjectPicker::refresh() {
    const int frame = ImGui::GetFrameCount();
    if (frame > m_frame + 1) {
        m_projects = mkcontract::knownProjects(kMostProjects);
        m_tools = mkcontract::findTools(mkcontract::toolSearchRoots());
        m_editorFor.clear();
    }
    m_frame = frame;
}

bool ProjectPicker::rows(const char* skip, float width, bool large) {
    bool picked = false;
    for (const mkcontract::ProjectInfo& p : m_projects) {
        if (*skip && mkcontract::sameDirectory(p.directory, skip)) continue;
        const ImTextureID texture = icon ? icon(p) : ImTextureID{};
        if (listRow({.id = p.directory.c_str(), .name = p.name, .detail = p.directory,
                     .picture = [&](ImDrawList& draw, ImVec2 min, float size) { projectPicture(draw, min, size, texture, p.name); },
                     .large = large, .width = width})) {
            m_directory = p.directory;
            picked = true;
        }
    }
    return picked;
}

ProjectPick ProjectPicker::startScreen(const char* title, const char* sentence) {
    refresh();
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float width = std::min(avail.x, 560.0f * dpi);
    const ImVec2 start = ImGui::GetCursorPos();
    ProjectPick pick = ProjectPick::None;
    ImGui::SetCursorPos(ImVec2(start.x + std::floor((avail.x - width) * 0.5f), start.y + std::floor(std::max(16.0f * dpi, avail.y * 0.12f))));
    ImGui::BeginChild("##start", ImVec2(width, 0.0f));
    {
        FontScope font(tokens::kTitle, true);
        ImGui::PushStyleColor(ImGuiCol_Text, textStrong());
        ImGui::TextUnformatted(title);
        ImGui::PopStyleColor();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, gray(11));
    ImGui::TextWrapped("%s", sentence);
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0.0f, 16.0f * dpi));
    const char* browse = kitText(trn("Open folder..."));
    {
        FontScope font(tokens::kBody, true);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(kitText(trn("Recent projects")));
    }
    ImGui::SameLine(std::max(0.0f, width - actionButtonWidth(kIconFolder, browse, {.iconFont = iconFont})));
    if (actionButton(kIconFolder, browse, {.primary = true, .iconFont = iconFont})) pick = ProjectPick::Browse;
    ImGui::Dummy(ImVec2(0.0f, 4.0f * dpi));
    if (m_projects.empty()) ImGui::TextDisabled("%s", kitText(trn("No projects yet. Make one in MealKit Manager, or open a folder.")));
    else if (rows("", 0.0f, true)) pick = ProjectPick::Open;
    ImGui::EndChild();
    return pick;
}

void ProjectPicker::openInItems(const mkcontract::ProjectInfo& project) {
    refresh();
    if (!launch) return;
    if (m_editorFor != project.directory) {
        m_editorFor = project.directory;
        m_editor = mkcontract::engineEditor(mkcontract::projectEngine(project));
    }
    if (ImGui::MenuItem(kitText(trn("MealKit Editor")), nullptr, false, !m_editor.empty()))
        launch(kitText(trn("MealKit Editor")), {m_editor, "--project", project.directory});
    if (m_editor.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", kitText(trn("This project's engine has no built editor on this computer")));
    for (const mkcontract::ToolManifest& tool : m_tools)
        if (tool.name != self && ImGui::MenuItem(tool.name.c_str())) launch(tool.name, {tool.exe, "--project", project.directory});
}

ProjectPick ProjectPicker::menu(const mkcontract::ProjectInfo& current, float fromRight) {
    const float dpi = ImGui::GetStyle().FontScaleDpi;
    const std::string shown = current.directory.empty() ? std::string(kitText(trn("No project")))
                              : current.name.empty()    ? mkcontract::utf8Of(mkcontract::pathOf(current.directory).filename())
                                                        : current.name;
    const float picture = std::floor(ImGui::GetTextLineHeight());
    const float gap = std::floor(6.0f * dpi);
    // The picture sits in the label's own leading spaces, so the menu highlight covers both
    const float space = std::max(1.0f, ImGui::CalcTextSize(" ").x);
    const std::string label = (current.directory.empty() ? std::string() : std::string(static_cast<std::size_t>(std::ceil((picture + gap) / space)), ' ')) +
                              shown + "###project";
    const float width = ImGui::CalcTextSize(label.c_str(), nullptr, true).x + ImGui::GetStyle().ItemSpacing.x;
    ImGui::SameLine();
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - fromRight - width));
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList& bar = *ImGui::GetWindowDrawList();
    ProjectPick pick = ProjectPick::None;
    const bool open = ImGui::BeginMenu(label.c_str());
    if (!current.directory.empty()) {
        const ImVec2 min(at.x + std::floor(ImGui::GetStyle().ItemSpacing.x * 0.5f), std::floor(at.y + (ImGui::GetFrameHeight() - picture) * 0.5f));
        projectPicture(bar, min, picture, icon ? icon(current) : ImTextureID{}, shown);
    }
    if (!open) {
        if (!current.directory.empty()) ImGui::SetItemTooltip("%s", current.directory.c_str());
        return pick;
    }
    refresh();
    const bool others = std::any_of(m_projects.begin(), m_projects.end(),
                                    [&](const mkcontract::ProjectInfo& p) { return !mkcontract::sameDirectory(p.directory, current.directory); });
    if (others) {
        ImGui::TextDisabled("%s", kitText(trn("Recent projects")));
        if (rows(current.directory.c_str(), 360.0f * dpi, false)) pick = ProjectPick::Open;
        ImGui::Separator();
    }
    if (ImGui::MenuItem(kitText(trn("Open folder...")))) pick = ProjectPick::Browse;
    if (launch && !current.directory.empty() && ImGui::BeginMenu(kitText(trn("Open in")))) {
        openInItems(current);
        ImGui::EndMenu();
    }
    ImGui::EndMenu();
    return pick;
}

} // namespace mkkit
