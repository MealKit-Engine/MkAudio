#include "mkkit/AssetRename.h"

#include "mkkit/Controls.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

namespace mkkit {
namespace {

using mkcontract::AssetUse;

constexpr const char* kIconRename = "\xEF\x8F\x9D"; // edit
constexpr const char* kIconUses = "\xEF\x9A\x8F";   // search
constexpr const char* kIconCancel = "\xEF\x8D\xA9"; // dismiss
constexpr double kTypingPause = 0.3;                // seconds after the last key until the project is read
constexpr float kMostRows = 14.0f;

bool counts(const AssetUse& u) { return u.kind == AssetUse::Kind::Path || u.kind == AssetUse::Kind::Name; }

} // namespace

void AssetRename::open(const std::string& project, const std::string& asset, bool rename) {
    m_project = project, m_asset = asset;
    m_open = true, m_rename = m_focus = rename, m_anyway = false;
    m_error.clear();
    std::snprintf(m_to, sizeof(m_to), "%s", asset.c_str());
    look();
}
void AssetRename::openUses(const std::string& project, const std::string& asset) { open(project, asset, false); }
void AssetRename::openRename(const std::string& project, const std::string& asset) { open(project, asset, true); }

void AssetRename::menuItems(const std::string& project, const std::string& asset, bool iconFont) {
    const auto item = [&](const char* glyph, const char* name) { return ImGui::MenuItem(iconFont ? (std::string(glyph) + "  " + name).c_str() : name); };
    if (item(kIconUses, kitText(trn("Where it is used")))) openUses(project, asset);
    if (item(kIconRename, kitText(trn("Rename or move...")))) openRename(project, asset);
}

void AssetRename::look() {
    m_changed = -1.0;
    m_plan = {};
    if (m_rename && m_asset != m_to) {
        m_plan = mkcontract::planRename(m_project, m_asset, m_to);
        if (m_plan.error.empty()) {
            m_uses = m_plan.uses;
            return;
        }
    }
    m_uses = mkcontract::assetUses(m_project, m_asset);
}

AssetRename::Result AssetRename::draw(bool unsaved, bool iconFont, bool canRename) {
    Result result;
    if (!m_open) return result;
    m_rename &= canRename;
    const std::string title = std::string(kitText(m_rename ? trn("Rename or move") : trn("Used in"))) + "###mkkit_asset_rename";
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return result;
    const float width = std::min(ImGui::GetFontSize() * 44.0f, vp->WorkSize.x * 0.9f);
    ImGui::Dummy(ImVec2(width, 0.0f)); // as wide with a short list
    ImGui::TextUnformatted(m_asset.c_str());

    bool enter = false;
    if (m_rename) {
        ImGui::SetNextItemWidth(width);
        if (m_focus) ImGui::SetKeyboardFocusHere();
        m_focus = false;
        if (ImGui::InputText("##to", m_to, sizeof(m_to))) {
            m_changed = ImGui::GetTime();
            m_error.clear();
            m_anyway = false;
        }
        enter = (ImGui::IsItemFocused() || ImGui::IsItemDeactivated()) && confirmPressed();
        if (m_changed >= 0.0 && (enter || ImGui::GetTime() - m_changed > kTypingPause)) look();
    }

    const size_t left = m_plan.left().size();
    const int used = static_cast<int>(std::count_if(m_uses.begin(), m_uses.end(), counts));
    ImGui::Spacing();
    if (used == 0) ImGui::TextDisabled("%s", kitText(trn("No file of the project names it.")));
    else ImGui::TextDisabled("%s", format(kitText(trn("Places that name it: %d")), used).c_str());
    if (!m_uses.empty()) {
        const float rows = std::min(static_cast<float>(m_uses.size()), kMostRows);
        ImGui::BeginChild("##uses", ImVec2(width, rows * ImGui::GetTextLineHeightWithSpacing() + ImGui::GetStyle().WindowPadding.y * 2.0f), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(m_uses.size()));
        while (clipper.Step())
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const AssetUse& u = m_uses[static_cast<size_t>(i)];
                ImGui::PushID(i);
                const std::string place = u.line > 0 ? u.file + ":" + std::to_string(u.line) : u.file;
                const bool stays = counts(u) && !u.byHand.empty(), dim = !counts(u);
                if (stays || dim) ImGui::PushStyleColor(ImGuiCol_Text, stays ? warning() : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                if (ImGui::Selectable(place.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_NoAutoClosePopups) && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    result.kind = Result::Kind::Open;
                    result.use = u;
                }
                if (stays || dim) ImGui::PopStyleColor();
                if (stays) ImGui::SetItemTooltip("%s", kitText(trn("An exported model or a file of a module: a rename can't change it here")));
                else if (u.kind == AssetUse::Kind::Maybe) ImGui::SetItemTooltip("%s", kitText(trn("The same word, which may mean something else: a rename leaves it")));
                else if (u.kind == AssetUse::Kind::Comment) ImGui::SetItemTooltip("%s", kitText(trn("A comment: a rename changes it too")));
                ImGui::SameLine();
                ImGui::TextDisabled("%s%s", u.kind == AssetUse::Kind::Maybe ? "? " : "", u.text.c_str());
                ImGui::PopID();
            }
        ImGui::EndChild();
    }

    bool close = false;
    if (m_rename) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        const bool same = m_asset == m_to;
        if (m_plan.moves.size() > 1) ImGui::TextDisabled("%s", format(kitText(trn("Files that move together: %d")), static_cast<int>(m_plan.moves.size())).c_str());
        if (!same && !m_plan.error.empty()) ImGui::TextColored(danger(), "%s", m_plan.error.c_str());
        else if (!m_error.empty()) ImGui::TextColored(danger(), "%s", m_error.c_str());
        if (unsaved) ImGui::TextColored(warning(), "%s", kitText(trn("Save your changes first: a rename changes files.")));
        ImGui::PopTextWrapPos();
        if (left) checkbox(format(kitText(trn("Leave %d place(s) that can't be changed here")), static_cast<int>(left)).c_str(), &m_anyway);
        ImGui::Spacing();
        const bool can = !same && m_changed < 0.0 && m_plan.error.empty() && !unsaved && (left == 0 || m_anyway);
        ImGui::BeginDisabled(!can);
        const bool pressed = actionButton(kIconRename, kitText(trn("Rename")), {.primary = true, .iconFont = iconFont});
        ImGui::EndDisabled();
        if (can && (pressed || enter)) {
            m_error = mkcontract::applyRename(m_plan, m_anyway);
            if (m_error.empty()) {
                result.kind = Result::Kind::Renamed;
                result.done = m_plan;
                close = true;
            }
        }
        ImGui::SameLine();
    } else {
        ImGui::Spacing();
        if (canRename) {
            if (actionButton(kIconRename, kitText(trn("Rename or move...")), {.iconFont = iconFont})) m_rename = m_focus = true;
            ImGui::SameLine();
        }
    }
    if (actionButton(kIconCancel, kitText(m_rename ? trn("Cancel") : trn("Close")), {.iconFont = iconFont}) || cancelPressed() || result.kind == Result::Kind::Open) close = true;
    if (close) {
        m_open = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    return result;
}

bool AssetRename::undo(const std::string& project, mkcontract::AssetRename& done, std::string& notice) {
    const std::string error = mkcontract::undoRename(project, &done);
    if (!error.empty()) {
        notice = format(kitText(trn("Cannot undo the rename: %s")), error.c_str());
        return false;
    }
    std::swap(done.from, done.to);
    for (mkcontract::AssetRename::Move& m : done.moves) std::swap(m.from, m.to);
    for (mkcontract::AssetRename::Change& c : done.changes) std::swap(c.before, c.after);
    notice = sentence(done);
    return true;
}

std::string AssetRename::sentence(const mkcontract::AssetRename& done) {
    return format(kitText(trn("Renamed %s to %s. Places changed: %d")), done.from.c_str(), done.to.c_str(), done.places());
}

} // namespace mkkit
