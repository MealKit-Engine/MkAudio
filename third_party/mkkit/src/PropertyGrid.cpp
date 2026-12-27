#include "mkkit/PropertyGrid.h"

#include "mkkit/ColorPicker.h"
#include "mkkit/Controls.h"
#include "mkkit/Form.h"
#include "mkkit/KitText.h"
#include "mkkit/Strings.h"
#include "mkkit/Style.h"

#include <imgui.h>
#include <imgui_internal.h> // ImGuiItemFlags_MixedValue

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mkkit {
namespace form = mktool::form;
namespace {

constexpr const char* kIconReset = "\xEF\x86\x9F"; // arrow_reset
constexpr const char* kMixed = "\xE2\x80\x94";     // what a number shows while the objects differ: a dash (no '%': the value isn't printed)

float numberOf(const std::string& text) { return std::strtof(text.c_str(), nullptr); }

std::array<float, 3> vectorOf(const std::string& text) {
    std::array<float, 3> v{};
    const char* p = text.c_str();
    for (float& c : v) {
        char* end = nullptr;
        c = std::strtof(p, &end);
        if (end == p) break;
        p = end;
    }
    return v;
}

// "#RRGGBB" or "#RRGGBBAA"; white for anything else
std::array<float, 4> colorOf(const std::string& text) {
    unsigned v[4] = {255, 255, 255, 255};
    if (text.size() == 7 || text.size() == 9) std::sscanf(text.c_str(), "#%2x%2x%2x%2x", &v[0], &v[1], &v[2], &v[3]);
    return {static_cast<float>(v[0]) / 255.0f, static_cast<float>(v[1]) / 255.0f, static_cast<float>(v[2]) / 255.0f, static_cast<float>(v[3]) / 255.0f};
}

std::string colorText(const std::array<float, 4>& c) {
    int v[4];
    for (std::size_t i = 0; i < 4; ++i) v[i] = static_cast<int>(std::lround(std::clamp(c[i], 0.0f, 1.0f) * 255.0f));
    return v[3] == 255 ? format("#%02X%02X%02X", v[0], v[1], v[2]) : format("#%02X%02X%02X%02X", v[0], v[1], v[2], v[3]);
}

bool same(const Property& p, const std::string& a, const std::string& b) {
    if (a == b) return true;
    switch (p.type) { // "1" and "1.0" are one value
    case PropertyType::Int:
    case PropertyType::UInt:
    case PropertyType::Float:
    case PropertyType::Seconds: return !a.empty() && !b.empty() && numberOf(a) == numberOf(b);
    case PropertyType::Vec3: return !a.empty() && !b.empty() && vectorOf(a) == vectorOf(b);
    case PropertyType::Color: return !a.empty() && !b.empty() && colorOf(a) == colorOf(b);
    default: return false;
    }
}

float dragSpeed(const Property& p, float value) { return p.speed > 0.0f ? p.speed : std::max(0.01f, std::fabs(value) * 0.01f); }

} // namespace

std::string propertyNumber(float v) {
    if (v == 0.0f) v = 0.0f; // -0 becomes 0
    char text[32];
    const std::to_chars_result r = std::to_chars(text, text + sizeof text, v);
    return std::string(text, r.ptr);
}

bool propertyMixed(const Property& p) {
    return std::any_of(p.values.begin(), p.values.end(), [&](const std::string& v) { return !same(p, v, p.values.front()); });
}

bool propertyStandard(const Property& p) {
    return !p.standard || std::all_of(p.values.begin(), p.values.end(), [&](const std::string& v) { return same(p, v, *p.standard); });
}

bool propertyRow(Property& p, bool iconFont) {
    if (p.values.empty()) return false;
    const bool mixed = propertyMixed(p);
    const std::string& last = p.values.back();
    const char* mixedText = kitText(trn("Different values"));
    bool changed = false;
    const auto all = [&](const std::string& value) {
        for (std::string& v : p.values)
            if (v != value) v = value, changed = true;
    };
    ImGui::PushID(p.key.c_str());
    const bool reset = !propertyStandard(p) && p.type != PropertyType::ReadOnly;
    const float full = form::label(p.label.empty() ? p.key.c_str() : p.label.c_str(), p.tooltip.empty() ? nullptr : p.tooltip.c_str());
    // The button's place is kept free where a value could be reset, so the fields don't jump when it comes
    const float button = p.standard && p.type != PropertyType::ReadOnly ? ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x : 0.0f;
    const float width = std::max(full - button - p.trailing, ImGui::GetFrameHeight());
    ImGui::SetNextItemWidth(width);
    switch (p.type) {
    case PropertyType::ReadOnly: ImGui::TextDisabled("%s", mixed ? mixedText : last.c_str()); break;
    case PropertyType::Bool: {
        bool on = last == "true" && !mixed;
        ImGui::PushItemFlag(ImGuiItemFlags_MixedValue, mixed);
        if (checkbox("##v", &on)) all(on ? "true" : "false");
        ImGui::PopItemFlag();
        if (mixed) ImGui::SetItemTooltip("%s", mixedText);
        break;
    }
    case PropertyType::Int:
    case PropertyType::UInt: {
        int v = static_cast<int>(std::strtol(last.c_str(), nullptr, 10));
        if (ImGui::DragInt("##v", &v, 0.1f, p.type == PropertyType::UInt ? 0 : INT_MIN, INT_MAX, mixed ? kMixed : "%d", p.type == PropertyType::UInt ? ImGuiSliderFlags_AlwaysClamp : 0)) all(std::to_string(v));
        break;
    }
    case PropertyType::Float:
    case PropertyType::Seconds: {
        const bool seconds = p.type == PropertyType::Seconds;
        float v = numberOf(last);
        if (ImGui::DragFloat("##v", &v, dragSpeed(p, v), 0.0f, 0.0f, mixed ? kMixed : seconds ? "%.3f s" : "%.3f")) all(propertyNumber(seconds ? std::max(v, 0.0f) : v));
        break;
    }
    case PropertyType::Vec3: {
        // One field per component: only the one that is touched changes, in every object
        const std::array<float, 3> now = vectorOf(last);
        const float gap = ImGui::GetStyle().ItemInnerSpacing.x, each = std::max((width - gap * 2.0f) / 3.0f, 1.0f);
        ImGui::BeginGroup();
        for (std::size_t c = 0; c < 3; ++c) {
            ImGui::PushID(static_cast<int>(c));
            if (c) ImGui::SameLine(0.0f, gap);
            ImGui::SetNextItemWidth(each);
            const bool differs = std::any_of(p.values.begin(), p.values.end(), [&](const std::string& t) { return vectorOf(t)[c] != now[c]; });
            float v = now[c];
            if (ImGui::DragFloat("##c", &v, p.speed > 0.0f ? p.speed : 0.05f, 0.0f, 0.0f, differs ? kMixed : "%.3f"))
                for (std::string& text : p.values) {
                    std::array<float, 3> next = vectorOf(text);
                    if (next[c] == v) continue;
                    next[c] = v;
                    text = propertyNumber(next[0]) + " " + propertyNumber(next[1]) + " " + propertyNumber(next[2]);
                    changed = true;
                }
            ImGui::PopID();
        }
        ImGui::EndGroup();
        break;
    }
    case PropertyType::Color: {
        std::array<float, 4> c = colorOf(last);
        if (mixed) { // the swatch opens the picker with the last object's color
            if (ImGui::Button(mixedText, ImVec2(std::max(width - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x, 1.0f), 0.0f))) all(last);
            ImGui::SetItemTooltip("%s", kitText(trn("Gives all of them the color of the last one")));
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::SetNextItemWidth(ImGui::GetFrameHeight());
            ImGui::ColorButton("##swatch", ImVec4(c[0], c[1], c[2], c[3]), ImGuiColorEditFlags_AlphaPreviewHalf);
        } else if (mktool::color::edit("##v", c.data(), ImGuiColorEditFlags_AlphaPreviewHalf, false, kitText(trn("Outside the RGB range: shown with less chroma")))) all(colorText(c));
        break;
    }
    case PropertyType::Enum:
        if (ImGui::BeginCombo("##v", mixed ? mixedText : last.c_str())) {
            std::string pick;
            for (const std::string& name : p.choices)
                if (ImGui::Selectable(name.c_str(), !mixed && name == last)) pick = name;
            ImGui::EndCombo();
            if (!pick.empty()) all(pick);
        }
        break;
    case PropertyType::Text: {
        char text[512];
        std::snprintf(text, sizeof text, "%s", mixed ? "" : last.c_str());
        if (ImGui::InputTextWithHint("##v", mixed ? mixedText : "", text, sizeof text)) all(text);
        break;
    }
    }
    if (reset) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        const char* name = kitText(trn("Back to the default"));
        const char* detail = p.standard->empty() ? nullptr : p.standard->c_str();
        if (iconFont) {
            if (iconButton(kIconReset, name, {.detail = detail})) all(*p.standard);
        } else { // the name wouldn't fit behind the row
            if (ImGui::Button("<##reset", ImVec2(ImGui::GetFrameHeight(), 0.0f))) all(*p.standard);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) nameTooltip(name, detail);
        }
    } else if (button > 0.0f && p.trailing > 0.0f) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::Dummy(ImVec2(ImGui::GetFrameHeight(), ImGui::GetFrameHeight()));
    }
    ImGui::PopID();
    return changed;
}

} // namespace mkkit
