#include "ProjectCheck.h"

#include "Dialogue.h"
#include "Shipping.h"
#include "Space.h"

#include <mkcontract/Files.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>

namespace mkaudio::tool {
namespace {

// Audio files under assets/, by the names events use: voices without their language
std::vector<std::string> audioFiles(const std::filesystem::path& assets) {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(assets, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        std::string ext = mkcontract::utf8Of(it->path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        if (ext != ".wav" && ext != ".ogg") continue;
        std::string name = mkcontract::utf8Of(std::filesystem::relative(it->path(), assets, ec));
        std::replace(name.begin(), name.end(), '\\', '/');
        out.push_back(withoutLanguage(name));
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

} // namespace

void resolveProjectClips(const std::string& project, const std::string& language, EventFile& file) {
    const std::filesystem::path assets = mkcontract::pathOf(project) / "assets";
    const std::string fallback = fallbackOf(voiceLanguages(assets));
    resolveClips(file, [&](const std::string& name) { return resolveVoice(assets, name, language, fallback); });
}

std::vector<Problem> projectProblems(const std::string& project, const EventFile& file, uint64_t maxClipBytes, const std::vector<std::string>& code) {
    const std::filesystem::path folder = mkcontract::pathOf(project), assets = folder / "assets";
    CheckOptions options;
    options.audioFiles = audioFiles(assets);
    options.surfaces = sceneSurfaces(assets);
    voiceOptions(assets, textsIn(assets), options);
    std::vector<std::filesystem::path> folders;
    for (const std::string& f : code) folders.push_back(mkcontract::pathOf(f));
    codeOptions(folder, folders.empty() ? codeFolders(folder) : folders, file, options);
    options.maxClipBytes = maxClipBytes;
    return checkEvents(file, options);
}

std::vector<mkcontract::Finding> writeFindings(const std::string& project, const std::string& name, const std::string& text) {
    std::vector<mkcontract::Finding> out;
    if (name != "sounds.events") out.push_back({true, 0, "the game reads assets/sounds.events only"});
    EventFile file;
    std::vector<ParseMessage> messages;
    const bool ok = parseEvents(text, file, &messages);
    for (const ParseMessage& m : messages) out.push_back({true, static_cast<int>(m.line), m.text}); // also a warning: what the line says would be lost
    if (!ok) {
        if (messages.empty()) out.push_back({true, 0, "not an events file"});
        return out;
    }
    resolveProjectClips(project, {}, file);
    for (const Problem& p : projectProblems(project, file)) {
        char said[1024];
        std::snprintf(said, sizeof(said), issueText(p.issue), p.detail.c_str());
        out.push_back({p.error, 0, (p.name.empty() ? std::string("project") : p.kind + " " + p.name) + ": " + said});
    }
    return out;
}

} // namespace mkaudio::tool
