#include "mkkit/Language.h"

#include <mkcontract/User.h>

#include <chrono>
#include <filesystem>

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
    setLanguage(code.empty() ? "ko" : code);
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

} // namespace mkkit
