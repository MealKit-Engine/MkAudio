// MkAudio executable: SDL3 window + SDL_Renderer + Dear ImGui (docking). The actual screen is App.
//   MkAudio [--project <MealKit project folder>] [--select <event>] [--lang ko|en] [--command <name>] [--palette <text>]
//           [--frames N --capture <png>]
//   MkAudio --golden --project <folder> [--update] [--event <name>]   golden render tests of the project's events without a window
//     (<project>/tests/audio/<event>.golden, mkaudio/Golden.h): "GOLDEN ok|new|updated|FAIL <event> ...", exit code 1 on a failure
//   MkAudio --loudness --project <folder> [--event <name>] [--max-peak <dB>]   how loud every event and music track is, without a window:
//     "LOUDNESS <event|music> <name>: loudest <LUFS>, integrated <LUFS>, peak <dBTP>", exit code 1 if one can't be played or peaks over --max-peak
//   MkAudio --check --project <folder> [--max-memory <MB>] [--strict]   missing clips, undefined buses, settings that do nothing, unused files:
//     "CHECK error|warning <event|music|...> <name>: ...", exit code 1 on an error (--strict: also on a warning)
//   MkAudio --header <file> --project <folder>   the names of events, music and the rest as C++ constants (mkaudio/Names.h): "HEADER ok|written|FAIL <file>".
//     With --check it isn't written: one that is missing or has other names is an error there
//   MkAudio --render <out folder> --project <folder> [--event <name>]   every event (or one) as <out folder>/<event>.wav, as the game plays it
#include "App.h"
#include "Markers.h"
#include "Space.h"
#include "mkaudio/Check.h"
#include "mkaudio/Golden.h"
#include "mkaudio/Names.h"

#include <mkkit/SdlApp.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "kAppIconPng.h" // the app icon PNG (CMakeLists.txt mkkit_embed_file)

namespace {

std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }
std::string utf8Of(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

bool loadProject(const std::string& project, mkaudio::EventFile& file) {
    const std::filesystem::path assets = pathOf(project) / "assets";
    if (!mkaudio::loadEventFile(utf8Of(assets / "sounds.events"), file)) return false;
    mkaudio::resolveClips(file, [&](const std::string& name) {
        std::error_code ec;
        const std::filesystem::path p = assets / pathOf(name);
        return std::filesystem::is_regular_file(p, ec) ? utf8Of(p) : std::string();
    });
    return true;
}

// Audio files under assets/, by the names events use
std::vector<std::string> audioFiles(const std::string& project) {
    std::vector<std::string> out;
    const std::filesystem::path assets = pathOf(project) / "assets";
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(assets, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        std::string ext = utf8Of(it->path().extension());
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
        if (ext != ".wav" && ext != ".ogg") continue;
        std::string name = utf8Of(std::filesystem::relative(it->path(), assets, ec));
        std::replace(name.begin(), name.end(), '\\', '/');
        out.push_back(std::move(name));
    }
    std::sort(out.begin(), out.end());
    return out;
}

int runCheck(const std::string& project, float maxMemory, bool strict, const std::string& header) {
    mkaudio::EventFile file;
    if (!loadProject(project, file)) {
        std::printf("CHECK FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    mkaudio::CheckOptions options;
    options.audioFiles = audioFiles(project);
    options.surfaces = mkaudio::tool::sceneSurfaces(pathOf(project) / "assets");
    options.maxClipBytes = static_cast<uint64_t>(std::max(maxMemory, 0.0f) * 1048576.0f);
    int errors = 0, warnings = 0;
    std::vector<mkaudio::ParseMessage> messages; // lines the reader skipped
    mkaudio::EventFile again;
    mkaudio::loadEventFile(utf8Of(pathOf(project) / "assets" / "sounds.events"), again, &messages);
    for (const mkaudio::ParseMessage& m : messages) {
        ++(m.error ? errors : warnings);
        std::printf("CHECK %s line %u: %s\n", m.error ? "error" : "warning", m.line, m.text.c_str());
    }
    for (const mkaudio::Problem& p : mkaudio::checkEvents(file, options)) {
        ++(p.error ? errors : warnings);
        const std::string where = p.name.empty() ? std::string("project") : p.kind + " " + p.name;
        std::printf("CHECK %s %s: ", p.error ? "error" : "warning", where.c_str());
        std::printf(mkaudio::issueText(p.issue), p.detail.c_str());
        std::printf("\n");
    }
    if (!header.empty()) {
        const mkaudio::tool::HeaderState state = mkaudio::tool::headerState(pathOf(header), mkaudio::namesHeader(file));
        if (state != mkaudio::tool::HeaderState::Same) {
            ++errors;
            std::printf("CHECK error header %s: %s, write it with --header\n", header.c_str(), state == mkaudio::tool::HeaderState::Missing ? "it isn't there" : "it has other names than the events file");
        }
    }
    const bool failed = errors > 0 || (strict && warnings > 0);
    std::printf("CHECK %s: %d error(s), %d warning(s)\n", failed ? "FAIL" : "PASS", errors, warnings);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

int runHeader(const std::string& project, const std::string& header) {
    mkaudio::EventFile file;
    if (!loadProject(project, file)) {
        std::printf("HEADER FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    const std::string text = mkaudio::namesHeader(file);
    const bool same = mkaudio::tool::headerState(pathOf(header), text) == mkaudio::tool::HeaderState::Same;
    const bool ok = same || mkaudio::tool::writeHeader(pathOf(header), text);
    if (ok) std::printf("HEADER %s %s\n", same ? "ok" : "written", header.c_str());
    else std::printf("HEADER FAIL cannot write %s\n", header.c_str());
    std::fflush(stdout);
    return ok ? 0 : 1;
}

int runRender(const std::string& project, const std::string& folder, const std::string& only) {
    mkaudio::EventFile file;
    if (!loadProject(project, file)) {
        std::printf("RENDER FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    std::error_code ec;
    std::filesystem::create_directories(pathOf(folder), ec);
    int failed = 0, count = 0;
    for (const mkaudio::EventDef& e : file.events) {
        if (!only.empty() && e.name != only) continue;
        ++count;
        mkaudio::Rendered sound;
        std::string error;
        const std::filesystem::path target = pathOf(folder) / (e.name + ".wav");
        if (mkaudio::renderEvent(file, e.name, sound, error)) {
            std::ofstream out(target, std::ios::binary | std::ios::trunc);
            const std::string bytes = mkaudio::writeWav(sound);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            out.close();
            if (!out) error = "cannot write " + utf8Of(target);
        }
        if (error.empty())
            std::printf("RENDER ok %s (%.2f s)\n", e.name.c_str(), static_cast<double>(sound.samples.size() / sound.channels) / sound.sampleRate);
        else {
            std::printf("RENDER FAIL %s: %s\n", e.name.c_str(), error.c_str());
            ++failed;
        }
    }
    if (!only.empty() && count == 0) {
        std::printf("RENDER FAIL no event named %s\n", only.c_str());
        ++failed;
    }
    std::printf("RENDER %s: %d event(s), %d failed\n", failed ? "FAIL" : "PASS", count, failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

int runLoudness(const std::string& project, const std::string& only, float maxPeak) {
    mkaudio::EventFile file;
    if (!loadProject(project, file)) {
        std::printf("LOUDNESS FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    int failed = 0, count = 0;
    const auto one = [&](bool music, const std::string& name) {
        if (!only.empty() && name != only) return;
        ++count;
        const char* kind = music ? "music" : "event";
        mkaudio::LoudnessInfo i;
        std::string error;
        if (!(music ? mkaudio::measureMusic(file, name, i, error) : mkaudio::measureEvent(file, name, i, error))) {
            std::printf("LOUDNESS FAIL %s %s: %s\n", kind, name.c_str(), error.c_str());
            ++failed;
            return;
        }
        const bool loud = i.truePeak > maxPeak;
        failed += loud;
        std::printf("LOUDNESS %s%s %s: loudest %.1f LUFS, integrated %.1f LUFS, peak %.1f dBTP\n", loud ? "FAIL " : "", kind, name.c_str(),
                    static_cast<double>(i.maxMomentary), static_cast<double>(i.integrated), static_cast<double>(i.truePeak));
    };
    for (const mkaudio::EventDef& e : file.events) one(false, e.name);
    for (const mkaudio::MusicDef& d : file.music)
        if (d.tracks.empty()) one(true, d.name); // a playlist: its tracks are in the list
    if (!only.empty() && count == 0) {
        std::printf("LOUDNESS FAIL no event or music named %s\n", only.c_str());
        ++failed;
    }
    std::printf("LOUDNESS %s: %d sound(s), %d failed\n", failed ? "FAIL" : "PASS", count, failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

// Golden render tests: a missing golden file is written (new), --update rewrites all, otherwise each render is compared with its file. music: also
// the music tracks, each with what <track>.script beside it does (mkaudio/Golden.h)
int runGolden(const std::string& project, bool update, const std::string& only, bool music) {
    mkaudio::EventFile file;
    if (!loadProject(project, file)) {
        std::printf("GOLDEN FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    const std::filesystem::path dir = pathOf(project) / "tests" / "audio";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    int failed = 0, count = 0;
    const auto textOf = [](const std::filesystem::path& path) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    };
    // An event and a track can have the same name: the files of tracks say what they are
    const auto one = [&](const std::string& name, const std::string& fileName, const auto& render) {
        if (!only.empty() && name != only) return;
        ++count;
        mkaudio::Envelope actual;
        std::string error;
        if (!render(actual, error)) {
            std::printf("GOLDEN FAIL %s: %s\n", name.c_str(), error.c_str());
            ++failed;
            return;
        }
        const std::filesystem::path golden = dir / pathOf(fileName + ".golden");
        const bool exists = std::filesystem::is_regular_file(golden, ec);
        if (update || !exists) {
            std::ofstream(golden, std::ios::binary) << mkaudio::writeEnvelope(actual);
            std::printf("GOLDEN %s %s (%.2f s)\n", exists ? "updated" : "new", name.c_str(),
                        static_cast<double>(actual.rms.size()) * actual.blockFrames / actual.sampleRate);
            return;
        }
        mkaudio::Envelope expected;
        if (!mkaudio::parseEnvelope(textOf(golden), expected, error)) {
            std::printf("GOLDEN FAIL %s: %s: %s\n", name.c_str(), utf8Of(golden).c_str(), error.c_str());
            ++failed;
            return;
        }
        const mkaudio::GoldenDiff diff = mkaudio::compareEnvelopes(expected, actual);
        if (diff.same) {
            std::printf("GOLDEN ok %s\n", name.c_str());
        } else {
            std::printf("GOLDEN FAIL %s: %s (rewrite with --update if intended)\n", name.c_str(), diff.reason.c_str());
            ++failed;
        }
    };
    for (const mkaudio::EventDef& e : file.events)
        one(e.name, e.name, [&](mkaudio::Envelope& out, std::string& error) { return mkaudio::renderEnvelope(file, e.name, out, error); });
    if (music)
        for (const mkaudio::MusicDef& d : file.music)
            one(d.name, d.name + ".music", [&](mkaudio::Envelope& out, std::string& error) {
                return mkaudio::renderMusicEnvelope(file, d.name, textOf(dir / pathOf(d.name + ".script")), out, error);
            });
    if (!only.empty() && count == 0) {
        std::printf("GOLDEN FAIL no event%s named %s\n", music ? " or music" : "", only.c_str());
        ++failed;
    }
    std::printf("GOLDEN %s: %d %s(s), %d failed\n", failed ? "FAIL" : "PASS", count, music ? "sound" : "event", failed);
    std::fflush(stdout);
    return failed ? 1 : 0;
}

} // namespace

int main(int argc, char** argv) {
    std::string project, onlyEvent, renderTo, header;
    bool golden = false, music = false, update = false, loudness = false, check = false, strict = false;
    float maxPeak = 1000.0f, maxMemory = 0.0f;
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--golden") == 0) golden = true;
        else if (std::strcmp(argv[i], "--music") == 0) music = true;
        else if (std::strcmp(argv[i], "--loudness") == 0) loudness = true;
        else if (std::strcmp(argv[i], "--check") == 0) check = true;
        else if (std::strcmp(argv[i], "--strict") == 0) strict = true;
        else if (std::strcmp(argv[i], "--max-memory") == 0 && i + 1 < argc) maxMemory = static_cast<float>(std::atof(argv[++i]));
        else if (std::strcmp(argv[i], "--render") == 0 && i + 1 < argc) renderTo = argv[++i];
        else if (std::strcmp(argv[i], "--header") == 0 && i + 1 < argc) header = argv[++i];
        else if (std::strcmp(argv[i], "--max-peak") == 0 && i + 1 < argc) maxPeak = static_cast<float>(std::atof(argv[++i]));
        else if (std::strcmp(argv[i], "--update") == 0) update = true;
        else if (std::strcmp(argv[i], "--event") == 0 && i + 1 < argc) onlyEvent = argv[++i];
        else if (std::strcmp(argv[i], "--version") == 0) {
            SDL_Log("MkAudio %s", MKAUDIO_VERSION);
            return 0;
        }
    }

    if (golden || loudness || check || !renderTo.empty() || !header.empty()) {
        if (project.empty()) {
            std::printf("--%s needs --project <folder>\n", golden ? "golden" : loudness ? "loudness" : check ? "check" : !renderTo.empty() ? "render" : "header");
            return 1;
        }
        if (check) return runCheck(project, maxMemory, strict, header);
        if (!renderTo.empty()) return runRender(project, renderTo, onlyEvent);
        if (!golden && !loudness) return runHeader(project, header);
        return golden ? runGolden(project, update, onlyEvent, music) : runLoudness(project, onlyEvent, maxPeak);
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
    hooks.event = [&](const SDL_Event& event) { app.onEvent(event); };
    hooks.requestQuit = [&] { app.requestQuit(); };
    hooks.done = [&] { return app.canQuit(); };
    hooks.frame = [&](double dt) { app.frame(dt); };
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    // The layout folder keeps the name from before the MkAudio rename
    return mkkit::runSdlApp({.title = "MkAudio", .width = 1400, .height = 860, .docking = true, .layoutName = "MealKit Audio", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng)}, common, hooks);
}
