#pragma once

// Words, numbers and lists of the event file, shared by Events.cpp (plain keys) and EventItems.cpp (parts of an event)
#include "mkaudio/EventParts.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

inline std::string number(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%g", static_cast<double>(v));
    return buf;
}

// The shortest text that reads back as the same value (keys of format 3: times on a timeline need it)
inline std::string exactNumber(float v) {
    char buf[32];
    for (int digits = 6; digits <= 9; ++digits) {
        std::snprintf(buf, sizeof(buf), "%.*g", digits, static_cast<double>(v));
        if (std::strtof(buf, nullptr) == v) break;
    }
    return buf;
}

inline bool parseFloat(const std::string& text, float& out) {
    char* end = nullptr;
    const float v = std::strtof(text.c_str(), &end);
    if (text.empty() || !end || *end) return false;
    out = v;
    return true;
}

// The same without inf and nan
inline bool parseFinite(const std::string& text, float& out) {
    float v = 0.0f;
    if (!parseFloat(text, v) || !std::isfinite(v)) return false;
    out = v;
    return true;
}

inline bool parseUInt(const std::string& text, uint32_t& out) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(text.c_str(), &end, 10);
    if (text.empty() || !end || *end || text[0] == '-') return false;
    out = static_cast<uint32_t>(v);
    return true;
}

inline bool parseBool(const std::string& text, bool& out) {
    if (text == "true" || text == "1") out = true;
    else if (text == "false" || text == "0") out = false;
    else return false;
    return true;
}

inline std::vector<std::string> splitWords(std::string_view text) {
    constexpr const char* kSpaces = " \t\n\v\f\r";
    std::vector<std::string> out;
    for (size_t at = text.find_first_not_of(kSpaces); at != std::string_view::npos;) {
        const size_t end = text.find_first_of(kSpaces, at);
        out.emplace_back(text.substr(at, end - at));
        at = text.find_first_not_of(kSpaces, end);
    }
    return out;
}

inline std::vector<ClipRef> splitClips(std::string_view text) {
    std::vector<ClipRef> out;
    for (std::string& name : splitWords(text)) out.push_back({std::move(name), {}});
    return out;
}

inline std::string clipNames(const std::vector<ClipRef>& clips) {
    std::string out;
    for (const ClipRef& c : clips) out += (out.empty() ? "" : " ") + c.name;
    return out;
}

inline bool parseWeights(const std::string& text, std::vector<float>& out) {
    std::vector<float> weights;
    for (const std::string& word : splitWords(text)) {
        weights.push_back(0.0f);
        if (!parseFloat(word, weights.back()) || !(weights.back() >= 0.0f)) return false;
    }
    out = std::move(weights);
    return true;
}

// Weights that are all 1 are the same as none
inline bool evenWeights(const std::vector<float>& weights) {
    for (const float w : weights)
        if (w != 1.0f) return false;
    return true;
}

bool parseContainer(std::string_view text, Container& out);

} // namespace mkaudio
