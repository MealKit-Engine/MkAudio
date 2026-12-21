// MkAudio executable: SDL3 window + SDL_Renderer + Dear ImGui (docking). The actual screen is App.
//   MkAudio [--project <MealKit project folder>] [--select <event>] [--lang ko|en] [--command <name>] [--palette <text>]
//           [--frames N --capture <png>]
//   MkAudio --golden --project <folder> [--update] [--event <name>]   golden render tests of the project's events without a window
//     (<project>/tests/audio/<event>.golden, mkaudio/Golden.h): "GOLDEN ok|new|updated|FAIL <event> ...", exit code 1 on a failure
#include "App.h"
#include "mkaudio/Golden.h"


#include <mkkit/SdlApp.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include "kAppIconPng.h" // the app icon PNG (CMakeLists.txt mkkit_embed_file)

namespace {

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

// Golden render tests: a missing golden file is written (new), --update rewrites all, otherwise each render is compared with its file
int runGolden(const std::string& project, bool update, const std::string& only) {
    const std::filesystem::path assets = pathOf(project) / "assets";
    mkaudio::EventFile file;
    std::vector<mkaudio::ParseMessage> messages;
    if (!mkaudio::loadEventFile(utf8Of(assets / "sounds.events"), file, &messages)) {
        std::printf("GOLDEN FAIL cannot read %s\n", utf8Of(assets / "sounds.events").c_str());
        return 1;
    }
    mkaudio::resolveClips(file, [&](const std::string& name) {
        std::error_code ec;
        const std::filesystem::path p = assets / pathOf(name);
        return std::filesystem::is_regular_file(p, ec) ? utf8Of(p) : std::string();
    });
    const std::filesystem::path dir = pathOf(project) / "tests" / "audio";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    int failed = 0, count = 0;
    for (const mkaudio::EventDef& e : file.events) {
        if (!only.empty() && e.name != only) continue;
        ++count;
        mkaudio::Envelope actual;
        std::string error;
        if (!mkaudio::renderEnvelope(file, e.name, actual, error)) {
            std::printf("GOLDEN FAIL %s: %s\n", e.name.c_str(), error.c_str());
            ++failed;
            continue;
        }
        const std::filesystem::path golden = dir / (e.name + ".golden");
        std::ifstream in(golden, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        const bool exists = static_cast<bool>(in);
        in.close();
        if (update || !exists) {
            std::ofstream(golden, std::ios::binary) << mkaudio::writeEnvelope(actual);
            std::printf("GOLDEN %s %s (%.2f s)\n", exists ? "updated" : "new", e.name.c_str(),
                        static_cast<double>(actual.rms.size()) * actual.blockFrames / actual.sampleRate);
            continue;
        }
        mkaudio::Envelope expected;
        if (!mkaudio::parseEnvelope(text.str(), expected, error)) {
            std::printf("GOLDEN FAIL %s: %s: %s\n", e.name.c_str(), utf8Of(golden).c_str(), error.c_str());
            ++failed;
            continue;
        }
        const mkaudio::GoldenDiff diff = mkaudio::compareEnvelopes(expected, actual);
        if (diff.same) std::printf("GOLDEN ok %s\n", e.name.c_str());
        else {
            std::printf("GOLDEN FAIL %s: %s (rewrite with --update if intended)\n", e.name.c_str(), diff.reason.c_str());
            ++failed;
        }
    }
    if (!only.empty() && count == 0) {
        std::printf("GOLDEN FAIL no event named %s\n", only.c_str());
        ++failed;
    }
    std::printf("GOLDEN %s: %d event(s), %d failed\n", failed ? "FAIL" : "PASS", count, failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string project, onlyEvent;
    bool golden = false, update = false;
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--golden") == 0) golden = true;
        else if (std::strcmp(argv[i], "--update") == 0) update = true;
        else if (std::strcmp(argv[i], "--event") == 0 && i + 1 < argc) onlyEvent = argv[++i];
        else if (std::strcmp(argv[i], "--version") == 0) {
            SDL_Log("MkAudio %s", MKAUDIO_VERSION);
            return 0;
        }
    }

    if (golden) {
        if (project.empty()) {
            std::printf("--golden needs --project <folder>\n");
            return 1;
        }
        return runGolden(project, update, onlyEvent);
    }
    mkaudio::tool::App app;
    mkkit::SdlAppHooks hooks;
    hooks.start = [&](const mkkit::SdlAppHost& host) {
        app.window = host.window;
        app.renderer = host.renderer;
        app.iconFont = host.iconFont;
        app.languageOverride = common.lang;
        app.init(project, common.userDir("MealKit Audio"));
        app.shell().commandLine(common.commands, common.palette ? common.palette->c_str() : nullptr);
        if (!common.select.empty()) app.select(common.select);
    };
    hooks.requestQuit = [&] { app.requestQuit(); };
    hooks.done = [&] { return app.canQuit(); };
    hooks.frame = [&](double dt) { app.frame(dt); };
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    // The layout folder keeps the name from before the MkAudio rename
    return mkkit::runSdlApp({.title = "MkAudio", .width = 1400, .height = 860, .docking = true, .layoutName = "MealKit Audio", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng)}, common, hooks);
}
