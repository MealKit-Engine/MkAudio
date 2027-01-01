// MkAudio executable: SDL3 window + SDL_Renderer + Dear ImGui (docking). The actual screen is App.
//   MkAudio [--project <MealKit project folder>] [--select <event>] [--lang <code>] [--command <name>] [--palette <text>]
//           [--frames N --capture <png>]
//   MkAudio --golden --project <folder> [--update] [--event <name>]   golden render tests of the project's events without a window
//     (<project>/tests/audio/<event>.golden, mkaudio/Golden.h): "GOLDEN ok|new|updated|FAIL <event> ...", exit code 1 on a failure
//   MkAudio --loudness --project <folder> [--event <name>] [--max-peak <dB>]   how loud every event and music track is, without a window:
//     "LOUDNESS <event|music> <name>: loudest <LUFS>, integrated <LUFS>, peak <dBTP>", exit code 1 if one can't be played or peaks over --max-peak
//   MkAudio --check --project <folder> [--max-memory <MB>] [--strict] [--code <folder>]...   missing clips, undefined buses, settings that do nothing, unused files:
//     names the code plays that nobody defined, and events nothing plays (--code: where to look, else app, src, sim, view, source and modules of a
//     project with a CMakeLists.txt, without the tests of the modules): "CHECK error|warning <event|music|...> <name>: ...", exit code 1 on an error (--strict: also on a warning)
//   MkAudio --write sounds.events --from <text file> --project <folder> [--base <text file>] [--dry-run]   the whole new text of the events file,
//     checked first; --undo-write sounds.events --project <folder> [--dry-run] takes the last one back (mkcontract/Write.h)
//   MkAudio --check-files --project <folder>   the same check of what is there, writing nothing
//   MkAudio --recordings --project <folder> [--language <code>]   lines without a voice: "RECORDINGS missing|placeholder <language> <file> <event>".
//     Exit code 1 only when the project can't be read
//   MkAudio --import-dialogue <file.csv> --project <folder>   a dialogue table into the events and assets/strings: "DIALOGUE new|changed|gone <event>".
//     Exit code 0 also when rows or cells were left out: those are "DIALOGUE warning ...". 1 when nothing could be imported
//   --language <code> also says which voices --golden, --render and --loudness use
//   MkAudio --header <file> --project <folder>   the names of events, music and the rest as C++ constants (mkaudio/Names.h): "HEADER ok|written|FAIL <file>".
//     With --check it isn't written: one that is missing or has other names is an error there
//   MkAudio --render <out folder> --project <folder> [--event <name>]   every event (or one) as <out folder>/<event>.wav, as the game plays it
#include "App.h"
#include "Dialogue.h"
#include "Markers.h"
#include "ProjectCheck.h"
#include "Shipping.h"
#include "Space.h"
#include "mkaudio/Check.h"
#include "mkaudio/Golden.h"
#include "mkaudio/Names.h"

#include <mkcontract/References.h>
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
#include <map>
#include <optional>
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

std::string voiceLanguage; // --language: which voices the renders use; empty: English, else the first

bool loadProject(const std::string& project, mkaudio::EventFile& file) {
    if (!mkaudio::loadEventFile(utf8Of(pathOf(project) / "assets" / "sounds.events"), file)) return false;
    mkaudio::tool::resolveProjectClips(project, voiceLanguage, file);
    return true;
}

int runCheck(const std::string& project, float maxMemory, bool strict, const std::string& header, const std::vector<std::string>& code) {
    mkaudio::EventFile file;
    if (!loadProject(project, file)) {
        std::printf("CHECK FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    int errors = 0, warnings = 0;
    std::vector<mkaudio::ParseMessage> messages; // lines the reader skipped
    mkaudio::EventFile again;
    mkaudio::loadEventFile(utf8Of(pathOf(project) / "assets" / "sounds.events"), again, &messages);
    for (const mkaudio::ParseMessage& m : messages) {
        ++(m.error ? errors : warnings);
        std::printf("CHECK %s line %u: %s\n", m.error ? "error" : "warning", m.line, m.text.c_str());
    }
    for (const mkaudio::Problem& p : mkaudio::tool::projectProblems(project, file, static_cast<uint64_t>(std::max(maxMemory, 0.0f) * 1048576.0f), code)) {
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

// What isn't recorded. Lines to record are no failure: only a project that can't be read is
int runRecordings(const std::string& project) {
    namespace tool = mkaudio::tool;
    const std::filesystem::path assets = pathOf(project) / "assets";
    mkaudio::EventFile file;
    if (!mkaudio::loadEventFile(utf8Of(assets / "sounds.events"), file)) {
        std::printf("RECORDINGS FAIL cannot read %s/assets/sounds.events\n", project.c_str());
        return 1;
    }
    std::vector<std::string> languages = tool::voiceLanguages(assets);
    if (languages.empty())
        for (const auto& [language, texts] : tool::textsIn(assets)) languages.push_back(language);
    if (!voiceLanguage.empty()) languages = {voiceLanguage};
    const tool::Placeholders made = tool::readPlaceholders(assets);
    int missing = 0, placeholders = 0;
    for (const std::string& language : languages)
        for (const tool::VoiceClip& c : tool::voiceClips(file)) {
            const std::string at = tool::voiceFile(c.clip, language);
            const tool::Recording r = tool::recordingOf(assets, made, at);
            if (r == tool::Recording::Recorded) continue;
            ++(r == tool::Recording::Missing ? missing : placeholders);
            std::printf("RECORDINGS %s %s voices/%s %s\n", r == tool::Recording::Missing ? "missing" : "placeholder", language.c_str(), at.c_str(), c.event.c_str());
        }
    std::printf("RECORDINGS PASS: %d missing, %d placeholder(s)\n", missing, placeholders);
    std::fflush(stdout);
    return 0;
}

// The same as Dialogue > Import table with every new and changed line ticked. Lines that are gone from the table are only listed
int runImport(const std::string& project, const std::string& csv) {
    namespace tool = mkaudio::tool;
    const auto fail = [](const std::string& why) {
        std::printf("DIALOGUE FAIL %s\n", why.c_str());
        std::fflush(stdout);
        return 1;
    };
    const std::filesystem::path assets = pathOf(project) / "assets";
    const std::string events = utf8Of(assets / "sounds.events");
    mkaudio::EventFile file;
    std::vector<mkaudio::ParseMessage> skipped;
    const bool read = mkaudio::loadEventFile(events, file, &skipped);
    for (const mkaudio::ParseMessage& m : skipped) std::printf("DIALOGUE error sounds.events:%u: %s\n", static_cast<unsigned>(m.line), m.text.c_str());
    if (!read) return fail("cannot read " + events);
    if (!skipped.empty()) return fail("nothing was written: these lines of sounds.events can't be read, and would be gone"); // saved without them
    const auto text = tool::fileText(pathOf(csv));
    if (!text) return fail("cannot read " + csv);
    tool::Table table;
    std::vector<tool::TableNote> notes;
    std::string error;
    if (!tool::readTable(*text, table, notes, error)) return fail(error);
    const tool::ImportPlan plan = tool::planImport(file, tool::textsIn(assets), table);
    const auto note = [](const tool::TableNote& n) {
        std::printf("DIALOGUE warning ");
        std::printf(n.text, n.detail.c_str());
        std::printf("\n");
    };
    for (const tool::TableNote& n : notes) note(n);
    for (const tool::TableNote& n : plan.notes) note(n);
    int counts[3] = {};
    for (const tool::LineChange& c : plan.changes) {
        ++counts[static_cast<int>(c.kind)];
        std::printf("DIALOGUE %s %s\n", c.kind == tool::LineEdit::New ? "new" : c.kind == tool::LineEdit::Changed ? "changed" : "gone", c.event.c_str());
        for (const tool::LineChange::Field& f : c.fields) std::printf("  %s: %s -> %s\n", f.name.c_str(), f.was.c_str(), f.is.c_str());
        for (const tool::TableNote& n : c.notes) note(n);
    }
    if (counts[0] + counts[1] > 0) {
        tool::Texts texts;
        tool::applyImport(file, texts, plan);
        for (const auto& [language, keys] : texts) {
            const std::filesystem::path path = assets / "strings" / pathOf(language + ".txt");
            const auto before = tool::fileText(path);
            std::error_code ec;
            if (!before && std::filesystem::exists(path, ec)) return fail("cannot read " + utf8Of(path));
            std::map<std::string, std::optional<std::string>> changes;
            for (const auto& [key, line] : keys) changes[key] = line;
            if (!tool::writeWhole(path, tool::withTexts(before ? *before : std::string(), changes))) return fail("cannot write " + utf8Of(path));
        }
        if (!mkaudio::saveEventFile(events, file)) return fail("cannot write " + events);
    }
    std::printf("DIALOGUE PASS: %d new, %d changed, %d gone from the table\n", counts[0], counts[1], counts[2]);
    std::fflush(stdout);
    return 0;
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

namespace {

// --help. Windows: these are programs without a console, and SDL_Log reaches the one they were started from
const char* const kHelp = R"HELP(Usage: MkAudio [options]

Window:
  --project <folder>      open this MealKit project
  --select <event>        select it
  --lang <code>           language of this run (en, ko, ...)
  --theme <name>          dark, light, contrast or system
  --ui-scale <percent>    size of text and controls;  --text-size <percent>
  --size <w>x<h>          window size
  --command <name>        run a command once the window is up (may repeat)
  --palette <text>        open the command palette with this text
  --frames <n>            quit after n frames;  --capture <png> saves the last one
  --click <x>,<y>, --press <key>   with --frames: input for screen checks
  --version               print the version
  --help, -h              print this

Without a window, in every tool:
  --uses <asset> --project <folder>                 where the project names it
  --rename-asset <asset> --to <new path> --project <folder> [--dry-run] [--anyway]
  --undo-rename --project <folder> [--dry-run]      takes the last rename back

Without a window (each with --project <folder>):
  --check [--max-memory <MB>] [--strict] [--code <folder>]... [--header <file>]
                          missing clips, undefined buses, unused files, names the code plays
  --golden [--update] [--event <name>] [--music]      golden render tests
  --loudness [--event <name>] [--max-peak <dB>]
  --render <out folder> [--event <name>]              events as .wav files
  --header <file>         the names of events and music as C++ constants
  --recordings            lines without a voice
  --import-dialogue <file.csv>
  --language <code>       which voices --golden, --render and --loudness use
  --write <sounds.events> --from <text file> --project <folder> [--base <text file>] [--dry-run]
                          the whole new text of a file, checked first
  --undo-write <sounds.events> --project <folder> [--dry-run]
  --check-files --project <folder>    the same check of every file, writing nothing
  --check-file <sounds.events> --project <folder>
)HELP";

bool printedHelp(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--help") != 0 && std::strcmp(argv[i], "-h") != 0) continue;
#ifdef _WIN32
        SDL_Log("%s", kHelp);
#else
        std::fputs(kHelp, stdout);
#endif
        return true;
    }
    return false;
}

} // namespace

int main(int argc, char** argv) {
    if (printedHelp(argc, argv)) return 0;
    if (const int code = mkcontract::runReferences(argc, argv); code >= 0) return code; // --uses, --rename-asset, --undo-rename: no window
    std::string project, onlyEvent, renderTo, header, dialogue;
    std::vector<std::string> code;
    bool recordings = false, golden = false, music = false, update = false, loudness = false, check = false, strict = false;
    float maxPeak = 1000.0f, maxMemory = 0.0f;
    mkcontract::WriteJob write;
    mkkit::CommonArgs common; // --frames, --capture, --lang, --select (mkkit/AppFrame.h)
    for (int i = 1; i < argc; ++i) {
        if (common.take(i, argc, argv) || write.take(i, argc, argv)) continue;
        if (std::strcmp(argv[i], "--project") == 0 && i + 1 < argc) project = argv[++i];
        else if (std::strcmp(argv[i], "--golden") == 0) golden = true;
        else if (std::strcmp(argv[i], "--music") == 0) music = true;
        else if (std::strcmp(argv[i], "--loudness") == 0) loudness = true;
        else if (std::strcmp(argv[i], "--check") == 0) check = true;
        else if (std::strcmp(argv[i], "--recordings") == 0) recordings = true;
        else if (std::strcmp(argv[i], "--import-dialogue") == 0 && i + 1 < argc) dialogue = argv[++i];
        else if (std::strcmp(argv[i], "--language") == 0 && i + 1 < argc) voiceLanguage = argv[++i];
        else if (std::strcmp(argv[i], "--code") == 0 && i + 1 < argc) code.emplace_back(argv[++i]);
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

    if (write.asked()) {
        write.project = project;
        return mkcontract::runWrite(write, {{".events"}, [&](const std::string& text) { return mkaudio::tool::writeFindings(project, write.file, text); }});
    }
    if (!voiceLanguage.empty() && !mkaudio::tool::languageName(voiceLanguage)) {
        std::printf("--language needs a code like en, ko or pt-BR\n");
        return 1;
    }
    if (recordings || !dialogue.empty()) {
        if (project.empty()) {
            std::printf("--%s needs --project <folder>\n", recordings ? "recordings" : "import-dialogue");
            return 1;
        }
        return recordings ? runRecordings(project) : runImport(project, dialogue);
    }
    if (golden || loudness || check || !renderTo.empty() || !header.empty()) {
        if (project.empty()) {
            std::printf("--%s needs --project <folder>\n", golden ? "golden" : loudness ? "loudness" : check ? "check" : !renderTo.empty() ? "render" : "header");
            return 1;
        }
        if (check) return runCheck(project, maxMemory, strict, header, code);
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
        app.showCrash(host.crashReport);
    };
    hooks.event = [&](const SDL_Event& event) { app.onEvent(event); };
    hooks.requestQuit = [&] { app.requestQuit(); };
    hooks.done = [&] { return app.canQuit(); };
    hooks.frame = [&](double dt) { app.frame(dt); };
    hooks.still = [&] { return app.quiet(); };
    hooks.title = [&] { return app.title(); };
    hooks.stop = [&] { app.shutdown(); };
    // The layout folder keeps the name from before the MkAudio rename
    return mkkit::runSdlApp({.title = "MkAudio", .width = 1400, .height = 860, .docking = true, .layoutName = "MealKit Audio", .iconPng = kAppIconPng, .iconPngSize = sizeof(kAppIconPng), .version = MKAUDIO_VERSION}, common, hooks);
}
