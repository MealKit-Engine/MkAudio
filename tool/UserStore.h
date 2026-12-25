#pragma once

// What the tool keeps for a project in the user's folder and not in the project: which folders of the list are closed, the soundboards.
// One text file for all projects: "project <folder>", then the lines of that one.
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// Every line of the file, none when it isn't there. nullopt: it is there and can't be read, so nobody knows what it has
inline std::optional<std::vector<std::string>> keptFile(const std::filesystem::path& file) {
    std::vector<std::string> out;
    std::error_code ec;
    const auto status = std::filesystem::status(file, ec);
    if (status.type() == std::filesystem::file_type::not_found) return out;
    std::ifstream in(file, std::ios::binary);
    if (ec || !std::filesystem::is_regular_file(status) || !in) return std::nullopt;
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        out.push_back(std::move(line));
    }
    if (in.bad()) return std::nullopt;
    return out;
}

// The lines of this project. nullopt: the file can't be read
inline std::optional<std::vector<std::string>> readKept(const std::filesystem::path& file, const std::string& project) {
    const auto all = keptFile(file);
    if (!all) return std::nullopt;
    std::vector<std::string> out;
    bool here = false;
    for (const std::string& line : *all) {
        if (line.rfind("project ", 0) == 0) here = line.substr(8) == project;
        else if (here && !line.empty()) out.push_back(line);
    }
    return out;
}

// The lines of other projects stay as they are: a file that can't be read isn't written. Written beside it first, so a full disk doesn't leave half
inline bool writeKept(const std::filesystem::path& file, const std::string& project, const std::vector<std::string>& lines) {
    const auto all = keptFile(file);
    if (!all) return false;
    std::string text;
    bool here = false;
    for (const std::string& line : *all) {
        if (line.rfind("project ", 0) == 0) here = line.substr(8) == project;
        if (!here) text += line + "\n";
    }
    if (!lines.empty()) text += "project " + project + "\n";
    for (const std::string& line : lines) text += line + "\n";
    std::filesystem::path next = file;
    next += ".new";
    {
        std::ofstream out(next, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(next, file, ec);
    return !ec;
}

} // namespace mkaudio::tool
