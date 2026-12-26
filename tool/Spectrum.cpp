// The spectrum in the Loudness panel of App (App.h): how loud each pitch of a bus is now, with the peaks falling slowly.
#include "App.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {
constexpr uint32_t kBands = 64;
constexpr float kFloor = -90.0f, kFall = 12.0f; // dB, dB in a second
} // namespace

void App::drawSpectrum() {
    if (ImGui::GetCurrentWindow()->SkipItems) return; // another tab is in front
    m_spectrumShown = true;
    form::section(tr("Spectrum"));
    form::label(tr("Bus"));
    if (!knownBus(m_file, m_spectrumBus)) m_spectrumBus = "master";
    if (busCombo("##spectrumBus", m_spectrumBus, m_file, false, true)) m_spectrumPeaks.clear();

    std::vector<float> now;
    const bool heard = m_mixer.spectrum(kBands, now) && now.size() == kBands;
    m_spectrumPeaks.resize(kBands, kFloor);
    m_spectrum.resize(kBands, kFloor);
    const float fall = kFall * ImGui::GetIO().DeltaTime;
    for (size_t i = 0; i < kBands; ++i) {
        const float v = heard ? std::clamp(now[i], kFloor, 0.0f) : kFloor;
        m_spectrum[i] = std::max(v, m_spectrum[i] - fall * 6.0f); // up at once, down a little slower than the ear would mind
        m_spectrumPeaks[i] = std::max(m_spectrum[i], m_spectrumPeaks[i] - fall);
    }

    const float d = form::dpi(), text = ImGui::GetTextLineHeight();
    const ImVec2 min = ImGui::GetCursorScreenPos(), size(std::max(ImGui::GetContentRegionAvail().x, 40.0f), std::max(std::min(ImGui::GetContentRegionAvail().y, 180.0f * d), 100.0f * d));
    ImGui::InvisibleButton("##spectrum", size);
    const float left = min.x + ImGui::CalcTextSize("-90").x + 8.0f * d, right = min.x + size.x - 2.0f * d, top = min.y + 4.0f * d, bottom = min.y + size.y - text - 4.0f * d;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(ImVec2(left, min.y), ImVec2(right, bottom), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * d);
    const auto yOf = [&](float db) { return top + (bottom - top) * db / kFloor; };
    const auto xOf = [&](float hz) { return left + (right - left) * std::log(hz / 20.0f) / std::log(1000.0f); }; // 20 Hz to 20 kHz
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(5)), dim = ImGui::GetColorU32(mkkit::gray(11));
    for (const float db : {0.0f, -30.0f, -60.0f, -90.0f}) {
        const std::string name = mkkit::format("%.0f", static_cast<double>(db));
        draw.AddLine(ImVec2(left, yOf(db)), ImVec2(right, yOf(db)), line);
        draw.AddText(ImVec2(left - 6.0f * d - ImGui::CalcTextSize(name.c_str()).x, std::clamp(yOf(db) - text * 0.5f, min.y, bottom - text * 0.5f)), dim, name.c_str());
    }
    for (const auto& [hz, name] : {std::pair{100.0f, "100"}, std::pair{1000.0f, "1k"}, std::pair{10000.0f, "10k"}}) {
        draw.AddLine(ImVec2(xOf(hz), min.y), ImVec2(xOf(hz), bottom), line);
        draw.AddText(ImVec2(xOf(hz) - ImGui::CalcTextSize(name).x * 0.5f, bottom + 2.0f * d), dim, name);
    }
    const float each = (right - left) / static_cast<float>(kBands);
    const ImU32 bar = ImGui::GetColorU32(mkkit::accent()), peak = ImGui::GetColorU32(mkkit::textStrong());
    for (size_t i = 0; i < kBands; ++i) {
        const float x = left + each * static_cast<float>(i);
        if (m_spectrum[i] > kFloor) draw.AddRectFilled(ImVec2(x, yOf(m_spectrum[i])), ImVec2(x + std::max(each - d, 1.0f), bottom), bar);
        if (m_spectrumPeaks[i] > kFloor) draw.AddRectFilled(ImVec2(x, yOf(m_spectrumPeaks[i]) - d), ImVec2(x + std::max(each - d, 1.0f), yOf(m_spectrumPeaks[i])), peak);
    }
    if (ImGui::IsItemHovered() && ImGui::GetIO().MousePos.x >= left && ImGui::GetIO().MousePos.x < right) {
        const auto band = std::min(static_cast<size_t>((ImGui::GetIO().MousePos.x - left) / each), static_cast<size_t>(kBands - 1));
        const float hz = 20.0f * std::pow(1000.0f, (static_cast<float>(band) + 0.5f) / static_cast<float>(kBands));
        ImGui::SetTooltip("%s", trf("%.0f Hz: %.0f dB, peak %.0f dB", static_cast<double>(hz), static_cast<double>(m_spectrum[band]), static_cast<double>(m_spectrumPeaks[band])).c_str());
    }
}

} // namespace mkaudio::tool
