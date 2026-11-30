#include "mkkit/Strings.h"

#include <cstdarg>
#include <cstdio>

namespace mkkit {
namespace {

bool g_korean = true;

} // namespace

void setLanguage(const std::string& code) { g_korean = code != "en"; }

const char* language() { return g_korean ? "ko" : "en"; }

std::string format(const char* format, ...) {
    char buffer[2048];
    va_list args;
    va_start(args, format);
    std::vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    return buffer;
}

Strings::Strings(const Translation* korean, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) m_korean.emplace(korean[i].en, korean[i].ko); // the first line of a text wins
}

const char* Strings::tr(const char* english) const {
    if (!g_korean) return english;
    const auto it = m_korean.find(english);
    return it == m_korean.end() ? english : it->second;
}

bool Strings::has(const char* english) const { return m_korean.count(english) != 0; }

} // namespace mkkit
