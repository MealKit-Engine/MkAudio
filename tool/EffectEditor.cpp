// The editor of effects and sends in App (App.h): the same one for buses (MixerView.cpp, the table of buses) and for the Event panel's section.
#include "App.h"
#include "AppShared.h"
#include "EffectEditor.h"
#include "Shorthand.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

// ---------------------------------------------------------------- Words

const char* effectText(EffectKind kind) {
    switch (kind) {
    case EffectKind::Eq: return tr("EQ");
    case EffectKind::Compressor: return tr("Compressor");
    case EffectKind::Echo: return tr("Echo");
    case EffectKind::Reverb: return tr("Reverb");
    case EffectKind::Limiter: return tr("Limiter");
    case EffectKind::Distortion: return tr("Distortion");
    case EffectKind::Chorus: return tr("Chorus");
    case EffectKind::Flanger: return tr("Flanger");
    case EffectKind::Pitch: return tr("Pitch shift");
    case EffectKind::Tremolo: return tr("Tremolo");
    case EffectKind::Radio: return tr("Radio");
    case EffectKind::Convolution: return tr("Convolution");
    case EffectKind::Stereo: return tr("Stereo width");
    case EffectKind::Filter: return tr("Filter");
    case EffectKind::Gate: return tr("Noise gate");
    case EffectKind::Phaser: return tr("Phaser");
    case EffectKind::Crusher: return tr("Bit crusher");
    case EffectKind::Parametric: return tr("Parametric EQ");
    case EffectKind::Multiband: return tr("Multiband compressor");
    }
    return "";
}

namespace {

const char* effectAbout(EffectKind kind) {
    switch (kind) {
    case EffectKind::Eq: return tr("Turns low, middle and high tones up or down");
    case EffectKind::Compressor: return tr("Turns it down while it is over the threshold, so loud and quiet come closer together");
    case EffectKind::Echo: return tr("Repeats that get quieter");
    case EffectKind::Reverb: return tr("A room, made by calculation: cheap");
    case EffectKind::Limiter: return tr("Holds peaks under the ceiling. Adds 5 ms");
    case EffectKind::Distortion: return tr("Overdriven: grit, guitar amps, broken speakers");
    case EffectKind::Chorus: return tr("Copies that wobble in time: wide and soft");
    case EffectKind::Flanger: return tr("One copy very close behind: a jet passing by");
    case EffectKind::Pitch: return tr("Higher or lower at the same speed, for voices and creatures. Adds 25 ms");
    case EffectKind::Tremolo: return tr("The volume goes up and down");
    case EffectKind::Radio: return tr("A walkie-talkie: narrow, driven, with noise");
    case EffectKind::Convolution: return tr("The sound of a real room or thing, from a recording of it");
    case EffectKind::Stereo: return tr("Wider or narrower, and for headphones some of each side on the other");
    case EffectKind::Filter: return tr("Cuts or lifts around one pitch, with a resonance to sweep");
    case EffectKind::Gate: return tr("Silent while it is quieter than the threshold: cuts hiss and tails");
    case EffectKind::Phaser: return tr("Notches that wander through the sound: a swirl");
    case EffectKind::Crusher: return tr("Fewer bits and a lower sample rate: old consoles, broken radios");
    case EffectKind::Parametric: return tr("Four bands, each with its own pitch, gain and width");
    case EffectKind::Multiband: return tr("Lows, mids and highs, each held by a compressor of its own");
    }
    return "";
}

const char* simpleKeyText(std::string_view key) {
    if (key == "highpass") return tr("High-pass");
    if (key == "eqLow") return tr("Lows");
    if (key == "eqLowHz") return tr("Lows below");
    if (key == "eqMid") return tr("Mids");
    if (key == "eqMidHz") return tr("Mids around");
    if (key == "eqHigh") return tr("Highs");
    if (key == "eqHighHz") return tr("Highs above");
    if (key == "threshold") return tr("Threshold");
    if (key == "ratio") return tr("Ratio");
    if (key == "attack") return tr("Attack");
    if (key == "release") return tr("Release");
    if (key == "makeup") return tr("Makeup");
    if (key == "time") return tr("Time");
    if (key == "feedback") return tr("Repeats");
    if (key == "mix") return tr("Amount");
    if (key == "room") return tr("Room size");
    if (key == "damp") return tr("Damping");
    if (key == "width") return tr("Width");
    if (key == "wet") return tr("Wet");
    if (key == "dry") return tr("Dry");
    if (key == "ceiling") return tr("Ceiling");
    if (key == "drive") return tr("Drive");
    if (key == "tone") return tr("Tone");
    if (key == "rate") return tr("Rate");
    if (key == "depth") return tr("Depth");
    if (key == "semitones") return tr("Semitones");
    if (key == "low") return tr("Cuts below");
    if (key == "high") return tr("Cuts above");
    if (key == "noise") return tr("Noise");
    if (key == "gain") return tr("Gain");
    if (key == "cross") return tr("Crossfeed");
    if (key == "type") return tr("Type");
    if (key == "cutoff") return tr("Frequency");
    if (key == "q") return tr("Resonance");
    if (key == "range") return tr("Turns down by");
    if (key == "hold") return tr("Hold");
    if (key == "bits") return tr("Bits");
    if (key == "sampleRate") return tr("Sample rate");
    if (key == "freq1") return tr("Band 1: pitch");
    if (key == "gain1") return tr("Band 1: gain");
    if (key == "q1") return tr("Band 1: Q");
    if (key == "freq2") return tr("Band 2: pitch");
    if (key == "gain2") return tr("Band 2: gain");
    if (key == "q2") return tr("Band 2: Q");
    if (key == "freq3") return tr("Band 3: pitch");
    if (key == "gain3") return tr("Band 3: gain");
    if (key == "q3") return tr("Band 3: Q");
    if (key == "freq4") return tr("Band 4: pitch");
    if (key == "gain4") return tr("Band 4: gain");
    if (key == "q4") return tr("Band 4: Q");
    if (key == "lowSplit") return tr("Lows end at");
    if (key == "highSplit") return tr("Highs start at");
    if (key == "lowThreshold") return tr("Lows: threshold");
    if (key == "midThreshold") return tr("Mids: threshold");
    if (key == "highThreshold") return tr("Highs: threshold");
    if (key == "lowGain") return tr("Lows: volume");
    if (key == "midGain") return tr("Mids: volume");
    if (key == "highGain") return tr("Highs: volume");
    if (key == "on") return tr("on");
    return nullptr;
}

const char* keyAbout(EffectKind kind, std::string_view key) {
    if (key == "highpass") return tr("Cuts everything lower than this: rumble under voices, for example");
    if (key == "makeup") return tr("Volume added after it");
    if (kind == EffectKind::Filter && key == "gain") return tr("Only of a peak: how much it lifts or cuts");
    if (kind == EffectKind::Gate && key == "hold") return tr("How long it stays open after the sound gets quiet");
    if (kind == EffectKind::Echo && key == "feedback") return tr("How much of each repeat comes back");
    if (kind == EffectKind::Flanger && key == "feedback") return tr("How sharp it is. Below 0 it sounds hollow");
    if (kind == EffectKind::Echo && key == "mix") return tr("How loud the repeats are");
    if (key == "mix") return tr("0 is the sound as it was, 1 only the effect");
    if (key == "wet") return tr("How loud the room is");
    if (key == "dry") return tr("How loud the sound itself stays. On a bus that others send to, 0");
    if (key == "damp") return tr("Highs of the room die away faster");
    if (key == "tone") return tr("Cuts the harsh highs the drive makes");
    if (key == "noise") return tr("Hiss while there is sound");
    if (key == "gain") return tr("Of the room. Recordings are brought to about the same loudness first");
    if (key == "cross") return tr("Some of the left on the right and back, as with speakers: easier to hear on headphones");
    if (kind == EffectKind::Stereo && key == "width") return tr("0 is mono, 1 as it is, 2 twice as wide");
    return nullptr;
}

std::string pointed(std::string_view key) { return std::string(key) + "Hz"; }

} // namespace

const char* effectKeyText(EffectKind kind, std::string_view key) {
    if (kind == EffectKind::Flanger && key == "feedback") return tr("Feedback");
    if (const char* text = simpleKeyText(key)) return text;
    for (const EffectKey& k : effectKeys(kind))
        if (key == k.name) return k.name; // a newer one: as in the file
    return "";
}

const char* busKeyText(std::string_view key) {
    if (key == "ceiling") return tr("Limiter: ceiling");
    if (key == "compThreshold") return tr("Compressor: threshold");
    if (key == "compRatio") return tr("Compressor: ratio");
    if (key == "compAttack") return tr("Compressor: attack");
    if (key == "compRelease") return tr("Compressor: release");
    if (key == "compMakeup") return tr("Compressor: makeup");
    if (key == "echoTime") return tr("Echo: time");
    if (key == "echoFeedback") return tr("Echo: repeats");
    if (key == "echoMix") return tr("Echo: amount");
    if (key == "duckVolume") return tr("Ducking: down to");
    if (key == "duckAttack") return tr("Ducking: attack");
    if (key == "duckRelease") return tr("Ducking: release");
    if (key == "hdrWindow") return tr("HDR: window");
    if (key == "hdrRelease") return tr("HDR: release");
    if (key == "sub") return tr("subwoofer");
    if (const char* text = simpleKeyText(key)) return text;
    for (const BusKey& k : busKeys())
        if (key == k.key.name) return k.key.name;
    return "";
}

std::string whatText(const BusDef& bus, const std::string& what) {
    if (what.rfind("send.", 0) == 0) return trf("send to %s", what.substr(5).c_str());
    const size_t dot = what.rfind('.');
    if (dot == std::string::npos) {
        const char* text = busKeyText(what);
        return *text ? text : what;
    }
    const std::string id = what.substr(0, dot);
    const EffectDef* d = effectIn(bus.effects, id);
    const char* key = d ? effectKeyText(d->kind, what.substr(dot + 1)) : simpleKeyText(what.substr(dot + 1));
    return id + ": " + (key && *key ? std::string(key) : what.substr(dot + 1));
}

// ---------------------------------------------------------------- Controls

const char* unitFormat(const EffectKey& key) {
    const std::string_view unit = key.unit;
    if (unit == "Hz") return key.max <= 100.0f ? "%.2f Hz" : "%.0f Hz";
    if (unit == "dB") return key.min < 0.0f && key.max > 0.0f ? "%+.1f dB" : "%.1f dB";
    if (unit == "s") return "%.3f s";
    if (unit == "rpm") return "%.0f rpm";
    if (unit == "ms") return "%.1f ms";
    if (unit == ":1") return "%.1f : 1";
    if (unit == "semitones") return tr("%+.1f semitones");
    return "%.2f";
}

std::string keyFormat(const EffectKey& key, float value) { return key.min <= 0.0f && value <= 0.0f && std::string_view(key.unit) == "Hz" ? tr("off") : unitFormat(key); }

namespace {

// After a slider: the second press of a double-click sets it instead of moving it on
bool doubleClicked() {
    if (!ImGui::IsItemHovered() || !ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) return false;
    ImGui::ClearActiveID();
    return true;
}

} // namespace

bool keySlider(const char* id, const EffectKey& key, float& value) {
    if (key.choices) {
        const char* const names[] = {tr("Low-pass"), tr("High-pass"), tr("Band-pass"), tr("Notch"), tr("Peak")}; // of a filter's type, the only choice so far
        const int now = std::clamp(static_cast<int>(std::lround(value)), 0, 4);
        bool picked = false;
        if (ImGui::BeginCombo(id, names[now])) {
            for (int i = 0; i < 5; ++i)
                if (ImGui::Selectable(names[i], i == now)) value = static_cast<float>(i), picked = true;
            ImGui::EndCombo();
        }
        return picked;
    }
    const std::string format = keyFormat(key, value);
    bool changed = form::slider(id, &value, key.min, key.max, format.c_str(), key.log ? ImGuiSliderFlags_Logarithmic : 0);
    if (changed) dragged(value, key.log ? std::max(std::fabs(value), 0.01f) * 10.0f : key.max - key.min);
    if (doubleClicked() && value != key.initial) {
        value = key.initial;
        changed = true;
    }
    return changed;
}

bool gainSlider(const char* id, float& gain) {
    float db = std::max(toDb(gain), kFaderLow);
    if (form::slider(id, &db, kFaderLow, kFaderHigh, db <= kFaderLow ? tr("off") : "%+.1f dB")) {
        gain = faderGain(db);
        if (doubleClicked()) gain = 1.0f;
        return true;
    }
    if (!doubleClicked() || gain == 1.0f) return false;
    gain = 1.0f;
    return true;
}

bool volumeSlider(const char* id, float& gain, float most, const char* prefix) {
    float db = std::max(toDb(gain), kFaderLow);
    const std::string format = (prefix ? std::string(prefix) + " " : std::string()) + (db <= kFaderLow ? std::string(tr("off")) : std::string("%+.1f dB"));
    if (form::slider(id, &db, kFaderLow, std::min(toDb(most), kFaderHigh), format.c_str())) {
        gain = faderGain(db);
        if (doubleClicked()) gain = 1.0f;
        return true;
    }
    if (!doubleClicked() || gain == 1.0f) return false;
    gain = 1.0f;
    return true;
}

std::string volumeText(float gain) { return toDb(gain) <= kFaderLow ? std::string(tr("off")) : mkkit::format("%+.1f dB", static_cast<double>(toDb(gain))); }

bool effectMenu(EffectKind& picked) {
    bool any = false;
    const auto group = [&](const char* title, std::initializer_list<EffectKind> kinds) {
        ImGui::TextDisabled("%s", title);
        for (const EffectKind k : kinds) {
            if (ImGui::Selectable((std::string("   ") + effectText(k)).c_str())) picked = k, any = true;
            ImGui::SetItemTooltip("%s", effectAbout(k));
        }
    };
    group(tr("Tone"), {EffectKind::Eq, EffectKind::Parametric, EffectKind::Filter});
    group(tr("Dynamics"), {EffectKind::Compressor, EffectKind::Multiband, EffectKind::Limiter, EffectKind::Gate});
    group(tr("Space"), {EffectKind::Reverb, EffectKind::Convolution, EffectKind::Echo, EffectKind::Stereo});
    group(tr("Movement"), {EffectKind::Chorus, EffectKind::Flanger, EffectKind::Phaser, EffectKind::Tremolo});
    group(tr("Character"), {EffectKind::Distortion, EffectKind::Crusher, EffectKind::Radio, EffectKind::Pitch});
    return any;
}

// ---------------------------------------------------------------- Pictures

namespace {

struct Plot {
    ImVec2 min, max;
    ImDrawList* draw = nullptr;
    float height() const { return max.y - min.y; }
    float width() const { return max.x - min.x; }
};
Plot plot(const char* id, float height) {
    const float d = form::dpi();
    Plot p;
    p.min = ImGui::GetCursorScreenPos();
    p.max = ImVec2(p.min.x + std::max(ImGui::GetContentRegionAvail().x, 30.0f), p.min.y + std::floor(height * d));
    ImGui::InvisibleButton(id, ImVec2(p.width(), p.height()));
    p.draw = ImGui::GetWindowDrawList();
    p.draw->AddRectFilled(p.min, p.max, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * d);
    return p;
}

// What an EQ, a filter or a parametric EQ does to each tone, 20 Hz to 20 kHz, -24 to +24 dB
void curvePlot(const EffectDef& d) {
    const Plot p = plot("##eq", d.kind == EffectKind::Parametric ? 96.0f : 64.0f);
    const auto yOf = [&](double db) { return p.min.y + p.height() * static_cast<float>(0.5 - std::clamp(db, -24.0, 24.0) / 52.0); };
    const auto xOf = [&](float hz) { return p.min.x + p.width() * std::log(hz / 20.0f) / std::log(1000.0f); };
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(5));
    p.draw->AddLine(ImVec2(p.min.x, yOf(0.0)), ImVec2(p.max.x, yOf(0.0)), line);
    for (const float mark : {100.0f, 1000.0f, 10000.0f}) p.draw->AddLine(ImVec2(xOf(mark), p.min.y), ImVec2(xOf(mark), p.max.y), line);
    const int steps = std::max(static_cast<int>(p.width() / 2.0f), 2);
    for (int i = 0; i <= steps; ++i) {
        float db = 0.0f;
        effectResponseDb(d, 20.0f * std::pow(1000.0f, static_cast<float>(i) / static_cast<float>(steps)), db);
        p.draw->PathLineTo(ImVec2(p.min.x + p.width() * static_cast<float>(i) / static_cast<float>(steps), yOf(db)));
    }
    p.draw->PathStroke(ImGui::GetColorU32(ImGuiCol_PlotLines), 0, 2.0f * form::dpi());
    if (ImGui::IsItemHovered()) {
        const float t = std::clamp((ImGui::GetIO().MousePos.x - p.min.x) / p.width(), 0.0f, 1.0f);
        ImGui::SetTooltip("%.0f Hz", static_cast<double>(20.0f * std::pow(1000.0f, t)));
    }
}

// The bands of a parametric EQ on the curve just drawn
void bandDots(const EffectDef& d) {
    const ImVec2 min = ImGui::GetItemRectMin(), size = ImGui::GetItemRectSize();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    for (int i = 0; i < 4; ++i) {
        const float hz = d.values[i * 3];
        float db = 0.0f;
        effectResponseDb(d, hz, db);
        const ImVec2 at(min.x + size.x * std::clamp(std::log(hz / 20.0f) / std::log(1000.0f), 0.0f, 1.0f), min.y + size.y * static_cast<float>(0.5f - std::clamp(db, -24.0f, 24.0f) / 52.0f));
        const std::string number = std::to_string(i + 1);
        draw->AddCircleFilled(at, 3.5f * form::dpi(), ImGui::GetColorU32(ImGuiCol_PlotLines));
        draw->AddText(ImVec2(at.x + 3.0f * form::dpi(), at.y - ImGui::GetFontSize()), ImGui::GetColorU32(mkkit::gray(9)), number.c_str());
    }
}

// How loud it comes out (up) for how loud it goes in (right), -60 to 0 dB, with the soft knee of Compressor
void compressorPlot(const EffectDef& d, float gain) {
    const Plot p = plot("##comp", 72.0f);
    const float threshold = valueOf(d, "threshold"), slope = 1.0f - 1.0f / std::max(valueOf(d, "ratio"), 1.0f), makeup = valueOf(d, "makeup");
    const auto xOf = [&](float db) { return p.min.x + p.width() * (db + 60.0f) / 60.0f; };
    const auto yOf = [&](float db) { return p.max.y - p.height() * std::clamp((db + 60.0f) / 60.0f, 0.0f, 1.0f); };
    const ImU32 line = ImGui::GetColorU32(mkkit::gray(5));
    p.draw->AddLine(ImVec2(p.min.x, p.max.y), ImVec2(p.max.x, p.min.y), line);
    if (threshold > -60.0f) p.draw->AddLine(ImVec2(xOf(threshold), p.min.y), ImVec2(xOf(threshold), p.max.y), line);
    for (int i = 0; i <= 60; ++i) {
        const float in = static_cast<float>(i) - 60.0f, over = in - threshold;
        const float down = over <= -3.0f ? 0.0f : over < 3.0f ? slope * (over + 3.0f) * (over + 3.0f) / 12.0f : slope * over;
        p.draw->PathLineTo(ImVec2(xOf(in), yOf(in - down + makeup)));
    }
    p.draw->PathStroke(ImGui::GetColorU32(ImGuiCol_PlotLines), 0, 2.0f * form::dpi());
    if (gain < 0.98f) {
        const std::string now = mkkit::format("%.1f dB", static_cast<double>(toDb(std::max(gain, 1e-4f))));
        p.draw->AddText(ImVec2(p.min.x + 6.0f * form::dpi(), p.min.y + 4.0f * form::dpi()), ImGui::GetColorU32(mkkit::warning()), now.c_str());
    }
    ImGui::SetItemTooltip("%s", tr("Right: how loud it goes in. Up: how loud it comes out, -60 to 0 dB"));
}

} // namespace

// ---------------------------------------------------------------- One effect

// base: the same one of the preset, or null. bus: the bus it is on, empty in an event. gain: what a compressor turns down now
void App::drawEffect(EffectDef& d, const EffectDef* base, const std::string& bus, float gain) {
    if (base && base->kind != d.kind) base = nullptr;
    if (float db = 0.0f; effectResponseDb(d, 1000.0f, db)) {
        curvePlot(d);
        if (d.kind == EffectKind::Parametric) // a dot where each band sits
            bandDots(d);
    }
    if (d.kind == EffectKind::Compressor) compressorPlot(d, gain);
    if (d.kind == EffectKind::Convolution) {
        bool back = false;
        const float width = settingLabel(tr("Recording"), tr("An impulse response: the recording of a click in a hall, a tunnel, a car. Up to 10 s of it play"), base && base->ir.name != d.ir.name, back);
        if (back) d.ir = base->ir;
        ImGui::SetNextItemWidth(width);
        if (const std::string picked = clipCombo("##ir", d.ir.name.empty() ? tr("choose a file...") : d.ir.name.c_str()); !picked.empty()) d.ir = {picked, {}};
        if (!d.ir.name.empty()) {
            clipWave(d.ir.name, 36.0f);
            if (!wave(d.ir.name)) {
                form::label("");
                ImGui::TextColored(mkkit::warning(), "%s", tr("This file can't be read"));
            }
        }
    }
    if (d.kind == EffectKind::Compressor) {
        bool back = false;
        settingLabel(tr("Listens to"), tr("Another bus here (a sidechain) turns this one down by how loud that one is: smoother than ducking"), base && base->sidechain != d.sidechain, back);
        if (back) d.sidechain = base->sidechain;
        busCombo("##sidechain", d.sidechain, m_file, true);
        if (!bus.empty() && d.sidechain == bus) d.sidechain.clear();
    }
    const auto keys = effectKeys(d.kind);
    const float gap = ImGui::GetStyle().ItemSpacing.x;
    for (size_t i = 0; i < keys.size(); ++i) {
        const EffectKey& k = keys[i];
        const bool pair = i + 1 < keys.size() && pointed(k.name) == keys[i + 1].name; // a band and where it is
        const bool own = base && (base->values[i] != d.values[i] || (pair && base->values[i + 1] != d.values[i + 1]));
        bool back = false;
        const float width = settingLabel(effectKeyText(d.kind, k.name), keyAbout(d.kind, k.name), own, back);
        if (back) {
            d.values[i] = base->values[i];
            if (pair) d.values[i + 1] = base->values[i + 1];
        }
        ImGui::PushID(k.name);
        if (pair) ImGui::SetNextItemWidth((width - gap) * 0.5f);
        keySlider("##value", k, d.values[i]);
        if (pair) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth((width - gap) * 0.5f);
            keySlider("##hz", keys[i + 1], d.values[i + 1]);
            ++i;
        }
        ImGui::PopID();
    }
}

// ---------------------------------------------------------------- Lists: in the Event panel, and in the table of buses

// free: an id nobody has, from a wish. renamed: to is empty when the effect was removed. now: of the bus, for the compressors
void App::drawEffectList(std::vector<EffectDef>& effects, const std::vector<EffectDef>* base, size_t most, const std::string& bus, const std::vector<EffectInfo>* now,
                         const std::function<std::string(const std::string&)>& freeName, const std::function<void(const std::string&, const std::string&)>& renamed) {
    static constexpr const char* kPayload = "audio-effect-row";
    struct Dragged {
        ImGuiID list;
        size_t index;
    };
    const ImGuiID list = ImGui::GetID("effects");
    int removeAt = -1, moveFrom = -1, moveTo = -1;
    for (size_t i = 0; i < effects.size(); ++i) {
        EffectDef& d = effects[i];
        const auto at = base ? std::find_if(base->begin(), base->end(), [&](const EffectDef& o) { return o.id == d.id; }) : std::vector<EffectDef>::const_iterator{};
        const EffectDef* from = base && at != base->end() ? &*at : nullptr;
        ImGui::PushID(static_cast<int>(i));
        checkbox("##on", &d.on);
        ImGui::SetItemTooltip("%s", d.on ? tr("On. Off: the sound goes past it") : tr("Off: the sound goes past it. A snapshot can turn it on"));
        ImGui::SameLine();
        bool remove = false, back = false;
        ImGui::PushID(d.id.c_str());
        const bool own = from && kindText(&EventDef::effects, {d}) != kindText(&EventDef::effects, {*from});
        const bool shown = partHeader(effectText(d.kind), i >= most ? trf("%s: not heard, too many", d.id.c_str()) : d.id, own, m_effectOpen == d.id, remove, back, [&] {
            if (ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceAllowNullID)) {
                const Dragged dragged{list, i};
                ImGui::SetDragDropPayload(kPayload, &dragged, sizeof(dragged));
                ImGui::TextUnformatted(effectText(d.kind));
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget()) {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload(kPayload); p && static_cast<const Dragged*>(p->Data)->list == list) {
                    moveFrom = static_cast<int>(static_cast<const Dragged*>(p->Data)->index);
                    moveTo = static_cast<int>(i);
                }
                ImGui::EndDragDropTarget();
            }
        });
        if (remove) removeAt = static_cast<int>(i);
        if (back) d = *from;
        if (shown) {
            form::label(tr("Name"), tr("What curves and snapshots call it"));
            const std::string was = d.id;
            if (partName(d.id, [&](const std::string& n) { return freeName(n) == n; })) {
                renamed(was, d.id);
                m_effectOpen = d.id;
            }
            float gain = 1.0f;
            if (now)
                for (const EffectInfo& n : *now)
                    if (n.id == d.id) gain = n.gain;
            drawEffect(d, from, bus, gain);
        }
        ImGui::PopID();
        ImGui::PopID();
    }
    if (removeAt >= 0) {
        const std::string gone = effects[static_cast<size_t>(removeAt)].id;
        effects.erase(effects.begin() + removeAt);
        renamed(gone, {});
    } else if (moveFrom >= 0 && moveFrom != moveTo) {
        EffectDef d = effects[static_cast<size_t>(moveFrom)];
        effects.erase(effects.begin() + moveFrom);
        effects.insert(effects.begin() + moveTo, std::move(d));
    }
    const bool full = effects.size() >= most;
    ImGui::BeginDisabled(full);
    if (iconButton(kIconAdd, tr("Add effect"), false, full ? trf("At most %d", static_cast<int>(most)).c_str() : tr("Played from top to bottom. Drag them to change the order"))) ImGui::OpenPopup("addEffect");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("addEffect")) {
        EffectKind kind{};
        if (effectMenu(kind)) {
            EffectDef d = defaultEffect(kind);
            d.id = freeName(effectName(kind));
            m_effectOpen = d.id;
            effects.push_back(std::move(d));
        }
        ImGui::EndPopup();
    }
}

// can: whether a send to this bus is possible (it would come round otherwise)
void App::drawSendList(std::vector<SendDef>& sends, const std::vector<SendDef>* base, size_t most, const std::function<bool(const std::string&)>& can,
                       const std::function<void(const std::string&)>& removed) {
    int removeAt = -1;
    const float square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemSpacing.x;
    for (size_t i = 0; i < sends.size(); ++i) {
        SendDef& s = sends[i];
        const SendDef* from = base ? sendIn(*base, s.bus) : nullptr;
        ImGui::PushID(static_cast<int>(i));
        bool back = false;
        const std::string name = knownBus(m_file, s.bus) ? s.bus : trf("%s (missing)", s.bus.c_str());
        const float width = settingLabel(name.c_str(), !can(s.bus) ? tr("Not heard: it would come back round to itself") : i >= most ? tr("Not heard: too many sends") : tr("How much of it also goes to this bus"),
                                         from && from->amount != s.amount, back);
        if (back) s.amount = from->amount;
        ImGui::SetNextItemWidth(width - square - gap);
        gainSlider("##amount", s.amount);
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"))) removeAt = static_cast<int>(i);
        ImGui::PopID();
    }
    if (removeAt >= 0) {
        const std::string gone = sends[static_cast<size_t>(removeAt)].bus;
        sends.erase(sends.begin() + removeAt);
        removed(gone);
    }
    const bool full = sends.size() >= most;
    ImGui::BeginDisabled(full);
    if (iconButton(kIconAdd, tr("Add send"), false, full ? trf("At most %d", static_cast<int>(most)).c_str() : tr("A copy goes to another bus, such as one with a reverb that many sounds share"))) ImGui::OpenPopup("addSend");
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("addSend")) {
        std::string to;
        if (sendMenu(sends, can, to)) sends.push_back({to, 0.25f});
        ImGui::EndPopup();
    }
}

// The buses a send can go to, and new ones made for it. The bus is there when this is true
bool App::sendMenu(const std::vector<SendDef>& sends, const std::function<bool(const std::string&)>& can, std::string& to) {
    bool picked = false;
    for (const std::string& n : busNames(m_file)) {
        if (n == "master" || sendIn(sends, n) || !can(n)) continue;
        if (ImGui::Selectable(n.c_str())) to = n, picked = true;
    }
    ImGui::Separator();
    const auto fresh = [&](const char* text, const char* wish, EffectKind kind, std::initializer_list<std::pair<const char*, float>> values) {
        if (!ImGui::Selectable(text)) return;
        BusDef b;
        b.name = wish;
        for (int n = 2; knownBus(m_file, b.name); ++n) b.name = std::string(wish) + "_" + std::to_string(n);
        EffectDef d = defaultEffect(kind);
        d.id = effectName(kind);
        for (const auto& [key, v] : values) setValue(d, key, v);
        b.effects.push_back(std::move(d));
        to = b.name;
        picked = true;
        m_busOp = [this, b = std::move(b)] { m_file.buses.push_back(b); }; // the buses may be drawn right now
    };
    fresh(tr("New bus with a reverb"), "hall", EffectKind::Reverb, {{"wet", 1.0f}, {"dry", 0.0f}});
    fresh(tr("New bus with a recorded room"), "room", EffectKind::Convolution, {{"wet", 1.0f}, {"dry", 0.0f}});
    return picked;
}

// ---------------------------------------------------------------- The Event panel

void App::drawEventEffects(EventDef& e) {
    const bool ownEffects = m_base && differs(&EventDef::effects, e.effects, m_base->effects), ownSends = m_base && differs(&EventDef::sends, e.sends, m_base->sends);
    std::string summary;
    for (const EffectDef& d : e.effects) summary += (summary.empty() ? "" : ", ") + std::string(effectText(d.kind));
    for (const SendDef& s : e.sends) summary += (summary.empty() ? "" : ", ") + trf("send to %s", s.bus.c_str());
    {
        const OwnFont font(ownEffects || ownSends);
        if (!form::foldSection(tr("Effects and sends"), summary.empty() ? tr("none") : summary.c_str())) return;
    }
    const auto title = [&](const char* text, bool own, const auto kind) {
        if (kindTitle(text, own)) e.*kind = m_base->*kind;
        if (std::any_of(m_others.begin(), m_others.end(), [&](const EventDef* o) { return differs(kind, e.*kind, o->*kind); })) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", tr("(mixed)"));
            ImGui::SetItemTooltip("%s", trf("Shown as in %s. A change goes to each of them that has the same one.", e.name.c_str()).c_str());
        }
    };
    ImGui::PushID("eventEffects");
    title(tr("Effects"), ownEffects, &EventDef::effects);
    drawEffectList(e.effects, m_base ? &m_base->effects : nullptr, kMaxEventEffects, {}, nullptr, [&](const std::string& wish) { return freeId(e, wish); },
                   [&](const std::string& from, const std::string& to) { renameTarget(e, from, to); });
    if (std::any_of(e.effects.begin(), e.effects.end(), [](const EffectDef& d) { return d.kind == EffectKind::Convolution; })) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextColored(mkkit::warning(), "%s", tr("Every sound of this event calculates the room for itself. Send to one bus with it instead."));
        ImGui::PopTextWrapPos();
    }
    title(tr("Sends"), ownSends, &EventDef::sends);
    drawSendList(e.sends, m_base ? &m_base->sends : nullptr, kMaxEventSends, [](const std::string&) { return true; },
                 [&](const std::string& bus) { std::erase_if(e.curves, [&](const CurveDef& c) { return c.target == "send." + bus; }); });
    ImGui::PopID();
}

// How loud the event is in the world, for the HDR of its bus. Hidden while no bus asks for it
void App::drawEventLoudness(EventDef& e) {
    const std::string bus = hdrBus(m_file, e.bus);
    if (bus.empty() && e.loudness == 0.0f && !own(e, &EventDef::loudness)) return;
    setting(e, tr("Loudness"), bus.empty() ? tr("No bus above it has HDR, so this does nothing") : trf("How loud it is in the world. While something louder plays, HDR of %s turns this down.", bus.c_str()).c_str(),
            &EventDef::loudness);
    form::slider("##loudness", &e.loudness, -40.0f, 40.0f, "%+.0f dB");
    if (ImGui::IsItemEdited()) e.loudness = std::round(e.loudness);
    form::label("");
    const std::pair<const char*, float> steps[] = {{tr("step"), -20.0f}, {tr("talk"), -10.0f}, {tr("gun"), 0.0f}, {tr("explosion"), 20.0f}};
    bool first = true;
    for (const auto& [name, db] : steps) {
        if (!std::exchange(first, false)) form::sameLineIfFits(ImGui::CalcTextSize(name).x + ImGui::GetFrameHeight());
        const bool now = e.loudness == db;
        bool on = now;
        if (form::chip(name, &on) && !now) e.loudness = db;
        ImGui::SetItemTooltip("%+.0f dB", static_cast<double>(db));
    }
}

} // namespace mkaudio::tool
