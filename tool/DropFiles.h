#pragma once

// Files from outside taken into assets/, without any drawing. Nothing that is there is ever written over.
#include "Convert.h"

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
    return ext == ".wav" || ext == ".ogg" || needsWav(p);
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
// spaces, so a copy has _ there. The same bytes are not copied twice; another file of the same name gets a number.
// An MP3 or FLAC becomes a WAV (Convert.h): beside it when it is inside of assets/, else in assets/sounds
inline Imported importFile(const std::filesystem::path& file, const std::filesystem::path& assets) {
    namespace fs = std::filesystem;
    const auto text = [](const fs::path& p) {
        const std::u8string s = p.generic_u8string();
        return std::string(s.begin(), s.end());
    };
    const auto split = [](const std::string& s) { return s.find_first_of(" \t\n\v\f\r") != std::string::npos; };
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return {};
    const bool convert = needsWav(file);
    std::string folder = "sounds";
    if (const std::string inside = text(fs::relative(file, assets, ec)); !ec && !inside.empty() && inside.rfind("..", 0) != 0 && !fs::path(inside).is_absolute() && !split(inside)) {
        if (!convert) return {inside, false};
        folder = text(fs::path(std::u8string(inside.begin(), inside.end())).parent_path());
    }
    std::string stem = text(file.stem()), ext = convert ? std::string(".wav") : text(file.extension());
    for (char& c : stem)
        if (split(std::string(1, c)) || c == '#') c = '_';
    const fs::path dir = assets / fs::path(std::u8string(folder.begin(), folder.end()));
    std::error_code made;
    fs::create_directories(dir, made);
    // The WAV is written beside where it goes first, so that it can be compared and copied like any other file
    fs::path from = file;
    struct Gone {
        fs::path path;
        ~Gone() {
            std::error_code e;
            if (!path.empty()) fs::remove(path, e);
        }
    } temporary;
    if (convert) {
        std::vector<uint8_t> wav;
        if (!convertToWav(file, wav)) return {};
        from = temporary.path = dir / ".converting.tmp";
        std::ofstream out(from, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
        out.close();
        if (!out) return {};
    }
    for (int n = 1; n < 10000; ++n) {
        const std::string name = stem + (n > 1 ? "_" + std::to_string(n) : std::string()) + ext;
        const fs::path to = dir / fs::path(std::u8string(name.begin(), name.end()));
        const std::string named = folder.empty() ? name : folder + "/" + name;
        std::error_code e;
        if (fs::exists(fs::symlink_status(to, e))) {
            if (sameBytes(from, to)) return {named, false};
            continue;
        }
        if (fs::copy_file(from, to, fs::copy_options::none, e)) return {named, true}; // fails if one came there meanwhile
        if (e == std::errc::file_exists) continue;
        std::error_code gone;
        fs::remove(to, gone); // half of it, on a full disk: it wasn't there a moment ago
        return {};
    }
    return {};
}

} // namespace mkaudio::tool
