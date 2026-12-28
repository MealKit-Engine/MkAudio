// tool/ProjectCheck.h: what --write says about a new text of the events file
#include "ProjectCheck.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            std::printf("  FAIL line %d: %s\n", __LINE__, #condition);       \
            ++failures;                                                      \
        }                                                                    \
    } while (false)

bool says(const std::vector<mkcontract::Finding>& findings, bool error, const std::string& part) {
    for (const mkcontract::Finding& f : findings)
        if (f.error == error && f.text.find(part) != std::string::npos) return true;
    return false;
}

} // namespace

int main() {
    namespace fs = std::filesystem;
    const fs::path project = fs::temp_directory_path() / "mkaudio_write_check";
    fs::remove_all(project);
    fs::create_directories(project / "assets" / "sounds");
    fs::copy_file(fs::path(MKAUDIO_TESTS_DIR) / "tone.ogg", project / "assets" / "sounds" / "tone.ogg");
    const std::string root = project.string(), head = "@format audio-events 2\n\n";
    const auto findings = [&](const std::string& text) { return mkaudio::tool::writeFindings(root, "sounds.events", head + text); };
    const auto errors = [](const std::vector<mkcontract::Finding>& all) {
        int n = 0;
        for (const mkcontract::Finding& f : all) n += f.error;
        return n;
    };

    CHECK(errors(findings("event beep\nclips sounds/tone.ogg\nvolume 0.5\n")) == 0);
    CHECK(says(findings("event beep\nclips sounds/tone.ogg\nvolme 0.5\n"), true, "volme"));       // a line the reader skips
    CHECK(says(findings("event beep\nclips sounds/not_there.ogg\n"), true, "not_there.ogg"));      // a clip that isn't there
    CHECK(says(findings("event beep\nclips sounds/tone.ogg\nbus nowhere\n"), false, "nowhere")); // a bus nobody defined

    std::error_code ignored;
    fs::remove_all(project, ignored);
    std::printf(failures ? "write check: %d failure(s)\n" : "write check: ok\n", failures);
    return failures ? 1 : 0;
}
