#include "mkcontract/Files.h"

#include "mkcontract/Text.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <iterator>
#include <random>
#include <system_error>

namespace mkcontract {
namespace fs = std::filesystem;

fs::path pathOf(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }

std::string utf8Of(const fs::path& path) {
    const std::u8string s = path.u8string();
    return std::string(s.begin(), s.end());
}

std::string joinPath(const std::string& directory, const std::string& name) { return utf8Of(pathOf(directory) / pathOf(name)); }

bool pathExists(const std::string& path) {
    std::error_code ec;
    return !path.empty() && fs::exists(pathOf(path), ec);
}

bool readFile(const std::string& path, std::string& out) {
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool writeFile(const std::string& path, std::string_view text) {
    std::error_code ec;
    const fs::path p = pathOf(path);
    if (p.has_parent_path()) fs::create_directories(p.parent_path(), ec);
    const auto writeTo = [&](const fs::path& to, bool& opened) {
        std::ofstream out(to, std::ios::binary | std::ios::trunc);
        opened = static_cast<bool>(out);
        if (!opened) return false;
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close(); // a full disk may only show here
        return !out.fail();
    };
    bool opened = false;
    const fs::file_status status = fs::status(p, ec);
    const bool exists = fs::exists(status);
    if (exists && !fs::is_regular_file(status)) return writeTo(p, opened);
    if (exists && (status.permissions() & fs::perms::owner_write) == fs::perms::none) return false; // read-only stays read-only
    fs::path target = p;
    if (exists && fs::is_symlink(p, ec)) { // the link stays, the file it names is replaced
        target = fs::canonical(p, ec);
        if (ec) return false;
    }
    // Written beside the file and moved over it, so a failed write (full disk, crash) leaves the old file as it was
    static std::atomic<unsigned> counter{0};
    static const unsigned run = std::random_device{}();
    fs::path temp = target;
    temp += "." + std::to_string(run) + "-" + std::to_string(++counter) + ".tmp";
    if (!writeTo(temp, opened)) {
        if (opened) {
            fs::remove(temp, ec);
            return false;
        }
        return writeTo(target, opened); // no new file allowed in this folder: the file itself may still be writable
    }
    if (exists) fs::permissions(temp, status.permissions(), ec);
    fs::rename(temp, target, ec);
    if (!ec) return true;
    std::error_code ignored;
    fs::remove(temp, ignored);
    return false;
}

std::vector<std::string> readList(const std::string& path) {
    std::string text;
    if (!readFile(path, text)) return {};
    return splitLines(text);
}

bool writeList(const std::string& path, const std::vector<std::string>& list) {
    std::string text;
    for (const std::string& line : list) text += line + "\n";
    return writeFile(path, text);
}

std::string readKey(const std::string& path, std::string_view key) {
    std::string k, v;
    for (const std::string& line : readList(path))
        if (splitKeyValue(line, k, v) && k == key) return v;
    return {};
}

std::vector<std::string> readKeys(const std::string& path, std::string_view key) {
    std::vector<std::string> out;
    std::string k, v;
    for (const std::string& line : readList(path))
        if (splitKeyValue(line, k, v) && k == key && !v.empty()) out.push_back(v);
    return out;
}

bool writeKey(const std::string& path, std::string_view key, const std::string& value) {
    std::string text, k, v;
    bool done = false;
    for (const std::string& line : readList(path)) {
        if (!done && splitKeyValue(line, k, v) && k == key) {
            done = true;
            if (!value.empty()) text += std::string(key) + " " + value + "\n";
            continue;
        }
        text += line + "\n";
    }
    if (!done && !value.empty()) text += std::string(key) + " " + value + "\n";
    return writeFile(path, text);
}

std::string normalizeDirectory(const std::string& directory) {
    if (directory.empty()) return {};
    std::error_code ec;
    fs::path p = fs::weakly_canonical(pathOf(directory), ec);
    if (ec) p = pathOf(directory);
    std::string s = utf8Of(p.make_preferred());
    while (s.size() > 3 && (s.back() == '\\' || s.back() == '/')) s.pop_back();
    return s;
}

bool sameDirectory(const std::string& a, const std::string& b) {
    const std::string x = normalizeDirectory(a), y = normalizeDirectory(b);
#if defined(_WIN32)
    return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](char p, char q) {
               return std::tolower(static_cast<unsigned char>(p)) == std::tolower(static_cast<unsigned char>(q));
           });
#else
    return x == y;
#endif
}

bool containsDirectory(const std::vector<std::string>& list, const std::string& directory) {
    return std::any_of(list.begin(), list.end(), [&](const std::string& d) { return sameDirectory(d, directory); });
}

void eraseDirectory(std::vector<std::string>& list, const std::string& directory) {
    list.erase(std::remove_if(list.begin(), list.end(), [&](const std::string& d) { return sameDirectory(d, directory); }),
               list.end());
}

} // namespace mkcontract
