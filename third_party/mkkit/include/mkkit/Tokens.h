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
