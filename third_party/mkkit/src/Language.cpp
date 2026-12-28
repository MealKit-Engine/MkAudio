#include "mkkit/Language.h"

#include <mkcontract/User.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace mkkit {
namespace {

std::filesystem::file_time_type g_settingsTime{};
std::chrono::steady_clock::time_point g_nextCheck{};
bool g_seen = false;

std::filesystem::file_time_type settingsTime() {
    std::error_code ec;
    const std::string path = mkcontract::userPath(mkcontract::kEditorSettings);
    if (path.empty()) return {};
    const auto t = std::filesystem::last_write_time(std::filesystem::path(std::u8string(path.begin(), path.end())), ec);
    return ec ? std::filesystem::file_time_type{} : t;
}

void note() {
    g_settingsTime = settingsTime();
    g_seen = true;
}

} // namespace

void loadLanguage() {
    const std::string code = mkcontract::editorSetting("language");
    if (code.empty()) {
        setLanguage(matchLanguage(systemLanguages()));
    } else if (!setLanguage(code)) {
        reloadStrings(); // a pack installed since the start
        setLanguage(code);
    }
    note();
}

bool saveLanguage(const std::string& code) {
    if (!mkcontract::setEditorSetting("language", code)) return false;
    setLanguage(code);
    note();
    return true;
}

bool followLanguage() {
    const auto now = std::chrono::steady_clock::now();
    if (now < g_nextCheck) return false;
    g_nextCheck = now + std::chrono::seconds(1);
    if (!g_seen) {
        note();
        return false;
    }
    if (settingsTime() == g_settingsTime) return false;
    const std::string before = language();
    loadLanguage();
    return before != language();
}

std::vector<std::string> systemLanguages() {
    std::vector<std::string> out;
#if defined(_WIN32)
    ULONG count = 0, size = 0;
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, nullptr, &size)) return out;
    std::wstring names(size, L'\0'); // each ends with a zero, an empty one ends the list
    if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, names.data(), &size)) return out;
    std::string name;
    for (const wchar_t c : names) {
        if (c) name += static_cast<char>(c); // language names are ASCII
        else if (!name.empty()) out.push_back(std::move(name)), name.clear();
    }
#elif defined(__APPLE__)
    const CFArrayRef list = CFLocaleCopyPreferredLanguages();
    if (!list) return out;
    for (CFIndex i = 0; i < CFArrayGetCount(list); ++i) {
        char name[64];
        if (CFStringGetCString(static_cast<CFStringRef>(CFArrayGetValueAtIndex(list, i)), name, sizeof(name), kCFStringEncodingUTF8)) out.emplace_back(name);
    }
    CFRelease(list);
#else
    const auto variable = [](const char* name) {
        const char* value = std::getenv(name);
        return std::string(value ? value : "");
    };
    std::string locale = variable("LC_ALL");
    if (locale.empty()) locale = variable("LC_MESSAGES");
    if (locale.empty()) locale = variable("LANG");
    const auto add = [&](std::string name) { // "ko_KR.UTF-8", "sr_RS@latin"
        name.resize(std::min(name.find_first_of(".@"), name.size()));
        for (char& c : name)
            if (c == '_') c = '-';
        if (!name.empty()) out.push_back(std::move(name));
    };
    const std::string plain = locale.substr(0, locale.find('.'));
    if (plain.empty() || plain == "C" || plain == "POSIX") return out; // gettext's rule: LANGUAGE doesn't count then
    const std::string list = variable("LANGUAGE");
    for (std::size_t pos = 0; pos < list.size();) {
        const std::size_t end = std::min(list.find(':', pos), list.size());
        add(list.substr(pos, end - pos));
        pos = end + 1;
    }
    add(locale);
#endif
    return out;
}

} // namespace mkkit
