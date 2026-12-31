#include "mkkit/Appearance.h"

#include <mkcontract/User.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace mkkit {
namespace {

Appearance g_look;
bool g_systemLight = false;

float clampScale(float v) { return std::isfinite(v) && v > 0.0f ? std::clamp(v, 0.75f, 2.0f) : 1.0f; }

void apply() {
    using Pick = Appearance::Pick;
    setTheme(g_look.theme == Pick::Contrast                                                ? Theme::Contrast
             : g_look.theme == Pick::Light || (g_look.theme == Pick::System && g_systemLight) ? Theme::Light
                                                                                             : Theme::Dark);
    if (ImGui::GetCurrentContext()) setTextScale(g_look.textScale);
}

std::string number(float v) {
    char text[16];
    std::snprintf(text, sizeof(text), "%g", static_cast<double>(std::round(v * 100.0f) / 100.0f));
    return text;
}

} // namespace

const char* themeCode(Appearance::Pick pick) {
    switch (pick) {
    case Appearance::Pick::Light: return "light";
    case Appearance::Pick::Contrast: return "contrast";
    case Appearance::Pick::System: return "system";
    default: return "dark";
    }
}

bool themeFromCode(const std::string& code, Appearance::Pick& pick) {
    for (const Appearance::Pick p : {Appearance::Pick::Dark, Appearance::Pick::Light, Appearance::Pick::Contrast, Appearance::Pick::System})
        if (code == themeCode(p)) return pick = p, true;
    return false;
}

const Appearance& appearance() { return g_look; }

void setAppearance(const Appearance& look) {
    g_look = look;
    g_look.scale = clampScale(look.scale);
    g_look.textScale = clampScale(look.textScale);
    apply();
}

Appearance readAppearance() {
    using mkcontract::editorSetting;
    Appearance look;
    themeFromCode(editorSetting("theme"), look.theme);
    if (const std::string v = editorSetting("interfaceScale"); !v.empty()) look.scale = clampScale(static_cast<float>(std::atof(v.c_str())) / 100.0f);
    if (const std::string v = editorSetting("uiScale"); !v.empty()) look.textScale = clampScale(static_cast<float>(std::atof(v.c_str())));
    look.wayland = editorSetting("wayland") == "on";
    return look;
}

void loadAppearance() { setAppearance(readAppearance()); }

bool saveAppearance(const Appearance& look) {
    const Appearance before = readAppearance();
    setAppearance(look);
    bool ok = true;
    if (g_look.theme != before.theme) ok &= mkcontract::setEditorSetting("theme", themeCode(g_look.theme));
    if (g_look.scale != before.scale) ok &= mkcontract::setEditorSetting("interfaceScale", number(g_look.scale * 100.0f));
    if (g_look.textScale != before.textScale) ok &= mkcontract::setEditorSetting("uiScale", number(g_look.textScale));
    if (g_look.wayland != before.wayland) ok &= mkcontract::setEditorSetting("wayland", g_look.wayland ? "on" : "off");
    return ok;
}

bool followAppearance() {
    static std::chrono::steady_clock::time_point next{};
    static Appearance seen; // what the file said last: a look set in code stays until the file changes
    static bool first = true;
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return false;
    next = now + std::chrono::seconds(1);
    const Appearance file = readAppearance(); // four small reads a second
    const bool changed = !first && !(file == seen) && !(file == g_look);
    first = false;
    seen = file;
    if (changed) setAppearance(file);
    return changed;
}

void setSystemLight(bool light) {
    g_systemLight = light;
    apply();
}

} // namespace mkkit
