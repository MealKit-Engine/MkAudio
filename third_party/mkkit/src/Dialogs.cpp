#include "mkkit/Dialogs.h"

#include "mkkit/Controls.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"

#include <imgui.h>

#include <algorithm>

namespace mkkit {
namespace {

constexpr const char* kIconSave = "\xEF\x99\xBF";    // save
constexpr const char* kIconDiscard = "\xEF\x86\x99"; // arrow_undo
constexpr const char* kIconCancel = "\xEF\x8D\xA9";  // dismiss
constexpr std::size_t kMostNames = 8;

} // namespace

UnsavedAnswer unsavedDialog(const std::vector<std::string>& files, bool iconFont) {
    const std::string title = std::string(kitText(trn("Unsaved changes"))) + "###mkkit_unsaved";
    if (!ImGui::IsPopupOpen(title.c_str())) ImGui::OpenPopup(title.c_str());
    UnsavedAnswer answer = UnsavedAnswer::None;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return answer;
    ImGui::TextUnformatted(kitText(trn("Save the changes?")));
    for (std::size_t i = 0; i < std::min(files.size(), kMostNames); ++i) ImGui::BulletText("%s", files[i].c_str());
    if (files.size() > kMostNames) ImGui::TextDisabled("%s", format(kitText(trn("and %d more")), static_cast<int>(files.size() - kMostNames)).c_str());
    ImGui::Spacing();
    if (actionButton(kIconSave, kitText(trn("Save")), {.primary = true, .iconFont = iconFont})) answer = UnsavedAnswer::Save;
    ImGui::SameLine();
    if (actionButton(kIconDiscard, kitText(trn("Don't save")), {.iconFont = iconFont})) answer = UnsavedAnswer::Discard;
    ImGui::SameLine();
    if (actionButton(kIconCancel, kitText(trn("Cancel")), {.iconFont = iconFont}) || cancelPressed()) answer = UnsavedAnswer::Cancel;
    if (answer != UnsavedAnswer::None) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return answer;
}

} // namespace mkkit
