#pragma once

// Design tokens of the suite (engine docs/TOOL_DESIGN.md section 3.1): a blue-gray neutral scale in two text levels, one accent,
// state colors, shape and the type ramp. Plain constants (0xRRGGBB), no Dear ImGui.
//
// Colors are chosen in OKLCH (L lightness 0..1, C chroma, h hue in degrees) and baked to sRGB hex; the OKLCH value stands in the
// comment of each token. To change one, change its OKLCH and convert, never nudge the hex by eye.
namespace mkkit::tokens {

// Neutral scale by job (1 = darkest). One hue (260), chroma rising from 0.008 to 0.018, lightness in even steps.
//  1 background base (gutter, title bar)   2 layer 1 (panels)        3 layer 2 (popups)
//  4 controls at rest, hover of clear rows 5 selected, hovered field 6 hovered button, borders
//  7 pressed, strong border                8 disabled text           9 outline of unchecked boxes, slider grab
// 10 placeholder                          11 secondary text         12 text
//                                  L      C      h
//  1  0.250 0.008 260   2  0.300 0.010 260   3  0.325 0.011 260   4  0.345 0.012 260
//  5  0.375 0.013 260   6  0.410 0.014 260   7  0.450 0.015 260   8  0.530 0.016 260
//  9  0.620 0.017 260  10  0.640 0.017 260  11  0.700 0.018 260  12  0.840 0.016 260
inline constexpr unsigned kGray[13] = {0,        0x1F2226, 0x2B2E33, 0x31343A, 0x363940, 0x3D4148, 0x464B52,
                                       0x50565E, 0x666C75, 0x808791, 0x868D97, 0x989FAA, 0xC5CBD5};

// Strong text: active tab, selected row, panel title. Everything else is gray 12
inline constexpr unsigned kTextStrong = 0xEFF2F6; // oklch(0.96 0.006 255)

inline constexpr unsigned kAccent = 0x3B63FB;      // oklch(0.567 0.230 267): selection, check marks, active tab underline, the one primary button
inline constexpr unsigned kAccentHover = 0x507AFD; // oklch(0.620 0.200 267)
inline constexpr unsigned kAccentDown = 0x2D4FDE;  // oklch(0.500 0.220 267)
inline constexpr unsigned kFocus = 0x5D89FE;       // oklch(0.657 0.180 266): keyboard focus, hovered splitters
inline constexpr unsigned kWarning = 0xF39523;     // oklch(0.750 0.160 64): needs an action
inline constexpr unsigned kDanger = 0xFE6555;      // oklch(0.700 0.190 29): error, missing
inline constexpr unsigned kGood = 0x2EB675;        // oklch(0.690 0.150 157): done

// ---------------------------------------------------------------- Themes
// The constants above are the dark theme, the suite's default. The others give the same steps the same jobs, so code that picks a step by its
// job (Style.h gray(), accent() ...) is right in all of them. Never use a constant above for something drawn on a panel: it stays dark
struct Colors {
    unsigned gray[13];
    unsigned textStrong, onAccent, accent, accentHover, accentDown, focus, warning, danger, good; // onAccent: text and marks on the accent
    bool light, outlines; // outlines: panels, fields and buttons have an edge (high contrast)
};
inline constexpr Colors kDark = {
    .gray = {kGray[0], kGray[1], kGray[2], kGray[3], kGray[4], kGray[5], kGray[6], kGray[7], kGray[8], kGray[9], kGray[10], kGray[11], kGray[12]},
    .textStrong = kTextStrong,
    .onAccent = 0xFFFFFF,
    .accent = kAccent,
    .accentHover = kAccentHover,
    .accentDown = kAccentDown,
    .focus = kFocus,
    .warning = kWarning,
    .danger = kDanger,
    .good = kGood,
    .light = false,
    .outlines = false,
};
// Light: panels nearly white on a gray base; the steps from 4 on get darker
// Neutral (hue 260) L C: 0.895 0.006, 0.970 0.003, 0.985 0.002, 0.925 0.005, 0.885 0.007, 0.840 0.009, 0.790 0.010, 0.680 0.012, 0.580 0.014, 0.560 0.015, 0.480 0.016, 0.330 0.016
// Then textStrong 0.200 0.010 260; accent 0.567 0.230 267; accentHover 0.520 0.220 267; accentDown 0.460 0.210 267; focus 0.550 0.200 266; warning 0.530 0.125 64; danger 0.540 0.200 29; good 0.500 0.120 157
inline constexpr Colors kLight = {
    .gray = {0, 0xDADCE0, 0xF4F5F7, 0xF9FAFB, 0xE4E6EA, 0xD6D9DE, 0xC7CBD0, 0xB7BBC1, 0x9499A0, 0x767B83, 0x6F757E, 0x585E67, 0x31363E},
    .textStrong = 0x13161B,
    .onAccent = 0xFFFFFF,
    .accent = 0x3B63FB,
    .accentHover = 0x3156E5,
    .accentDown = 0x2544CA,
    .focus = 0x3A64E4,
    .warning = 0x9C5900,
    .danger = 0xC9241B,
    .good = 0x007746,
    .light = true,
    .outlines = false,
};
// High contrast: black panels with edges, white text (7:1 and more), a yellow focus
// Neutral (hue 260) L C: 0.000 0.000, 0.160 0.004, 0.200 0.005, 0.260 0.006, 0.340 0.010, 0.560 0.010, 0.640 0.010, 0.720 0.010, 0.860 0.008, 0.860 0.008, 0.900 0.006, 1.000 0.000
// Then textStrong 1.000 0.000 0; accent 0.720 0.160 260; accentHover 0.780 0.130 260; accentDown 0.660 0.180 260; focus 0.880 0.170 95; warning 0.830 0.160 75; danger 0.760 0.160 25; good 0.830 0.180 150
inline constexpr Colors kContrast = {
    .gray = {0, 0x000000, 0x0C0D0F, 0x151618, 0x222427, 0x35383D, 0x71757A, 0x898C92, 0xA1A5AB, 0xCED1D6, 0xCED1D6, 0xDCDEE2, 0xFFFFFF},
    .textStrong = 0xFFFFFF,
    .onAccent = 0x000000,
    .accent = 0x67A3FF,
    .accentHover = 0x86B8FF,
    .accentDown = 0x4B8EFE,
    .focus = 0xFBD530,
    .warning = 0xFFB635,
    .danger = 0xFF847C,
    .good = 0x5FE786,
    .light = false,
    .outlines = true,
};

// Shape: nearly square fields and cards; the pill is only for a few round buttons (the editor's play button)
inline constexpr float kFieldRounding = 4.0f;
inline constexpr float kCardRounding = 3.0f;
inline constexpr float kPillRounding = 100.0f; // ImGui clamps to half the height

// Type ramp, before DPI scale
inline constexpr float kCaption = 13.0f;
inline constexpr float kBody = 16.0f;
inline constexpr float kBodyLarge = 18.0f;
inline constexpr float kSubtitle = 22.0f;
inline constexpr float kTitle = 28.0f;

} // namespace mkkit::tokens
