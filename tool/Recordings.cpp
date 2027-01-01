// Recordings in App (App.h): which line has a voice in which language, files dropped on a cell, and placeholder voices from the user's own
// text-to-speech program (VoiceProgram.h).
#include "App.h"
#include "Convert.h"
#include "AppShared.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL_timer.h>
#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cfloat>
#include <cstdio>
#include <set>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;

namespace {
// Of VoiceProgram.h, for the translation
[[maybe_unused]] constexpr const char* kWords[] = {
    trn("it needs the whole path of the program"),
    trn("there is no such file"),
    trn(".bat and .cmd files can't be used: choose the program itself"),
};
} // namespace

// Languages with voices, or those of the texts before there is one
const std::vector<std::string>& App::recordedLanguages() const { return m_voiceLanguages.empty() ? m_languages : m_voiceLanguages; }

// Reads the files on a worker, and again only those that changed
void App::updateRecordings() {
    if (m_voiceJob.valid()) {
        if (m_voiceJob.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        VoiceScan done = m_voiceJob.get();
        if (done.assets == assetsDir()) m_voiceScan = std::move(done);
    }
    if (m_project.empty() || !m_recordingsShown || (!std::exchange(m_scanAsked, false) && m_time < m_scanNext)) return;
    m_scanNext = m_time + 2.0;
    std::vector<std::string> files;
    for (const VoiceClip& c : voiceClips(m_file))
        for (const std::string& language : recordedLanguages()) files.push_back(voiceFile(c.clip, language));
    VoiceScan before = m_voiceScan;
    if (before.assets != assetsDir()) before = {};
    before.assets = assetsDir();
    m_voiceJob = std::async(std::launch::async, [before = std::move(before), files = std::move(files)] {
        VoiceScan now;
        now.assets = before.assets;
        const std::filesystem::path assets = pathOf(before.assets);
        now.placeholders = readPlaceholders(assets);
        for (const std::string& file : files) {
            const std::filesystem::path p = assets / "voices" / pathOf(file);
            std::error_code ec, es;
            VoiceFile f;
            if (std::filesystem::symlink_status(p, ec).type() == std::filesystem::file_type::not_found) continue; // missing
            f.time = std::filesystem::last_write_time(p, ec);
            f.size = std::filesystem::file_size(p, es);
            if (const auto old = before.files.find(file); !ec && !es && old != before.files.end() && !old->second.hash.empty() && old->second.time == f.time && old->second.size == f.size) {
                now.files[file] = old->second;
                continue;
            }
            const std::optional<std::string> bytes = fileText(p);
            if (!bytes) { // there, but it can't be read now
                now.files[file] = std::move(f);
                continue;
            }
            f.hash = hashOf(*bytes);
            ClipInfo info;
            f.ok = readClipInfo(utf8Of(p), info);
            f.seconds = info.seconds;
            now.files[file] = std::move(f);
        }
        return now;
    });
}
Recording App::recordingNow(const std::string& file) const {
    const auto at = m_voiceScan.files.find(file);
    if (at == m_voiceScan.files.end()) return Recording::Missing;
    const auto made = m_voiceScan.placeholders.find(file);
    return made != m_voiceScan.placeholders.end() && made->second.contains(at->second.hash) ? Recording::Placeholder : Recording::Recorded;
}
// Asked of the disk, for what is written or handed out
Recording App::recordingOnDisk(const std::string& file) const { return recordingOf(pathOf(assetsDir()), readPlaceholders(pathOf(assetsDir())), file); }

// The sheet for a recording session: everything that isn't recorded
std::vector<std::vector<std::string>> App::missingTable() const {
    std::vector<std::vector<std::string>> rows{{"id", "language", "speaker", "text", "file"}};
    const Placeholders made = readPlaceholders(pathOf(assetsDir()));
    for (const VoiceClip& c : voiceClips(m_file)) {
        const int at = indexOf(m_file.events, c.event);
        if (at < 0) continue;
        const EventDef& e = m_file.events[static_cast<size_t>(at)];
        for (const std::string& language : recordedLanguages()) {
            const std::string file = voiceFile(c.clip, language);
            if (recordingOf(pathOf(assetsDir()), made, file) != Recording::Recorded) rows.push_back({lineId(c.event), language, e.speaker, spokenText(piecesOf(e, m_allTexts, language)), "voices/" + file});
        }
    }
    return rows;
}

// A voice of a file has changed: heard here from now on
void App::voiceWritten(const std::string& file) {
    const std::string path = utf8Of(pathOf(assetsDir()) / "voices" / pathOf(file));
    reread(path);
    if (const auto w = m_waves.find(path); w != m_waves.end() && !w->second.queued) w->second.checked = 0.0;
    m_appliedText.clear();
    m_scanAsked = true;
    refreshVoices();
}

// A file dropped on a cell becomes the recording. One that is there already stays
void App::putRecording(const std::string& file, const std::string& from) {
    const std::filesystem::path target = voiceTarget(pathOf(assetsDir()), file);
    if (target.empty()) return;
    std::string has = utf8Of(pathOf(from).extension());
    std::transform(has.begin(), has.end(), has.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    const bool convert = needsWav(pathOf(from)) && utf8Of(target.extension()) == ".wav";
    if (has != utf8Of(target.extension()) && !convert) {
        notify(trf("The line needs a %s file: voices/%s", utf8Of(target.extension()).c_str(), file.c_str()), true);
        return;
    }
    if (recordingOnDisk(file) == Recording::Recorded) {
        notify(trf("There is a recording already, delete it first: voices/%s", file.c_str()), true);
        return;
    }
    std::optional<std::string> bytes;
    if (convert) {
        if (std::vector<uint8_t> wav; convertToWav(pathOf(from), wav)) bytes.emplace(wav.begin(), wav.end());
    } else if (ClipInfo info; readClipInfo(from, info) && info.seconds > 0.0) {
        bytes = fileText(pathOf(from));
    }
    if (!bytes) {
        notify(trf("%s can't be read as a sound", from.c_str()), true);
        return;
    }
    if (!bytes || !writeWhole(target, *bytes)) {
        notify(trf("Cannot write %s", utf8Of(target).c_str()), true);
        return;
    }
    voiceWritten(file);
    notify(trf("Copied to voices/%s", file.c_str()));
}

// ---------------------------------------------------------------- Placeholder voices

void App::loadVoicePrograms() {
    m_voicePrograms.clear();
    if (m_userDir.empty()) return;
    if (const auto text = fileText(pathOf(m_userDir) / kVoiceProgramFile)) m_voicePrograms = readPrograms(*text);
}
const VoiceProgram* App::voiceProgram(const std::string& language) const {
    for (const VoiceProgram& p : m_voicePrograms)
        if (p.language == language && !p.program.empty()) return &p;
    return nullptr;
}

void App::queueVoice(const VoiceTask& task) {
    if (std::none_of(m_voiceQueue.begin(), m_voiceQueue.end(), [&](const VoiceTask& t) { return t.file == task.file; })) m_voiceQueue.push_back(task);
}
// Lines without a text, and those that aren't WAV files, are left out
void App::queueMissingVoices() {
    int noText = 0, noProgram = 0;
    const Placeholders made = readPlaceholders(pathOf(assetsDir()));
    for (const VoiceClip& c : voiceClips(m_file)) {
        const int at = indexOf(m_file.events, c.event);
        if (at < 0) continue;
        const EventDef& e = m_file.events[static_cast<size_t>(at)];
        for (const std::string& language : recordedLanguages()) {
            const VoiceTask t{voiceFile(c.clip, language), language, e.speaker, spokenText(piecesOf(e, m_allTexts, language))};
            if (recordingOf(pathOf(assetsDir()), made, t.file) != Recording::Missing) continue;
            if (!voiceProgram(language)) ++noProgram;
            else if (t.text.empty() || !t.file.ends_with(".wav")) ++noText;
            else queueVoice(t);
        }
    }
    if (noText) m_notices.warn(trf("%d line(s) have no text, or no .wav name: left out", noText));
    if (noProgram) {
        m_notices.warn(trf("%d line(s) are in a language without a program", noProgram));
        m_programsAsked = m_programsAsked || m_voiceQueue.empty();
    }
}

void App::stopVoices() {
    m_voiceRun.reset(); // ends the program
    m_voiceQueue.clear();
    m_voicesMade = 0;
    std::error_code ec;
    if (!m_voiceOut.empty()) std::filesystem::remove(pathOf(m_voiceOut), ec), std::filesystem::remove(pathOf(m_voiceText), ec);
    m_voiceOut.clear();
}

// One at a time. The program writes beside the settings of this tool, and only a file that can be read goes into the project
void App::updateVoices() {
    if (m_voiceRun) {
        const VoiceRun::State state = m_voiceRun->poll();
        if (state == VoiceRun::State::Running) return;
        const VoiceTask task = m_voiceQueue.front();
        std::string failed;
        ClipInfo info;
        const std::optional<std::string> bytes = state == VoiceRun::State::Done ? fileText(pathOf(m_voiceOut)) : std::nullopt;
        if (state == VoiceRun::State::TimedOut) failed = trf("it took longer than %d seconds", static_cast<int>(VoiceRun::kSeconds));
        else if (state == VoiceRun::State::Failed) failed = trf("it ended with %d", m_voiceRun->exitCode());
        else if (!bytes || !readClipInfo(m_voiceOut, info) || info.seconds <= 0.0) failed = tr("it wrote no WAV file to {out}");
        if (failed.empty()) {
            const std::filesystem::path assets = pathOf(assetsDir());
            if (recordingOnDisk(task.file) != Recording::Recorded) { // someone may have put one there meanwhile
                if (!putPlaceholder(assets, task.file, *bytes)) failed = trf("Cannot write %s", ("voices/" + task.file).c_str());
                else ++m_voicesMade, voiceWritten(task.file);
            }
        }
        if (!failed.empty()) {
            const std::string said = m_voiceRun->output();
            notify(trf("The voice program failed for %s: %s", task.file.c_str(), failed.c_str()) + (said.empty() ? "" : "\n" + said.substr(said.size() - std::min<size_t>(said.size(), 400))), true);
            stopVoices();
            return;
        }
        m_voiceRun.reset();
        m_voiceQueue.pop_front();
        if (m_voiceQueue.empty()) {
            const int made = m_voicesMade;
            stopVoices();
            if (made) notify(trf("Made %d placeholder voice(s)", made));
        }
    }
    if (m_voiceQueue.empty() || m_userDir.empty()) return;
    const VoiceTask& task = m_voiceQueue.front();
    const VoiceProgram* program = voiceProgram(task.language);
    if (!program) {
        stopVoices();
        return;
    }
    if (m_voiceOut.empty()) { // two MkAudio can run
        const std::string name = "voice-" + std::to_string(SDL_GetPerformanceCounter());
        m_voiceOut = utf8Of(pathOf(m_userDir) / (name + ".wav"));
        m_voiceText = utf8Of(pathOf(m_userDir) / (name + ".txt"));
    }
    std::error_code ec;
    std::filesystem::remove(pathOf(m_voiceOut), ec);
    std::string error;
    m_voiceRun = std::make_unique<VoiceRun>();
    if (!writeWhole(pathOf(m_voiceText), task.text)) error = trf("Cannot write %s", m_voiceText.c_str());
    else if (m_voiceRun->start(commandOf(*program, {{"text", task.text}, {"textfile", m_voiceText}, {"out", m_voiceOut}, {"lang", task.language}, {"speaker", task.speaker}}), error)) return;
    notify(trf("The voice program can't be started: %s", error.c_str()), true);
    stopVoices();
}

// Which program speaks a language. It belongs to the user, not to the project
void App::drawVoicePrograms() {
    if (std::exchange(m_programsAsked, false)) {
        m_programEdit = m_voicePrograms;
        std::vector<std::string> languages = recordedLanguages();
        if (languages.empty()) languages.push_back("en");
        for (const std::string& l : languages)
            if (std::none_of(m_programEdit->begin(), m_programEdit->end(), [&](const VoiceProgram& p) { return p.language == l; })) m_programEdit->push_back({l, {}, {"{textfile}", "{out}"}});
    }
    if (!m_programEdit) return;
    const std::string title = std::string(tr("Voice program")) + "###voiceProgram";
    if (!ImGui::IsPopupOpen("###voiceProgram")) ImGui::OpenPopup("###voiceProgram");
    const float d = form::dpi();
    const ImGuiViewport* view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(620.0f * d, view->WorkSize.x * 0.95f), std::min(480.0f * d, view->WorkSize.y * 0.9f)), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    bool wrong = false;
    ImGui::TextWrapped("%s", tr("A text-to-speech program on this computer can speak lines until they are recorded. It gets the text and writes a WAV file. MkAudio brings none along: check the license of the one you use."));
    const float buttons = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginChild("##programs", ImVec2(0.0f, -buttons))) {
        for (size_t i = 0; i < m_programEdit->size(); ++i) {
            VoiceProgram& p = (*m_programEdit)[i];
            ImGui::PushID(static_cast<int>(i));
            form::section(p.language.c_str());
            form::label(tr("Program"), tr("The whole path of its file"), form::kWide);
            char program[1024];
            std::snprintf(program, sizeof(program), "%s", p.program.c_str());
            if (ImGui::InputText("##program", program, sizeof(program))) p.program = program;
            if (const char* problem = p.program.empty() ? nullptr : programProblem(p.program)) {
                wrong = true;
                ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
                ImGui::TextWrapped("%s", tr(problem));
                ImGui::PopStyleColor();
            }
            form::label(tr("Arguments"), tr("One per line. {textfile}: a UTF-8 file with the text. {text}: the text itself, which some programs take as an option when it begins with -. {out}: the WAV file to write. {lang}, {speaker}: of the line"), form::kWide);
            std::string all;
            for (const std::string& a : p.arguments) all += (&a != p.arguments.data() ? "\n" : "") + a;
            char arguments[4096];
            std::snprintf(arguments, sizeof(arguments), "%s", all.c_str());
            if (ImGui::InputTextMultiline("##arguments", arguments, sizeof(arguments), ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 4.0f + ImGui::GetStyle().FramePadding.y * 2.0f))) {
                p.arguments.assign(1, {});
                for (const char* c = arguments; *c; ++c) {
                    if (*c == '\n') p.arguments.emplace_back();
                    else p.arguments.back() += *c;
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(m_userDir.empty() || wrong);
    const bool yes = ImGui::Button(tr("OK"));
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool no = ImGui::Button(tr("Cancel")) || mkkit::cancelPressed();
    if (yes || no) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!yes && !no) return;
    if (yes) {
        for (VoiceProgram& p : *m_programEdit) std::erase_if(p.arguments, [](const std::string& a) { return a.empty(); });
        std::erase_if(*m_programEdit, [](const VoiceProgram& p) { return p.program.empty(); });
        m_voicePrograms = std::move(*m_programEdit);
        if (!writeWhole(pathOf(m_userDir) / kVoiceProgramFile, writePrograms(m_voicePrograms))) notify(trf("Cannot write %s", utf8Of(pathOf(m_userDir) / kVoiceProgramFile).c_str()), true);
    }
    m_programEdit.reset();
}

// ---------------------------------------------------------------- The panel

void App::drawRecordings() {
    m_recordingsShown = false;
    m_voiceCell.clear();
    bool* open = m_shell.dock.panel("Recordings"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    if (!ImGui::Begin(panelTitle(kIconVolume, "Recordings").c_str(), open)) {
        ImGui::End();
        return;
    }
    m_recordingsShown = true;
    if (m_voiceScan.assets != assetsDir()) m_scanAsked = true;
    m_voicesShown = true;
    const std::vector<VoiceClip> clips = voiceClips(m_file);
    if (clips.empty()) {
        mkkit::emptyState(tr("Clips named voices/... are looked for in the folder of each language: voices/guard/hurt.wav is assets/voices/en/guard/hurt.wav."), [&] {
            if (ImGui::Button(tr("Import table..."))) askFile(FileAsk::ImportTable);
        });
        ImGui::End();
        return;
    }
    const std::vector<std::string> languages = recordedLanguages(); // a copy: a folder can be made below
    const float d = form::dpi();

    ImGui::SetNextItemWidth(160.0f * d);
    ImGui::InputTextWithHint("##filter", tr("Filter"), m_voiceFilter, sizeof(m_voiceFilter));
    ImGui::SameLine();
    const char* shows[] = {tr("All lines"), tr("Not recorded"), tr("Placeholders")};
    ImGui::SetNextItemWidth(130.0f * d);
    ImGui::Combo("##show", &m_voiceShow, shows, 3);
    form::sameLineIfFits(140.0f * d);
    if (!m_voiceQueue.empty()) {
        if (ImGui::Button(trf("Stop, %d left", static_cast<int>(m_voiceQueue.size())).c_str())) stopVoices();
    } else {
        ImGui::BeginDisabled(languages.empty() || m_userDir.empty());
        if (ImGui::Button(tr("Make placeholders"))) queueMissingVoices();
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("%s", tr("Lets your text-to-speech program speak what is missing. Set it up in Dialogue > Voice program"));
    }
    form::sameLineIfFits(140.0f * d);
    ImGui::BeginDisabled(languages.empty());
    if (ImGui::Button(tr("Export missing..."))) askFile(FileAsk::ExportMissing);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("%s", tr("A CSV table with everything that isn't recorded, for the recording session"));
    form::sameLineIfFits(120.0f * d);
    if (ImGui::Button(tr("Add language"))) ImGui::OpenPopup("##addLanguage");
    if (ImGui::BeginPopup("##addLanguage")) {
        std::string made;
        for (const std::string& l : m_languages)
            if (std::find(m_voiceLanguages.begin(), m_voiceLanguages.end(), l) == m_voiceLanguages.end() && ImGui::Selectable(l.c_str())) made = l;
        ImGui::SetNextItemWidth(120.0f * d);
        const bool enter = ImGui::InputTextWithHint("##new", tr("e.g. en"), m_newLanguage, sizeof(m_newLanguage), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SetItemTooltip("%s", tr("A short code like en, ko or pt-BR, then Enter"));
        if (enter && languageName(m_newLanguage)) made = m_newLanguage;
        if (!made.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(pathOf(assetsDir()) / "voices" / pathOf(made), ec);
            if (ec) notify(trf("Cannot write %s", ("assets/voices/" + made).c_str()), true);
            m_newLanguage[0] = 0;
            refreshVoices();
            m_scanAsked = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (m_voiceScan.assets != assetsDir()) {
        ImGui::TextDisabled("%s", tr("Reading the files..."));
        ImGui::End();
        return;
    }

    // ---- What is shown
    struct Row {
        const EventDef* e;
        const VoiceClip* clip;
        int index;
    };
    std::vector<Row> rows;
    std::vector<int> recorded(languages.size()), placeholders(languages.size());
    for (const VoiceClip& c : clips) {
        const int index = indexOf(m_file.events, c.event);
        if (index < 0) continue;
        const EventDef& e = m_file.events[static_cast<size_t>(index)];
        bool lacks = false, made = false;
        for (size_t l = 0; l < languages.size(); ++l) {
            const Recording r = recordingNow(voiceFile(c.clip, languages[l]));
            recorded[l] += r == Recording::Recorded;
            placeholders[l] += r == Recording::Placeholder;
            lacks = lacks || r != Recording::Recorded;
            made = made || r == Recording::Placeholder;
        }
        if ((m_voiceShow == 1 && !lacks) || (m_voiceShow == 2 && !made)) continue;
        if (m_voiceFilter[0] && (c.event + " " + c.clip + " " + e.speaker).find(m_voiceFilter) == std::string::npos) continue;
        rows.push_back({&e, &c, index});
    }
    for (size_t l = 0; l < languages.size(); ++l) {
        const std::string text = placeholders[l] ? trf("%s: %d of %d recorded, %d placeholders", languages[l].c_str(), recorded[l], static_cast<int>(clips.size()), placeholders[l])
                                                 : trf("%s: %d of %d recorded", languages[l].c_str(), recorded[l], static_cast<int>(clips.size()));
        if (l) form::sameLineIfFits(ImGui::CalcTextSize(text.c_str()).x);
        ImGui::TextDisabled("%s", text.c_str());
    }
    int picked = -1;
    if (ImGui::BeginTable("##recordings", 3 + static_cast<int>(languages.size()), ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupScrollFreeze(1, 1);
        ImGui::TableSetupColumn(tr("Line"), ImGuiTableColumnFlags_WidthFixed, 170.0f * d);
        ImGui::TableSetupColumn(tr("Speaker"), ImGuiTableColumnFlags_WidthFixed, 80.0f * d);
        ImGui::TableSetupColumn(tr("Text"), ImGuiTableColumnFlags_WidthFixed, 240.0f * d);
        for (const std::string& l : languages) ImGui::TableSetupColumn(l.c_str(), ImGuiTableColumnFlags_WidthFixed, 130.0f * d);
        ImGui::TableHeadersRow();
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()), ImGui::GetFrameHeight() + ImGui::GetStyle().CellPadding.y * 2.0f);
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                const Row& row = rows[static_cast<size_t>(i)];
                ImGui::PushID(row.clip->clip.c_str());
                ImGui::TableNextRow(0, ImGui::GetFrameHeight());
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                if (ImGui::Selectable(lineId(row.e->name).c_str(), m_selected == row.index)) picked = row.index;
                ImGui::SetItemTooltip("%s", row.clip->clip.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(row.e->speaker.c_str());
                ImGui::TableNextColumn();
                const std::string text = spokenText(piecesOf(*row.e, m_allTexts, m_voiceLanguage));
                form::fitText(text.c_str(), ImGui::GetContentRegionAvail().x);
                for (const std::string& language : languages) {
                    if (!ImGui::TableNextColumn()) continue;
                    const std::string file = voiceFile(row.clip->clip, language);
                    const Recording r = recordingNow(file);
                    const ImRect cell = ImGui::TableGetCellBgRect(ImGui::GetCurrentTable(), ImGui::TableGetColumnIndex());
                    if (cell.Contains(ImGui::GetIO().MousePos)) m_voiceCell = file;
                    ImGui::PushID(language.c_str());
                    if (r == Recording::Missing) {
                        ImGui::AlignTextToFramePadding();
                        ImGui::TextDisabled("%s", tr("missing"));
                        ImGui::SetItemTooltip("%s", trf("Drop the recording here. It becomes voices/%s", file.c_str()).c_str());
                    } else {
                        const VoiceFile& f = m_voiceScan.files.at(file);
                        const std::string path = utf8Of(pathOf(assetsDir()) / "voices" / pathOf(file));
                        const bool plays = m_sound.active && m_sound.kind == DeckKind::Clip && m_sound.name == path;
                        ImGui::BeginDisabled(!m_audio || !f.ok);
                        if (iconButton(plays ? kIconStop : kIconPlay, plays ? tr("Stop") : tr("Play"), true)) {
                            if (plays) m_mixer.stop(m_sound.handle);
                            else playClip(path, 0.0);
                        }
                        ImGui::EndDisabled();
                        ImGui::SameLine();
                        if (!f.ok) ImGui::TextColored(mkkit::danger(), "%s", tr("can't be read"));
                        else if (r == Recording::Placeholder) ImGui::TextColored(mkkit::warning(), "%s", trf("placeholder, %.1f s", f.seconds).c_str());
                        else ImGui::Text("%.1f s", f.seconds);
                        if (r == Recording::Placeholder && ImGui::BeginPopupContextItem("##again")) {
                            const std::string said = spokenText(piecesOf(*row.e, m_allTexts, language));
                            if (ImGui::MenuItem(tr("Speak it again"), nullptr, false, voiceProgram(language) && !said.empty())) queueVoice({file, language, row.e->speaker, said});
                            ImGui::EndPopup();
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::PopID();
            }
        }
        ImGui::EndTable();
    }
    if (picked >= 0) selectEvent(picked);
    ImGui::End();
}

} // namespace mkaudio::tool
