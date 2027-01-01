// The Buses panel of App (App.h): the mixer with a strip for each bus, the table, the effects every bus has at a fixed place, and "Set from here",
// which writes what is moved into a snapshot. What strips and snapshots mean to each other is in Mixing.h.
#include "App.h"
#include "AppShared.h"
#include "EffectEditor.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

constexpr const char* kEffectPayload = "audio-bus-effect"; // App::m_effectDrag says which

// The same color for a name each time, so a bus is found again at a glance. master has none
ImVec4 busColor(const std::string& name) {
    if (name == "master") return mkkit::textStrong();
    uint32_t h = 2166136261u;
    for (const char c : name) h = (h ^ static_cast<unsigned char>(c)) * 16777619u;
    const float hue = name == "music" ? 0.76f : name == "sfx" ? 0.07f : name == "ui" ? 0.52f : name == "voice" ? 0.36f : static_cast<float>((h >> 8) % 24u) / 24.0f;
    ImVec4 color(0, 0, 0, 1);
    ImGui::ColorConvertHSVtoRGB(hue, mkkit::colors().light ? 0.85f : 0.42f, mkkit::colors().light ? 0.52f : 0.92f, color.x, color.y, color.z);
    return color;
}

float upTo(float db) { return std::clamp((db - kFaderLow) / (kFaderHigh - kFaderLow), 0.0f, 1.0f); } // 0 at the bottom of a fader

// Dragged up and down from where it is, so a click alone changes nothing; Shift is finer, a double-click is 0 dB. True when the gain changed
bool dragGain(float& gain, float pixels) {
    ImGuiStorage& store = *ImGui::GetStateStorage();
    const ImGuiID id = ImGui::GetItemID();
    if (ImGui::IsItemActivated()) store.SetFloat(id, std::max(toDb(gain), kFaderLow));
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        store.SetFloat(id, 0.0f);
        const bool changed = gain != 1.0f;
        gain = 1.0f;
        return changed;
    }
    if (!ImGui::IsItemActive() || ImGui::GetIO().MouseDelta.y == 0.0f) return false;
    const float db = std::clamp(store.GetFloat(id) - ImGui::GetIO().MouseDelta.y * (kFaderHigh - kFaderLow) / pixels * (ImGui::GetIO().KeyShift ? 0.1f : 1.0f), kFaderLow, kFaderHigh);
    store.SetFloat(id, db);
    const float next = faderGain(std::round(db * 10.0f) / 10.0f);
    return std::exchange(gain, next) != next;
}

std::string dbText(float gain) { return toDb(gain) <= kFaderLow ? std::string(tr("off")) : mkkit::format("%+.1f dB", static_cast<double>(toDb(gain))); }

// A small knob of a send. The caller has the row
bool knob(const char* id, float& gain) {
    const float size = ImGui::GetFrameHeight(), d = form::dpi(), radius = size * 0.36f;
    const ImVec2 at = ImGui::GetCursorScreenPos(), mid(at.x + size * 0.5f, at.y + size * 0.5f);
    ImGui::InvisibleButton(id, ImVec2(size, size));
    const bool changed = dragGain(gain, 160.0f * d);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    constexpr float kFrom = 2.356f, kTo = 7.069f; // from the lower left round to the lower right
    const float now = kFrom + (kTo - kFrom) * upTo(toDb(std::max(gain, 1e-6f)));
    draw.PathArcTo(mid, radius, kFrom, kTo);
    draw.PathStroke(ImGui::GetColorU32(ImGui::IsItemHovered() || ImGui::IsItemActive() ? mkkit::gray(8) : mkkit::gray(6)), 0, 2.5f * d);
    if (gain > 0.0f) {
        draw.PathArcTo(mid, radius, kFrom, now);
        draw.PathStroke(ImGui::GetColorU32(mkkit::accentHover()), 0, 2.5f * d);
    }
    draw.AddLine(mid, ImVec2(mid.x + std::cos(now) * radius, mid.y + std::sin(now) * radius), ImGui::GetColorU32(mkkit::gray(11)), 1.5f * d);
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetTooltip("%s\n%s", dbText(gain).c_str(), tr("Drag up or down, Shift is finer, a double-click is 0 dB"));
    return changed;
}

// As wide as what is left, clear until hovered, and cut at its end
bool flatRow(const char* text, const ImVec4& color, float width = -FLT_MIN) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f * form::dpi(), ImGui::GetStyle().FramePadding.y));
    const bool pressed = ImGui::Button(text, ImVec2(width, 0.0f));
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
    return pressed;
}

// How far under the top of the window a sound plays, dB: the mixer has its loudness and the top in the audibility already (src/Hdr.cpp)
float hdrUnder(const VoiceInfo& v) { return toDb(std::max(v.audibility, 1e-4f)); }

std::string reductionText(float gain) { return mkkit::format("%.1f dB", static_cast<double>(toDb(std::max(gain, 1e-4f)))); }

} // namespace

// ---------------------------------------------------------------- The fixed effects

// In a line: what is on, and what it does now
std::string App::busSummary(const BusDef& b, const BusInfo& now) const {
    std::string summary;
    const auto part = [&](const std::string& text) { summary += (summary.empty() ? "" : ", ") + text; };
    if (hasEq(b)) part(tr("EQ"));
    if (b.compressor) part(b.sidechain.empty() ? std::string(tr("compressor")) : trf("compressed by %s", b.sidechain.c_str()));
    if (now.compressor && now.compressorGain < 0.98f) summary += " (" + reductionText(now.compressorGain) + ")";
    if (b.echoTime > 0.0f) part(tr("echo"));
    if (b.reverb) part(tr("reverb"));
    if (!b.duckBy.empty()) part(trf("ducked by %s", b.duckBy.c_str()));
    if (now.duck < 0.999f) summary += trf(" (now %d%%)", static_cast<int>(now.duck * 100.0f + 0.5f));
    if (b.limiter) part(tr("limiter"));
    if (now.limiter && now.limiterGain < 0.999f) summary += " (" + reductionText(now.limiterGain) + ")";
    if (b.hdrWindow > 0.0f) part("HDR");
    if (b.sub > 0.0f) part(tr("subwoofer"));
    return summary;
}

void App::drawFixedEffects(BusDef& b) {
    const auto band = [](const char* name, const char* id, float* db, const char* hzId, float* hz, float lo, float hi) {
        const float width = form::label(name);
        ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        form::slider(id, db, -18.0f, 18.0f, "%+.1f dB");
        ImGui::SameLine();
        ImGui::SetNextItemWidth((width - ImGui::GetStyle().ItemSpacing.x) * 0.5f);
        form::slider(hzId, hz, lo, hi, "%.0f Hz", ImGuiSliderFlags_Logarithmic);
    };
    form::label(tr("High-pass"), tr("Cuts everything lower than this: rumble under voices, for example"));
    form::slider("##highpass", &b.highpass, 0.0f, 2000.0f, b.highpass > 0.0f ? tr("%.0f Hz") : tr("off"), ImGuiSliderFlags_Logarithmic);
    band(tr("Lows"), "##eqLow", &b.eqLow, "##eqLowHz", &b.eqLowHz, 40.0f, 800.0f);
    band(tr("Mids"), "##eqMid", &b.eqMid, "##eqMidHz", &b.eqMidHz, 200.0f, 8000.0f);
    band(tr("Highs"), "##eqHigh", &b.eqHigh, "##eqHighHz", &b.eqHighHz, 1500.0f, 16000.0f);
    checkbox(tr("Compressor"), &b.compressor);
    ImGui::SetItemTooltip("%s", tr("Turns the bus down while it is over the threshold, so loud and quiet sounds come closer together"));
    if (b.compressor) {
        form::label(tr("Listens to"), tr("Another bus here (a sidechain) turns this one down by how loud that one is: smoother than ducking"));
        busCombo("##sidechain", b.sidechain, m_file, true);
        if (b.sidechain == b.name) b.sidechain.clear();
        form::label(tr("Threshold"));
        form::slider("##compThreshold", &b.compThreshold, -60.0f, 0.0f, "%.1f dB");
        form::label(tr("Ratio"));
        form::slider("##compRatio", &b.compRatio, 1.0f, 20.0f, "%.1f : 1", ImGuiSliderFlags_Logarithmic);
        form::label(tr("Attack"));
        ImGui::DragFloat("##compAttack", &b.compAttack, 0.001f, 0.0f, 1.0f, "%.3f s", ImGuiSliderFlags_AlwaysClamp);
        form::label(tr("Release"));
        ImGui::DragFloat("##compRelease", &b.compRelease, 0.005f, 0.0f, 5.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp);
        form::label(tr("Makeup"), tr("Volume added after it"));
        form::slider("##compMakeup", &b.compMakeup, 0.0f, 24.0f, "%.1f dB");
    }
    bool echo = b.echoTime > 0.0f;
    const float ownEcho = busOf(m_file, b.name).echoTime;
    const bool noEcho = recording() && ownEcho <= 0.0f;
    ImGui::BeginDisabled(noEcho);
    if (checkbox(tr("Echo"), &echo)) b.echoTime = !echo ? 0.0f : ownEcho > 0.0f ? ownEcho : 0.3f;
    ImGui::EndDisabled();
    if (noEcho) ImGui::SetItemTooltip("%s", tr("A snapshot can't turn it on where the bus has none. Add an echo effect that is off, and turn that on."));
    if (echo) {
        form::label(tr("Time"));
        form::slider("##echoTime", &b.echoTime, 0.01f, 2.0f, "%.2f s");
        form::label(tr("Repeats"), tr("How much of each repeat comes back"));
        form::slider("##echoFeedback", &b.echoFeedback, 0.0f, 0.95f, "%.2f");
        form::label(tr("Amount"));
        form::slider("##echoMix", &b.echoMix, 0.0f, 1.0f, "%.2f");
    }
    checkbox(tr("Reverb (amount from reverb zones)"), &b.reverb);
    form::label(tr("Ducked by"));
    busCombo("##duckBy", b.duckBy, m_file, true);
    if (b.duckBy == b.name) b.duckBy.clear();
    if (!b.duckBy.empty()) {
        form::label(tr("Down to"));
        volumeSlider("##duckVolume", b.duckVolume, 1.0f);
        form::label(tr("Attack"));
        ImGui::DragFloat("##attack", &b.duckAttack, 0.005f, 0.0f, 5.0f, "%.2f s");
        form::label(tr("Release"));
        ImGui::DragFloat("##release", &b.duckRelease, 0.005f, 0.0f, 10.0f, "%.2f s");
    }
    checkbox(tr("Limiter"), &b.limiter);
    ImGui::SetItemTooltip("%s", tr("Turns the bus down just before a peak would pass the ceiling, so many sounds at once don't distort. Best on master. Adds 5 ms."));
    if (b.limiter) {
        form::label(tr("Ceiling"));
        form::slider("##ceiling", &b.ceiling, -12.0f, 0.0f, "%.1f dB");
    }
    bool hdr = b.hdrWindow > 0.0f;
    if (checkbox("HDR", &hdr)) b.hdrWindow = hdr ? 30.0f : 0.0f;
    ImGui::SetItemTooltip("%s", tr("Loud sounds push quiet ones down: under an explosion the gun is quiet and steps are gone. Give events their loudness in the Event panel."));
    if (hdr) {
        form::label(tr("Window"), tr("Sounds this far under the loudest one aren't heard"));
        form::slider("##hdrWindow", &b.hdrWindow, 6.0f, 60.0f, "%.0f dB");
        form::label(tr("Release"), tr("How long the quiet ones take to come back"));
        form::slider("##hdrRelease", &b.hdrRelease, 0.0f, 5.0f, "%.2f s");
    }
    const bool snapshot = recording(); // it has no line for this
    ImGui::BeginDisabled(snapshot);
    form::label(tr("Subwoofer"), snapshot ? tr("A snapshot can't change this") : tr("How much of the bus also goes to the subwoofer, below 120 Hz. Heard with 5.1 or 7.1 speakers only."));
    form::slider("##sub", &b.sub, 0.0f, 1.0f, b.sub > 0.0f ? "%.2f" : tr("off"));
    ImGui::EndDisabled();
}

// Moves them in front of the free effects, where they can be put in any order
void App::drawFreeOrder(const BusDef& b) {
    const int count = fixedToFree(b);
    if (!count) return;
    const bool room = b.effects.size() + static_cast<size_t>(count) <= kMaxBusEffects;
    ImGui::Dummy(ImVec2(0.0f, 4.0f * form::dpi()));
    ImGui::BeginDisabled(!room);
    if (ImGui::Button(tr("Change to free order"))) {
        m_busOp = [this, name = b.name] { freeOrder(m_file, name); };
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();
    std::string about = room ? std::string(tr("EQ, compressor and echo become effects of their own, to put in any order. Reverb of the zones, ducking, limiter and HDR stay here."))
                             : trf("At most %d", static_cast<int>(kMaxBusEffects));
    if (room && b.reverb) about += std::string("\n") + tr("It sounds a little different: the zone reverb then comes before them, so the compressor works on it too.");
    ImGui::SetItemTooltip("%s", about.c_str());
}

// ---------------------------------------------------------------- Edits, into the bus or into a snapshot

SnapshotDef* App::recording() {
    if (m_recording.empty()) return nullptr;
    const auto at = std::find_if(m_file.snapshots.begin(), m_file.snapshots.end(), [this](const SnapshotDef& s) { return s.name == m_recording; });
    if (at != m_file.snapshots.end() && (!at->output || at->name == m_output)) return &*at;
    m_recording.clear(); // deleted, renamed by an undo, or an output preset nobody listens to anymore
    return nullptr;
}

void App::record(const std::string& snapshot) {
    m_recording = snapshot;
    const auto s = std::find_if(m_file.snapshots.begin(), m_file.snapshots.end(), [&](const SnapshotDef& o) { return o.name == snapshot; });
    if (s == m_file.snapshots.end()) return;
    if (s->output) m_output = s->name; // it is heard while it is set
    else if (m_audio) m_mixer.setSnapshot(s->name, true);
    m_shell.dock.show("Buses");
}

BusDef App::busShown(const std::string& name) {
    const SnapshotDef* s = recording();
    return s ? withSnapshot(busOf(m_file, name), *s) : busOf(m_file, name);
}

// shown: what busShown gave, edited: what became of it
void App::putBus(const BusDef& shown, const BusDef& edited) {
    if (busText(shown) == busText(edited)) return;
    const BusDef was = busOf(m_file, edited.name);
    BusDef base = was;
    if (SnapshotDef* s = recording()) recordEdit(base, *s, shown, edited);
    else base = edited;
    if (busText(base) != busText(was)) {
        makeBus(m_file, base.name) = base;
        applyVcas(m_file);
    }
}

// ---------------------------------------------------------------- VCAs

// Which VCA holds a bus, in its menu
void App::drawVcaPick(BusDef& b) {
    if (!ImGui::BeginMenu(tr("VCA fader"))) return;
    ImGui::SetItemTooltip("%s", tr("One fader over several buses, wherever they are"));
    if (ImGui::MenuItem(tr("none"), nullptr, b.vca.empty())) b.vca.clear(), b.vcaVolume = 1.0f;
    for (const VcaDef& v : m_file.vcas)
        if (ImGui::MenuItem(v.name.c_str(), nullptr, b.vca == v.name)) b.vca = v.name, b.vcaVolume = v.volume;
    static char name[32] = {};
    ImGui::SetNextItemWidth(140.0f * form::dpi());
    if (ImGui::InputTextWithHint("##newvca", tr("new VCA"), name, sizeof(name), ImGuiInputTextFlags_EnterReturnsTrue) && validName(name)) {
        if (std::none_of(m_file.vcas.begin(), m_file.vcas.end(), [&](const VcaDef& v) { return v.name == name; })) m_file.vcas.push_back({name, 1.0f});
        b.vca = name;
        const auto made = std::find_if(m_file.vcas.begin(), m_file.vcas.end(), [&](const VcaDef& v) { return v.name == b.vca; });
        b.vcaVolume = made->volume;
        name[0] = 0;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndMenu();
}

// The faders, above the buses
void App::drawVcas() {
    const float d = form::dpi();
    int removed = -1;
    for (int i = 0; i < static_cast<int>(m_file.vcas.size()); ++i) {
        VcaDef& v = m_file.vcas[static_cast<size_t>(i)];
        ImGui::PushID(i);
        ImGui::AlignTextToFramePadding();
        ImGui::Text("VCA %s", v.name.c_str());
        ImGui::SameLine(110.0f * d);
        ImGui::SetNextItemWidth(std::min(220.0f * d, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x));
        if (gainSlider("##vca", v.volume)) applyVcas(m_file);
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removed = i;
        ImGui::PopID();
    }
    if (removed < 0) return;
    const std::string gone = m_file.vcas[static_cast<size_t>(removed)].name;
    m_file.vcas.erase(m_file.vcas.begin() + removed);
    for (BusDef& b : m_file.buses)
        if (b.vca == gone) b.vca.clear();
    applyVcas(m_file);
}

// ---------------------------------------------------------------- Strips

// Level with its peak, the fader, what is turned down, and the window of HDR, side by side
void App::drawFader(BusDef& b, const BusInfo& now, float height, const std::vector<HdrInfo>& hdr, const std::vector<VoiceInfo>& voices) {
    const float d = form::dpi();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, pad = 6.0f * d, top = at.y + pad, bottom = at.y + height - pad;
    const auto yOf = [&](float db) { return bottom - (bottom - top) * upTo(db); };
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImU32 back = ImGui::GetColorU32(ImGuiCol_FrameBg), line = ImGui::GetColorU32(mkkit::gray(7)), dim = ImGui::GetColorU32(mkkit::gray(9));

    // The window of HDR: its top is the loudest sound now, and each sound is a tick under it
    float x = at.x;
    const auto window = std::find_if(hdr.begin(), hdr.end(), [&](const HdrInfo& h) { return h.bus == b.name; });
    if (window != hdr.end()) {
        const ImVec2 min(x, top), max(x + 12.0f * d, bottom);
        ImGui::SetCursorScreenPos(min);
        ImGui::InvisibleButton("##hdr", ImVec2(max.x - min.x, max.y - min.y));
        draw.AddRectFilled(min, max, back, 2.0f * d);
        int heard = 0;
        for (const VoiceInfo& v : voices) {
            const EventDef* e = nullptr;
            const std::string name = eventBehind(v.event);
            for (const EventDef& o : m_file.events)
                if (o.name == name) e = &o;
            if (!e || v.waiting || hdrBus(m_file, e->bus) != b.name) continue;
            const float under = std::clamp(hdrUnder(v), -window->window, 0.0f), y = min.y + (max.y - min.y) * -under / std::max(window->window, 1.0f);
            draw.AddLine(ImVec2(min.x + d, y), ImVec2(max.x - d, y), ImGui::GetColorU32(v.virtualVoice ? mkkit::gray(8) : mkkit::accentHover()), 2.0f * d);
            heard += !v.virtualVoice;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", trf("HDR: the loudest sound is at %+.0f dB now, up to %.0f dB under it is heard (%d sounds)", static_cast<double>(window->top), static_cast<double>(window->window), heard).c_str());
        x = max.x + 5.0f * d;
    }

    // Level
    Held& held = m_heldPeaks[b.name];
    const float level = toDb(std::max(now.peak, 1e-6f));
    if (level >= held.db || m_time - held.since > 1.5) held.db = level >= held.db ? level : std::max(level, held.db - 24.0f * ImGui::GetIO().DeltaTime);
    if (level >= held.db) held.since = m_time;
    const ImVec2 meterMin(x, top), meterMax(x + 8.0f * d, bottom);
    draw.AddRectFilled(meterMin, meterMax, back, 2.0f * d);
    if (level > kFaderLow) {
        const float zero = yOf(0.0f), y = yOf(level);
        draw.AddRectFilled(ImVec2(x, std::max(y, zero)), meterMax, ImGui::GetColorU32(mkkit::good()), 2.0f * d);
        if (y < zero) draw.AddRectFilled(ImVec2(x, y), ImVec2(meterMax.x, zero), ImGui::GetColorU32(mkkit::danger()));
    }
    if (held.db > kFaderLow) draw.AddLine(ImVec2(x, yOf(held.db)), ImVec2(meterMax.x, yOf(held.db)), ImGui::GetColorU32(held.db > 0.0f ? mkkit::danger() : mkkit::textStrong()), 1.5f * d);
    x = meterMax.x + 2.0f * d;

    // What compressors and limiters turn it down, from the top
    float down = now.compressorGain * now.limiterGain;
    for (const EffectInfo& e : now.effects) down *= e.gain;
    const float reduction = std::clamp(-toDb(std::max(down, 1e-4f)), 0.0f, 24.0f);
    draw.AddRectFilled(ImVec2(x, top), ImVec2(x + 3.0f * d, bottom), back);
    if (reduction > 0.05f) draw.AddRectFilled(ImVec2(x, top), ImVec2(x + 3.0f * d, top + (bottom - top) * reduction / 24.0f), ImGui::GetColorU32(mkkit::warning()));
    x += 3.0f * d;
    ImGui::SetCursorScreenPos(meterMin);
    ImGui::InvisibleButton("##meter", ImVec2(x - meterMin.x, bottom - top));
    if (ImGui::IsItemHovered()) {
        std::string tip = trf("Level %.1f dB, peak %.1f dB", static_cast<double>(std::max(level, -90.0f)), static_cast<double>(std::max(held.db, -90.0f)));
        if (reduction > 0.05f) tip += "\n" + trf("Turned down by %.1f dB (compressors, limiters)", static_cast<double>(reduction));
        if (now.duck < 0.999f) tip += "\n" + trf("Ducked to %d%%", static_cast<int>(now.duck * 100.0f + 0.5f));
        ImGui::SetTooltip("%s", tip.c_str());
    }

    // The fader
    const float right = at.x + width, mid = (x + 6.0f * d + right) * 0.5f, half = std::min((right - x - 8.0f * d) * 0.5f, 16.0f * d);
    ImGui::SetCursorScreenPos(ImVec2(x + 4.0f * d, at.y));
    ImGui::InvisibleButton("##fader", ImVec2(std::max(right - x - 4.0f * d, 1.0f), height));
    dragGain(b.volume, bottom - top);
    const bool lit = ImGui::IsItemHovered() || ImGui::IsItemActive();
    for (const float db : {12.0f, 0.0f, -12.0f, -24.0f, -36.0f, -48.0f, -60.0f}) {
        const float reach = db == 0.0f ? half : half * 0.6f;
        draw.AddLine(ImVec2(mid - reach, yOf(db)), ImVec2(mid + reach, yOf(db)), db == 0.0f ? dim : line, d);
    }
    draw.AddRectFilled(ImVec2(mid - 1.5f * d, top), ImVec2(mid + 1.5f * d, bottom), ImGui::GetColorU32(mkkit::gray(6)));
    const float y = yOf(toDb(std::max(b.volume, 1e-6f)));
    draw.AddRectFilled(ImVec2(mid - half, y - pad), ImVec2(mid + half, y + pad), ImGui::GetColorU32(lit ? mkkit::gray(11) : mkkit::gray(9)), 3.0f * d);
    draw.AddLine(ImVec2(mid - half + 2.0f * d, y), ImVec2(mid + half - 2.0f * d, y), ImGui::GetColorU32(mkkit::gray(1)), 1.5f * d);
    if (ImGui::IsItemActive()) ImGui::SetTooltip("%s", dbText(b.volume).c_str());
    else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) ImGui::SetTooltip("%s", tr("Drag up or down, Shift is finer, a double-click is 0 dB"));
    ImGui::SetCursorScreenPos(ImVec2(at.x, at.y + height));
    ImGui::Dummy(ImVec2(0.0f, 0.0f));
}

// Its effect slots and sends, from top to bottom
void App::drawSlots(BusDef& b, const BusInfo& now) {
    const float d = form::dpi(), square = ImGui::GetFrameHeight();
    const std::string fixed = busSummary(b, now);
    const ImVec2 from = ImGui::GetCursorScreenPos();
    if (flatRow((std::string(tr("Built in")) + "##fixed").c_str(), fixed.empty() ? mkkit::gray(8) : mkkit::gray(11))) m_busPopup = {b.name, {}, true};
    ImGui::SetItemTooltip("%s\n%s", fixed.empty() ? tr("nothing is on") : fixed.c_str(), tr("EQ, compressor, echo, zone reverb, ducking, limiter and HDR: always here, in this order"));
    std::vector<float> middles; // of the slots, for dropping one between them
    for (size_t i = 0; i < b.effects.size(); ++i) {
        EffectDef& e = b.effects[i];
        ImGui::PushID(e.id.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const auto live = std::find_if(now.effects.begin(), now.effects.end(), [&](const EffectInfo& n) { return n.id == e.id; });
        const bool heard = i < kMaxBusEffects && (live == now.effects.end() ? e.on : live->on); // a snapshot may have turned it on
        ImGui::InvisibleButton("##on", ImVec2(square * 0.7f, square));
        if (ImGui::IsItemClicked()) e.on = !e.on;
        ImGui::SetItemTooltip("%s", e.on ? tr("On. Off: the sound goes past it") : tr("Off: the sound goes past it. A snapshot can turn it on"));
        const ImVec2 dot(at.x + square * 0.35f, at.y + square * 0.5f);
        if (heard) ImGui::GetWindowDrawList()->AddCircleFilled(dot, 4.0f * d, ImGui::GetColorU32(mkkit::good()));
        ImGui::GetWindowDrawList()->AddCircle(dot, 4.0f * d, ImGui::GetColorU32(e.on ? mkkit::good() : mkkit::gray(8)), 0, 1.2f * d);
        ImGui::SameLine(0.0f, 0.0f);
        const bool open = m_busPopup.bus == b.name && m_busPopup.effect == e.id;
        const bool twice = std::count_if(b.effects.begin(), b.effects.end(), [&](const EffectDef& o) { return o.kind == e.kind; }) > 1; // told apart by their names
        if (flatRow((twice ? e.id : std::string(effectText(e.kind)) + "##slot").c_str(), e.on ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : mkkit::gray(9)) && !open) m_busPopup = {b.name, e.id, true};
        if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoHoldToOpenOthers)) {
            m_effectDrag = {b.name, e.id};
            ImGui::SetDragDropPayload(kEffectPayload, nullptr, 0);
            ImGui::TextUnformatted(ImGui::GetIO().KeyCtrl ? trf("Copy %s", effectText(e.kind)).c_str() : effectText(e.kind));
            ImGui::TextDisabled("%s", tr("Ctrl copies"));
            ImGui::EndDragDropSource();
        } else {
            std::string tip = std::string(effectText(e.kind)) + ": " + e.id;
            if (live != now.effects.end() && live->gain < 0.98f) tip += " (" + reductionText(live->gain) + ")";
            ImGui::SetItemTooltip("%s\n%s", tip.c_str(), tr("Click: its values. Drag: another place or bus"));
        }
        if (ImGui::BeginPopupContextItem("##slotMenu")) {
            if (ImGui::MenuItem(iconFont ? (std::string(kIconRemove) + "  " + tr("Remove")).c_str() : tr("Remove"))) m_busOp = [this, bus = b.name, id = e.id] { removeEffect(m_file, bus, id); };
            ImGui::EndPopup();
        }
        middles.push_back(at.y + square * 0.5f);
        ImGui::PopID();
    }
    const bool full = b.effects.size() >= kMaxBusEffects;
    ImGui::BeginDisabled(full);
    if (flatRow((std::string("+ ") + tr("Effect")).c_str(), mkkit::gray(9))) ImGui::OpenPopup("addEffect");
    ImGui::EndDisabled();
    if (full) ImGui::SetItemTooltip("%s", trf("At most %d", static_cast<int>(kMaxBusEffects)).c_str());
    const ImRect area(from, ImVec2(from.x + ImGui::GetContentRegionAvail().x, ImGui::GetItemRectMax().y));
    if (ImGui::BeginDragDropTargetCustom(area, ImGui::GetID("##slots"))) {
        size_t place = 0;
        while (place < middles.size() && ImGui::GetIO().MousePos.y > middles[place]) ++place;
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kEffectPayload, ImGuiDragDropFlags_AcceptBeforeDelivery | ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
            const float y = place < middles.size() ? middles[place] - square * 0.5f - 2.0f * d : ImGui::GetItemRectMin().y - 2.0f * d;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(area.Min.x, y), ImVec2(area.Max.x, y), ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0f * d);
            if (p->IsDelivery()) {
                m_busOp = [this, drag = m_effectDrag, to = b.name, place, copy = ImGui::GetIO().KeyCtrl] {
                    std::string id = drag.second;
                    if (!moveEffect(m_file, drag.first, id, to, place, copy)) notify(trf("%s has no room: at most %d effects", to.c_str(), static_cast<int>(kMaxBusEffects)), true);
                };
            }
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopup("addEffect")) {
        EffectKind kind{};
        if (effectMenu(kind)) {
            EffectDef e = defaultEffect(kind);
            e.id = freeEffectId(b.effects, effectName(kind));
            m_busPopup = {b.name, e.id, true};
            b.effects.push_back(std::move(e));
        }
        ImGui::EndPopup();
    }
    if (b.name == "master") return; // it can't send

    const auto can = [&](const std::string& to) { return canSend(m_file, b.name, to); };
    for (SendDef& s : b.sends) {
        ImGui::PushID(s.bus.c_str());
        knob("##amount", s.amount);
        const auto menu = [&] {
            if (!ImGui::BeginPopupContextItem("##sendMenu")) return;
            if (ImGui::MenuItem(iconFont ? (std::string(kIconRemove) + "  " + tr("Remove")).c_str() : tr("Remove"))) removeSend(b.name, s.bus);
            ImGui::EndPopup();
        };
        menu();
        ImGui::SameLine(0.0f, 2.0f * d);
        const bool playing = knownBus(m_file, s.bus) && !loopsBack(b, s.bus);
        ImGui::PushStyleColor(ImGuiCol_Text, playing ? busColor(s.bus) : mkkit::warning());
        form::fitText(s.bus.c_str(), ImGui::GetContentRegionAvail().x);
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", playing ? trf("Send to %s: %s. A right-click removes it.", s.bus.c_str(), dbText(s.amount).c_str()).c_str()
                                            : tr("Not heard: the bus isn't there, or it would come back round"));
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) ImGui::OpenPopup("##sendText");
        if (ImGui::BeginPopup("##sendText")) {
            if (ImGui::MenuItem(iconFont ? (std::string(kIconRemove) + "  " + tr("Remove")).c_str() : tr("Remove"))) removeSend(b.name, s.bus);
            ImGui::EndPopup();
        }
        ImGui::PopID();
    }
    if (b.sends.size() >= kMaxBusSends) return;
    if (flatRow((std::string("+ ") + tr("Send")).c_str(), mkkit::gray(9))) ImGui::OpenPopup("addSend");
    if (ImGui::BeginPopup("addSend")) {
        std::string to;
        if (sendMenu(b.sends, can, to)) b.sends.push_back({to, 0.25f});
        ImGui::EndPopup();
    }
}

bool App::loopsBack(const BusDef& b, const std::string& to) const { // the send that is there isn't in the way itself
    return b.name == "master" || to == b.name || reaches(m_file, to, b.name);
}

void App::removeSend(const std::string& bus, const std::string& to) {
    m_busOp = [this, bus, to] {
        if (BusDef* b = busIn(m_file, bus)) std::erase_if(b->sends, [&](const SendDef& s) { return s.bus == to; });
        for (SnapshotDef& s : m_file.snapshots) std::erase_if(s.sets, [&](const SnapshotSet& x) { return x.bus == bus && x.what == "send." + to; });
        if (BusDef* b = busIn(m_file, bus)) std::erase_if(b->curves, [&](const CurveDef& c) { return c.target == "send." + to; });
    };
}

void App::drawStrip(const Strip& strip, BusDef& b, const BusInfo& now, ImVec2 size, bool low, const std::vector<HdrInfo>& hdr, const std::vector<VoiceInfo>& voices) {
    const float d = form::dpi(), square = ImGui::GetFrameHeight(), gapY = ImGui::GetStyle().ItemSpacing.y;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, mkkit::gray(3));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0f * d);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * d, 4.0f * d));
    const bool drawn = ImGui::BeginChild("##strip", size, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    if (!drawn) {
        ImGui::EndChild();
        return;
    }
    if (flatRow((b.name + "##name").c_str(), busColor(b.name))) ImGui::OpenPopup("busMenu");
    if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) ImGui::OpenPopup("busMenu");
    if (b.name == "master") ImGui::SetItemTooltip("%s", tr("Everything ends here"));
    else ImGui::SetItemTooltip("%s\n%s", trf(strip.back ? "Goes into %s. Others send to it" : "Goes into %s", b.parent.c_str()).c_str(), tr("Click: change it"));
    ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y), ImVec2(ImGui::GetWindowPos().x + size.x, ImGui::GetWindowPos().y + 3.0f * d),
                                              ImGui::GetColorU32(busColor(b.name)), 5.0f * d, ImDrawFlags_RoundCornersTop);
    if (ImGui::BeginPopup("busMenu")) {
        if (b.name != "master") {
            ImGui::TextDisabled("%s", tr("Goes into"));
            for (const std::string& n : busNames(m_file)) {
                if (n == b.name) continue;
                const bool round = reaches(m_file, n, b.name) && n != b.parent;
                if (ImGui::Selectable(n.c_str(), n == b.parent, round ? ImGuiSelectableFlags_Disabled : 0)) b.parent = n;
            }
            ImGui::Separator();
        }
        drawVcaPick(b);
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Where it is used..."))) showUses(UseKind::Bus, b.name);
        const bool there = busIn(m_file, b.name) != nullptr;
        if (ImGui::MenuItem(iconFont ? (std::string(kIconRemove) + "  " + tr("Remove bus")).c_str() : tr("Remove bus"), nullptr, false, there)) m_busOp = [this, name = b.name] { removeBus(name); };
        ImGui::SetItemTooltip("%s", tr("A standard bus stays, without its settings"));
        ImGui::EndPopup();
    }

    const float buttons = square * 2.0f + gapY * 2.0f; // the number, M and S
    const float room = ImGui::GetContentRegionAvail().y;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 1.0f * d));
    if (low) { // beside each other
        const float left = ImGui::GetContentRegionAvail().x - 88.0f * d;
        ImGui::BeginChild("##slots", ImVec2(left, room));
        drawSlots(b, now);
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 8.0f * d);
        ImGui::BeginChild("##fader", ImVec2(0.0f, room));
    } else {
        const float fader = std::clamp(room * 0.45f, 110.0f * d, 260.0f * d);
        ImGui::BeginChild("##slots", ImVec2(0.0f, std::max(room - fader - buttons, 40.0f * d)));
        drawSlots(b, now);
        ImGui::EndChild();
        ImGui::BeginChild("##fader", ImVec2(0.0f, 0.0f));
    }
    drawFader(b, now, std::max(ImGui::GetContentRegionAvail().y - buttons, 40.0f * d), hdr, voices);
    float db = std::max(toDb(b.volume), kFaderLow);
    ImGui::SetNextItemWidth(-FLT_MIN);
    if (ImGui::DragFloat("##db", &db, 0.1f, kFaderLow, kFaderHigh, db <= kFaderLow ? tr("off") : "%+.1f dB", ImGuiSliderFlags_AlwaysClamp)) b.volume = faderGain(db);
    auditionLetters(b.name, m_audition.muteBuses, m_audition.soloBuses);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::EndChild();
}

void App::removeBus(const std::string& name) {
    dropBus(m_file, name);
    if (m_busPopup.bus == name) m_busPopup = {};
}

void App::drawMixer(const std::vector<BusInfo>& live) {
    std::vector<HdrInfo> hdr;
    std::vector<VoiceInfo> voices;
    if (m_audio) m_mixer.hdr(hdr);
    if (!hdr.empty()) m_mixer.voices(voices);
    const float d = form::dpi(), height = ImGui::GetContentRegionAvail().y;
    const bool low = height < 330.0f * d;
    const float width = (low ? kLowStrip : kTallStrip) * d;
    const bool pinned = ImGui::GetContentRegionAvail().x >= width * 3.0f; // master stays in view beside the others
    const float bar = ImGui::GetStyle().ScrollbarSize, inner = std::max(height - bar, 150.0f * d);
    const std::vector<Strip> all = strips(m_file);
    const bool anyReturn = std::any_of(all.begin(), all.end(), [](const Strip& s) { return s.back; });
    const float others = static_cast<float>(all.size() - 1) * (width + 4.0f * d) - 4.0f * d + (anyReturn ? 10.0f * d : 0.0f);
    ImGui::BeginChild("##strips", ImVec2(pinned ? std::min(others, ImGui::GetContentRegionAvail().x - width - 14.0f * d) : 0.0f, inner + bar), 0, ImGuiWindowFlags_HorizontalScrollbar);
    bool returns = false;
    for (size_t i = 0; i < all.size(); ++i) {
        const Strip& s = all[i];
        const bool last = s.name == "master" && pinned;
        if (last) ImGui::EndChild();
        const bool apart = (s.back && !std::exchange(returns, true)) || (s.name == "master" && i > 0);
        if (i > 0) ImGui::SameLine(0.0f, (apart ? 14.0f : 4.0f) * d - (last ? d : 0.0f));
        ImGui::PushID(s.name.c_str());
        const auto at = std::find_if(live.begin(), live.end(), [&](const BusInfo& n) { return n.name == s.name; });
        const BusDef shown = busShown(s.name);
        BusDef edited = shown;
        drawStrip(s, edited, at == live.end() ? BusInfo{} : *at, ImVec2(width, inner), low, hdr, voices);
        putBus(shown, edited);
        ImGui::PopID();
        if (s.name == "master" && !pinned) ImGui::EndChild();
    }
}

// The values of one effect, or the fixed ones of a bus
void App::drawBusPopup(const std::vector<BusInfo>& live) {
    if (std::exchange(m_busPopup.open, false)) ImGui::OpenPopup("busEffect");
    ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetMainViewport()->WorkSize.y * 0.9f));
    if (!ImGui::BeginPopup("busEffect")) {
        m_busPopup = {};
        return;
    }
    const std::string bus = m_busPopup.bus;
    ImGui::Dummy(ImVec2(340.0f * form::dpi(), 0.0f)); // a popup sizes to its content: room for the two columns
    const auto now = std::find_if(live.begin(), live.end(), [&](const BusInfo& n) { return n.name == bus; });
    const BusDef shown = busShown(bus);
    BusDef edited = shown;
    if (m_busPopup.effect.empty()) {
        form::section(bus.c_str());
        drawFixedEffects(edited);
        drawFreeOrder(busOf(m_file, bus)); // it changes the bus itself, not what a snapshot makes of it
    } else if (EffectDef* e = effectIn(edited.effects, m_busPopup.effect); !e) {
        ImGui::CloseCurrentPopup(); // an undo took it away
    } else {
        const float square = ImGui::GetFrameHeight();
        checkbox("##on", &e->on);
        ImGui::SetItemTooltip("%s", e->on ? tr("On. Off: the sound goes past it") : tr("Off: the sound goes past it. A snapshot can turn it on"));
        ImGui::SameLine();
        form::fitText((std::string(effectText(e->kind)) + "  \xC2\xB7  " + bus).c_str(), ImGui::GetContentRegionAvail().x - square - ImGui::GetStyle().ItemSpacing.x); // U+00B7 middle dot
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) {
            m_busOp = [this, bus, id = e->id] { removeEffect(m_file, bus, id); };
            ImGui::CloseCurrentPopup();
        }
        form::label(tr("Name"), tr("What curves and snapshots call it"));
        std::string name = e->id, error;
        if (idField(name, [&](const std::string& n) { return freeEffectId(edited.effects, n) == n; }, error)) {
            m_busOp = [this, bus, id = e->id, name] {
                renameEffect(m_file, bus, id, name);
                if (m_busPopup.effect == id) m_busPopup.effect = name;
            };
        }
        if (!error.empty()) notify(error, true);
        float gain = 1.0f;
        if (now != live.end())
            for (const EffectInfo& n : now->effects)
                if (n.id == e->id) gain = n.gain;
        drawEffect(*e, nullptr, bus, gain);
    }
    putBus(shown, edited);
    ImGui::EndPopup();
}

// ---------------------------------------------------------------- The panel

void App::drawBuses() {
    bool* open = m_shell.dock.panel("Buses"); // nullptr: closed
    if (!open) return;
    ImGui::Begin(panelTitle(kIconLayers, "Buses").c_str(), open);
    if (ImGui::GetCurrentWindow()->SkipItems) { // another tab is in front
        ImGui::End();
        return;
    }
    std::vector<BusInfo> live;
    if (m_audio) m_mixer.buses(live);
    const float d = form::dpi();
    // Three strips and master fit: faders. The user's choice stays
    const bool faders = m_busView == BusView::Auto ? ImGui::GetContentRegionAvail().x >= (ImGui::GetContentRegionAvail().y < 360.0f * d ? kLowStrip : kTallStrip) * 3.0f * d : m_busView == BusView::Faders;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 3.0f * d); // the track around the segments
    form::beginSegments();
    if (form::segment(tr("Faders"), faders)) m_busView = BusView::Faders;
    if (form::segment(tr("Table"), !faders)) m_busView = BusView::Table;
    form::endSegments();
    ImGui::SameLine(0.0f, 14.0f * d);
    static char name[48] = {};
    ImGui::SetNextItemWidth(std::clamp(ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemSpacing.x, 40.0f * d, 160.0f * d));
    ImGui::InputTextWithHint("##newbus", tr("bus name"), name, sizeof(name));
    ImGui::SameLine();
    ImGui::BeginDisabled(!validName(name) || knownBus(m_file, name));
    if (iconButton(kIconAdd, tr("Add bus"))) {
        makeBus(m_file, name);
        name[0] = 0;
    }
    ImGui::EndDisabled();
    const SnapshotDef* set = recording();
    if (set) {
        const std::string text = trf("Changes go into the snapshot %s", set->name.c_str());
        const float done = ImGui::CalcTextSize(tr("Done")).x + ImGui::GetStyle().FramePadding.x * 2.0f + ImGui::GetStyle().ItemSpacing.x;
        ImGui::SameLine(0.0f, 14.0f * d);
        if (ImGui::GetContentRegionAvail().x < done + 80.0f * d) ImGui::NewLine();
        form::fitText(text.c_str(), std::min(ImGui::GetContentRegionAvail().x - done, ImGui::CalcTextSize(text.c_str()).x + 1.0f), ImGuiCol_Text);
        ImGui::SetItemTooltip("%s", tr("Faders, sends and effect values are set for while it is on. New effects and their order are still the bus's own."));
        ImGui::SameLine();
        if (ImGui::Button(tr("Done"))) m_recording.clear();
    }
    drawVcas();
    const ImVec2 top = ImGui::GetCursorScreenPos();
    if (faders) drawMixer(live);
    else drawBusTable(live);
    if (set) {
        const ImVec2 at = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        ImGui::GetForegroundDrawList(ImGui::GetWindowViewport())
            ->AddRect(ImVec2(at.x + d, std::min(top.y, at.y + ImGui::GetFrameHeight()) + d), ImVec2(at.x + size.x - d, at.y + size.y - d), ImGui::GetColorU32(mkkit::warning()), 3.0f * d, 0, 2.0f * d);
    }
    drawBusPopup(live);
    ImGui::End();
}

void App::drawBusTable(const std::vector<BusInfo>& live) {
    const bool narrow = ImGui::GetContentRegionAvail().x < 520.0f * form::dpi(); // the names need the room; the parent is in the popup then
    const ImGuiTableColumnFlags wide = ImGuiTableColumnFlags_WidthStretch | (narrow ? ImGuiTableColumnFlags_Disabled : 0);
    if (!ImGui::BeginTable("##buses", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) return;
    // Fixed shares: a long list of effects is cut (its tooltip has all of it) instead of squeezing the others
    ImGui::TableSetupColumn(tr("Bus"), ImGuiTableColumnFlags_WidthStretch, 1.5f);
    ImGui::TableSetupColumn(tr("Parent"), wide, 1.1f);
    ImGui::TableSetupColumn(tr("Mix volume"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn(tr("Level"), wide, 0.8f);
    ImGui::TableSetupColumn(tr("Effects"), ImGuiTableColumnFlags_WidthStretch, 1.4f);
    ImGui::TableHeadersRow();
    for (const std::string& name : busNames(m_file)) {
        const auto at = std::find_if(live.begin(), live.end(), [&](const BusInfo& n) { return n.name == name; });
        const BusInfo now = at == live.end() ? BusInfo{} : *at;
        const BusDef shown = busShown(name);
        BusDef b = shown;
        const bool there = busIn(m_file, name) != nullptr;
        ImGui::PushID(name.c_str());
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        auditionLetters(name, m_audition.muteBuses, m_audition.soloBuses);
        ImGui::SameLine();
        form::fitText(name.c_str(), ImGui::GetContentRegionAvail().x - (there ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x : 0.0f));
        if (there) {
            ImGui::SameLine();
            if (iconButton(kIconRemove, tr("Remove"))) m_busOp = [this, name] { removeBus(name); };
        }
        ImGui::TableNextColumn();
        const auto parent = [&] {
            if (!ImGui::BeginCombo("##parent", b.parent.c_str())) return;
            for (const std::string& n : busNames(m_file))
                if (n != name && ImGui::Selectable(n.c_str(), b.parent == n)) b.parent = n;
            ImGui::EndCombo();
        };
        if (name != "master") {
            if (!narrow) {
                ImGui::SetNextItemWidth(-FLT_MIN);
                parent();
            }
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("-");
        }
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        volumeSlider("##mix", b.volume, 1.5f);
        ImGui::TableNextColumn();
        char overlay[16];
        std::snprintf(overlay, sizeof(overlay), "%.2f", static_cast<double>(now.peak));
        ImGui::ProgressBar(std::min(now.peak, 1.0f), ImVec2(-FLT_MIN, 0), overlay);
        ImGui::TableNextColumn();
        std::string summary = busSummary(b, now);
        for (const EffectDef& e : b.effects) summary += (summary.empty() ? "" : ", ") + std::string(effectText(e.kind)) + (e.on ? "" : std::string(" (") + tr("off") + ")");
        for (const SendDef& s : b.sends) summary += (summary.empty() ? "" : ", ") + trf("send to %s", s.bus.c_str());
        if (flatRow(((summary.empty() ? std::string(tr("none...")) : summary + "...") + "###effects").c_str(), ImGui::GetStyleColorVec4(ImGuiCol_Text))) ImGui::OpenPopup("fx");
        if (!summary.empty()) ImGui::SetItemTooltip("%s", summary.c_str());
        ImGui::SetNextWindowSizeConstraints(ImVec2(0.0f, 0.0f), ImVec2(FLT_MAX, ImGui::GetMainViewport()->WorkSize.y * 0.9f));
        if (ImGui::BeginPopup("fx")) {
            ImGui::Dummy(ImVec2(340.0f * form::dpi(), 0.0f)); // a popup sizes to its content: room for the two columns
            if (narrow && name != "master") {
                form::label(tr("Parent"));
                parent();
            }
            drawVcaPick(b);
            drawFixedEffects(b);
            drawFreeOrder(busOf(m_file, name));
            form::section(tr("Effects in your order"));
            drawEffectList(b.effects, nullptr, kMaxBusEffects, name, &now.effects, [&](const std::string& wish) { return freeEffectId(b.effects, wish); },
                           [&](const std::string& from, const std::string& to) { m_busOp = [this, name, from, to] { moveSets(m_file, name, from, name, to); }; });
            if (name != "master") {
                form::section(tr("Sends"));
                drawSendList(b.sends, nullptr, kMaxBusSends, [&](const std::string& to) { return sendIn(b.sends, to) ? !loopsBack(b, to) : canSend(m_file, name, to); },
                             [&](const std::string& to) { removeSend(name, to); });
            }
            ImGui::EndPopup();
        }
        putBus(shown, b);
        ImGui::PopID();
    }
    ImGui::EndTable();
}

} // namespace mkaudio::tool
