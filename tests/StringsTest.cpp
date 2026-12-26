// Every tr("...")/trf("...") text and panel title in tool/*.cpp has its Korean line in tool/Strings.cpp
// (engine docs/TOOL_DESIGN.md section 4: every visible string goes through tr() and has its Korean line), and so do the library's
// problem texts, which the Problems panel shows through trf(issueText(...)), and the reasons a sound was dropped, shown through tr(reason)
#include "Strings.h"

#include <mkaudio/Check.h>
#include <mkkit/StringsTest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

// CullInfo::reason in every cull(...) call of a source file
void addDropReasons(const std::filesystem::path& file, std::vector<std::string>& reasons) {
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        const size_t call = line.find("cull(");
        if (call == std::string::npos) continue;
        for (size_t quote = line.find('"', call); quote != std::string::npos; quote = line.find('"', quote + 1)) {
            const std::string reason = mkkit::stringstest::literal(line, quote);
            if (std::find(reasons.begin(), reasons.end(), reason) == reasons.end()) reasons.push_back(reason);
            quote = line.find('"', quote + 1);
            if (quote == std::string::npos) break;
        }
    }
}

// ... and of all of src/*.cpp, so a new reason can't be forgotten
std::vector<std::string> dropReasons() {
    std::vector<std::string> reasons;
    for (const auto& entry : std::filesystem::directory_iterator(std::string(TOOL_SOURCE_DIR) + "/../src"))
        if (entry.path().extension() == ".cpp") addDropReasons(entry.path(), reasons);
    return reasons;
}

} // namespace

int main() {
    int missing = 0;
    // The ones Mixer.h lists; fewer found means the calls look different now
    const std::vector<std::string> reasons = dropReasons();
    for (const char* known : {"cooldown", "max instances", "max instances (stolen)", "voice limit", "same frame", "missing event", "missing clip", "nothing picked", "inaudible",
                              "line waited too long", "line interrupted", "missing music"}) {
        if (std::find(reasons.begin(), reasons.end(), known) != reasons.end()) continue;
        std::printf("  FAIL src: no cull(...) call with the reason \"%s\"\n", known);
        ++missing;
    }
    for (const std::string& reason : reasons) {
        if (mkaudio::tool::hasTranslation(reason.c_str())) continue;
        std::printf("  FAIL src: no Korean for the drop reason \"%s\"\n", reason.c_str());
        ++missing;
    }
    for (int i = 0; i <= static_cast<int>(mkaudio::Issue::Memory); ++i) {
        const char* text = mkaudio::issueText(static_cast<mkaudio::Issue>(i));
        if (mkaudio::tool::hasTranslation(text)) continue;
        std::printf("  FAIL Check.cpp: no Korean for \"%s\"\n", text);
        ++missing;
    }
    const int tool = mkkit::checkStrings(TOOL_SOURCE_DIR, &mkaudio::tool::hasTranslation);
    return missing ? 1 : tool;
}
