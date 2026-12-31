#include "mkkit/AssetDrag.h"

#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <imgui_internal.h> // DragDropAcceptIdPrev

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <random>

namespace mkkit {
namespace {

constexpr const char* kOffer = "drag_offer.txt";
constexpr long long kFresh = 2000;  // ms an offer is good for
constexpr long long kFreshInside = 500; // over this very window: perhaps another one lies on top of it, and the mouse enters that at once
constexpr double kExpect = 1.0;     // s after the mouse came in

std::string g_project;
std::vector<std::string> g_assets;
int g_frame = -10;
double g_expect = -1.0;

long long nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
const std::string& self() { // tells this process's own offers apart
    static const std::string id = std::to_string(std::random_device{}()) + std::to_string(nowMs());
    return id;
}

} // namespace

void offerAssets(const std::string& project, const std::vector<std::string>& assets) {
    g_project = project;
    g_assets = assets;
    g_frame = ImGui::GetFrameCount();
}

void updateAssetDrag() {
    if (g_assets.empty()) return;
    if (ImGui::GetFrameCount() - g_frame > 2) return g_assets.clear(); // let go inside, or canceled
    if (!ImGui::IsMouseReleased(ImGuiMouseButton_Left)) return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool inside = mouse.x >= vp->Pos.x && mouse.y >= vp->Pos.y && mouse.x < vp->Pos.x + vp->Size.x && mouse.y < vp->Pos.y + vp->Size.y;
    const std::string file = mkcontract::userPath(kOffer);
    const bool taken = inside && ImGui::GetCurrentContext()->DragDropAcceptIdPrev != 0; // by a target in here
    if (!taken && ImGui::IsMousePosValid() && !file.empty()) {
        std::string text = "time " + std::to_string(nowMs() - (inside ? kFresh - kFreshInside : 0)) + "\nfrom " + self() + "\n";
        for (const std::string& asset : g_assets) text += "file " + mkcontract::joinPath(mkcontract::joinPath(g_project, "assets"), asset) + "\n";
        // Whole or not at all: the other program may be looking right now
        const std::string part = file + "." + self();
        std::error_code ec;
        if (mkcontract::writeFile(part, text)) std::filesystem::rename(mkcontract::pathOf(part), mkcontract::pathOf(file), ec);
        if (ec) std::filesystem::remove(mkcontract::pathOf(part), ec);
    }
    g_assets.clear();
}

void expectAssetDrop() { g_expect = ImGui::GetTime() + kExpect; }

std::vector<std::string> takeAssetDrop() {
    std::vector<std::string> files;
    if (ImGui::GetTime() > g_expect) return files;
    const std::string file = mkcontract::userPath(kOffer);
    if (file.empty() || !mkcontract::pathExists(file)) return files;
    const std::string from = mkcontract::readKey(file, "from");
    if (from.empty() || from == self()) return files;
    const long long age = nowMs() - std::atoll(mkcontract::readKey(file, "time").c_str());
    if (age >= 0 && age <= kFresh)
        for (const std::string& path : mkcontract::readKeys(file, "file"))
            if (mkcontract::pathExists(path)) files.push_back(path);
    std::error_code ec;
    if (!std::filesystem::remove(mkcontract::pathOf(file), ec)) files.clear(); // another one was faster
    g_expect = -1.0;
    return files;
}

} // namespace mkkit
