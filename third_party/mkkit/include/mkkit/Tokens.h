#pragma once

// Design tokens of the suite (engine docs/TOOL_DESIGN.md section 3.1): Adobe Spectrum 2 dark gray-25..gray-900, blue accent,
// state colors, shape and the type ramp. Plain constants (0xRRGGBB), no Dear ImGui.
namespace mkkit::tokens {

// Neutral scale by job (1 = darkest)
//  1 background base (gutter, title bar)   2 layer 1 (panels)        3 layer 2 (popups)
//  4 controls at rest, hover of clear rows 5 selected, hovered field 6 hovered button, borders
//  7 pressed, strong border                8 disabled text           9 outline of unchecked boxes, slider grab
// 10 placeholder                          11 secondary text         12 text
inline constexpr unsigned kGray[13] = {0,        0x111111, 0x1B1B1B, 0x222222, 0x2C2C2C, 0x323232, 0x393939,
                                       0x444444, 0x6D6D6D, 0x8A8A8A, 0x909090, 0xAFAFAF, 0xEBEBEB};

inline constexpr unsigned kAccent = 0x3B63FB;      // selection, check marks, active grabs, the one primary button
inline constexpr unsigned kAccentHover = 0x4B75FF;
inline constexpr unsigned kAccentDown = 0x274DEA;
inline constexpr unsigned kFocus = 0x5D89FF;       // keyboard focus, hovered splitters
inline constexpr unsigned kWarning = 0xF29423;     // needs an action
inline constexpr unsigned kDanger = 0xFF6250;      // error, missing
inline constexpr unsigned kGood = 0x2DB574;        // done

// Shape: rounded fields and cards, buttons as pills
inline constexpr float kFieldRounding = 8.0f;
inline constexpr float kCardRounding = 10.0f;
inline constexpr float kPillRounding = 100.0f; // ImGui clamps to half the height

// Type ramp, before DPI scale
inline constexpr float kCaption = 13.0f;
inline constexpr float kBody = 16.0f;
inline constexpr float kBodyLarge = 18.0f;
inline constexpr float kSubtitle = 22.0f;
inline constexpr float kTitle = 28.0f;

} // namespace mkkit::tokens
