#pragma once

// Files from outside taken into assets/, without any drawing. Nothing that is there is ever written over.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

namespace mkaudio::tool {

inline bool isClipFile(const std::filesystem::path& p) {
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    return ext == ".wav" || ext == ".ogg";
}

inline bool sameBytes(const std::filesystem::path& a, const std::filesystem::path& b) {
    std::error_code ea, eb;
    const auto sa = std::filesystem::file_size(a, ea), sb = std::filesystem::file_size(b, eb);
    if (ea || eb || sa != sb) return false;
    std::ifstream fa(a, std::ios::binary), fb(b, std::ios::binary);
    std::vector<char> ba(1 << 16), bb(1 << 16);
    while (fa && fb) {
        fa.read(ba.data(), static_cast<std::streamsize>(ba.size()));
        fb.read(bb.data(), static_cast<std::streamsize>(bb.size()));
        if (fa.gcount() != fb.gcount() || !std::equal(ba.begin(), ba.begin() + fa.gcount(), bb.begin())) return false;
    }
    return fa.eof() && fb.eof();
}

struct Imported {
    std::string name;    // relative to assets/, empty: it failed
    bool copied = false; // else it was there already
};

// A file as an event names it: one inside of assets/ stays where it is, another is copied to assets/sounds. The lines of the file split names at
// spaces, so a copy has _ there. The same bytes are not copied twice; another file of the same name gets a number
inline Imported importFile(const std::filesystem::path& file, const std::filesystem::path& assets) {
    namespace fs = std::filesystem;
    const auto text = [](const fs::path& p) {
        const std::u8string s = p.generic_u8string();
        return std::string(s.begin(), s.end());
    };
    const auto split = [](const std::string& s) { return s.find_first_of(" \t\n\v\f\r") != std::string::npos; };
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return {};
    if (const std::string inside = text(fs::relative(file, assets, ec)); !ec && !inside.empty() && inside.rfind("..", 0) != 0 && !fs::path(inside).is_absolute() && !split(inside))
        return {inside, false};
    std::string stem = text(file.stem()), ext = text(file.extension());
    for (char& c : stem)
        if (split(std::string(1, c)) || c == '#') c = '_';
    std::error_code made;
    fs::create_directories(assets / "sounds", made);
    for (int n = 1; n < 10000; ++n) {
        const std::string name = stem + (n > 1 ? "_" + std::to_string(n) : std::string()) + ext;
        const fs::path to = assets / "sounds" / fs::path(std::u8string(name.begin(), name.end()));
        std::error_code e;
        if (fs::exists(fs::symlink_status(to, e))) {
            if (sameBytes(file, to)) return {"sounds/" + name, false};
            continue;
        }
        if (fs::copy_file(file, to, fs::copy_options::none, e)) return {"sounds/" + name, true}; // fails if one came there meanwhile
        if (e == std::errc::file_exists) continue;
        std::error_code gone;
        fs::remove(to, gone); // half of it, on a full disk: it wasn't there a moment ago
        return {};
    }
    return {};
}

} // namespace mkaudio::tool
