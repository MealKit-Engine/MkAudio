#include "mkkit/Status.h"

#include "mkkit/Controls.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <imgui_internal.h> // BringWindowToDisplayFront

#include <algorithm>

namespace mkkit {
namespace {

constexpr const char* kIconClose = "\xEF\x8D\xA9"; // dismiss
constexpr const char* kIconCopy = "\xEF\x8C\xAB";  // copy
constexpr double kSuccessSeconds = 4.0;
constexpr std::size_t kMost = 5;

} // namespace

void spinner() {
    const float size = ImGui::GetTextLineHeight();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const ImVec2 center(pos.x + size * 0.5f, pos.y + size * 0.5f);
    const float start = static_cast<float>(ImGui::GetTime()) * 6.0f;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PathArcTo(center, size * 0.38f, start, start + 4.2f, 16);
    draw->PathStroke(ImGui::GetColorU32(ImGuiCol_CheckMark), ImDrawFlags_None, size * 0.14f);
    ImGui::Dummy(ImVec2(size, size));
}

void jobLine(const char* name, double seconds) {
    spinner();
    ImGui::SameLine();
    ImGui::TextUnformatted(name);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", format(kitText(trn("%d s")), static_cast<int>(seconds)).c_str());
}

void Notices::add(std::string text, bool failed, std::function<void()> open) {
    expire();
    if (m_notices.size() >= kMost) m_notices.erase(m_notices.begin());
    m_notices.push_back({std::move(text), ImGui::GetTime(), failed, false, false, std::move(open)});
}

void Notices::warn(std::string text, std::function<void()> open) {
    add(std::move(text), false, std::move(open));
    m_notices.back().warning = true;
}

void Notices::expire() {
    const double now = ImGui::GetTime();
    std::erase_if(m_notices, [now](const Notice& n) { return n.closed || (!n.failed && !n.warning && now - n.time > kSuccessSeconds); });
}

bool Notices::empty() {
    expire();
    return m_notices.empty();
}

void Notices::drawLine(Notice& n, bool iconFont) {
    if (n.failed || n.warning) {
        if (iconButton(kIconClose, kitText(trn("Hide")), {.iconFont = iconFont})) n.closed = true;
        ImGui::SameLine();
        if (iconButton(kIconCopy, kitText(trn("Copy")), {.iconFont = iconFont})) ImGui::SetClipboardText(n.text.c_str());
        ImGui::SameLine();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, n.failed ? danger() : n.warning ? warning() : good());
    ImGui::TextUnformatted(n.text.c_str());
    ImGui::PopStyleColor();
    if (n.open && ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (n.open && ImGui::IsItemClicked()) {
        n.closed = true;
        const std::function<void()> open = n.open;
        open();
    }
}

void Notices::drawToast(ImVec2 corner, bool iconFont, const std::function<void()>& progress) {
    expire();
    if (m_notices.empty() && !progress) return;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoMove;
    ImGui::SetNextWindowPos(corner, ImGuiCond_Always, ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.9f);
    if (ImGui::Begin("##Notices", nullptr, flags)) {
        // Over the panels, but never over an open popup or dialog
        if (!ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
            ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28.0f);
        for (std::size_t i = 0; i < m_notices.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            drawLine(m_notices[i], iconFont);
            ImGui::PopID();
        }
        if (progress) {
            if (!m_notices.empty()) ImGui::Separator();
            progress();
        }
        ImGui::PopTextWrapPos();
    }
    ImGui::End();
}

void Notices::drawStrip(bool iconFont) {
    expire();
    for (std::size_t i = 0; i < m_notices.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::AlignTextToFramePadding();
        drawLine(m_notices[i], iconFont);
        ImGui::PopID();
    }
}

} // namespace mkkit
