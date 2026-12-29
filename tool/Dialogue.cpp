// Dialogue in App (App.h): the Line section of the Event panel, the Dialogue panel that says lines, texts of the project's languages, and the table a
// writer works on. What needs no drawing is in Dialogue.h.
#include "App.h"
#include "AppShared.h"
#include "MusicEdit.h"
#include "Strings.h"

#include <mkkit/Controls.h>
#include <mkkit/Form.h>
#include <mkkit/Style.h>

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <iterator>
#include <set>
#include <utility>

namespace mkaudio::tool {
namespace form = mktool::form;
using mkkit::checkbox;

namespace {

// The words of Dialogue.h, for the translation
[[maybe_unused]] constexpr const char* kWords[] = {
    trn("no id a sound can have, left out: %s"),
    trn("the id is there twice, the first row counts: %s"),
    trn("there is no such preset, left as it was: %s"),
    trn("names use letters, digits, _ - . only, left as it was: %s"),
    trn("the condition can't be read, left as it was: %s"),
    trn("the priority isn't a number from 0 to 100, left as it was: %s"),
    trn("a clip name can't have spaces or \"..\", left as it was: %s"),
    trn("the event plays more than one clip, they stay: %s"),
    trn("a column nobody knows, left out: %s"),
    trn("the table isn't UTF-8, save it as \"CSV UTF-8\""),
    trn("line %s: a quote isn't closed"),
    trn("the table is empty"),
    trn("the table has no column \"id\""),
};

bool textField(const char* id, const char* hint, std::string& text, ImGuiInputTextFlags flags = 0) {
    char buffer[4096];
    std::snprintf(buffer, sizeof(buffer), "%s", text.c_str());
    if (!ImGui::InputTextWithHint(id, hint, buffer, sizeof(buffer), flags)) return false;
    text = buffer;
    return true;
}

bool holdsName(const std::vector<std::string>& names, const std::string& name) { return std::find(names.begin(), names.end(), name) != names.end(); }

} // namespace

// ---------------------------------------------------------------- Languages and texts

// The files, and on top of them what isn't written yet
void App::foldTexts() {
    m_allTexts = m_diskTexts;
    for (const auto& [language, texts] : m_savedTexts)
        for (const auto& [key, text] : texts) {
            if (textIn(m_texts, language, key)) continue;
            const std::optional<std::string>& before = m_textBase[language][key]; // an undo took it back
            if (before) m_allTexts[language][key] = *before;
            else m_allTexts[language].erase(key);
        }
    for (const auto& [language, texts] : m_texts)
        for (const auto& [key, text] : texts)
            if (const std::string* saved = textIn(m_savedTexts, language, key); !saved || *saved != text) m_allTexts[language][key] = text;
}

// Folders and files of the project's languages
void App::refreshVoices() {
    if (m_project.empty()) return;
    m_voicesRead = m_time;
    const std::filesystem::path assets = pathOf(assetsDir());
    m_voiceLanguages = voiceLanguages(assets);
    m_diskTexts = textsIn(assets);
    foldTexts();
    std::set<std::string> all(m_voiceLanguages.begin(), m_voiceLanguages.end());
    for (const auto& [language, texts] : m_allTexts) all.insert(language);
    m_languages.assign(all.begin(), all.end());
    const std::string fallback = fallbackOf(m_voiceLanguages);
    if (std::exchange(m_voiceFallback, fallback) != fallback) m_appliedText.clear(); // other files are heard
    if (!holdsName(m_languages, m_voiceLanguage)) setVoiceLanguage(fallbackOf(m_languages));
}

void App::setVoiceLanguage(const std::string& language) {
    m_voiceLanguage = language;
    m_appliedText.clear(); // the clips are other files now
    if (m_audio) m_mixer.setLanguage(holdsName(m_voiceLanguages, language) || m_voiceFallback.empty() ? language : m_voiceFallback); // cues fit the recording that is heard
}

// The languages, as a list to pick the one that is heard here
void App::languageCombo() {
    if (!ImGui::BeginCombo("##language", m_voiceLanguage.empty() ? "-" : m_voiceLanguage.c_str())) return;
    std::string picked;
    for (const std::string& l : m_languages)
        if (ImGui::Selectable((holdsName(m_voiceLanguages, l) ? l : l + "  " + tr("(texts only)")).c_str(), l == m_voiceLanguage)) picked = l;
    if (m_languages.empty()) ImGui::TextDisabled("%s", tr("No folder in assets/voices and no file in assets/strings yet"));
    ImGui::EndCombo();
    if (!picked.empty()) setVoiceLanguage(picked);
}

// What the file had before the first change, for an undo after saving
void App::rememberText(const std::string& language, const std::string& key) {
    if (m_textBase[language].contains(key)) return;
    const std::string* now = textIn(m_diskTexts, language, key);
    m_textBase[language][key] = now ? std::optional(*now) : std::nullopt;
}
void App::setText(const std::string& language, const std::string& key, const std::string& text) {
    const std::string stored = storedText(text);
    if (const std::string* now = textIn(m_allTexts, language, key); now && *now == stored) return; // only a space at the end was typed
    rememberText(language, key);
    m_texts[language][key] = stored;
    foldTexts();
}

std::string App::stateText() const { return writeEvents(m_file) + noteOf(m_texts); }

std::vector<std::string> App::textFiles() const {
    std::vector<std::string> out;
    std::set<std::string> languages;
    for (const Texts* t : {&m_texts, &m_savedTexts})
        for (const auto& [language, keys] : *t) languages.insert(language);
    const std::map<std::string, std::string> none;
    const auto of = [&](const Texts& t, const std::string& l) -> const std::map<std::string, std::string>& { return t.contains(l) ? t.at(l) : none; };
    for (const std::string& l : languages)
        if (of(m_texts, l) != of(m_savedTexts, l)) out.push_back(l);
    return out;
}

// Texts go into the files with Save. write false: only looks whether another program changed one of them (the dialog asks then)
bool App::saveTexts(bool write) {
    std::vector<std::string> others;
    for (const std::string& language : textFiles()) {
        const std::filesystem::path path = pathOf(assetsDir()) / "strings" / pathOf(language + ".txt");
        const std::optional<std::string> file = fileText(path);
        std::error_code ec;
        if (!file && std::filesystem::exists(path, ec)) {
            notify(trf("Cannot read %s", utf8Of(path).c_str()), true);
            return false;
        }
        const std::map<std::string, std::string> there = readTexts(file ? *file : std::string());
        std::set<std::string> keys;
        for (const Texts* t : {&m_texts, &m_savedTexts})
            if (const auto of = t->find(language); of != t->end())
                for (const auto& [key, text] : of->second) keys.insert(key);
        std::map<std::string, std::optional<std::string>> changes;
        for (const std::string& key : keys) {
            const auto now = there.find(key);
            const std::optional<std::string> has = now == there.end() ? std::nullopt : std::optional(now->second);
            const std::optional<std::string> base = m_textBase[language].try_emplace(key, has).first->second;
            const std::string *mine = textIn(m_texts, language, key), *saved = textIn(m_savedTexts, language, key);
            const std::optional<std::string> want = mine ? std::optional(*mine) : base, before = saved ? std::optional(*saved) : base;
            if (want == has || want == before) continue;
            if (has != before) others.push_back(language + ": " + key);
            changes[key] = want;
        }
        if (write && !changes.empty() && !writeWhole(path, withTexts(file ? *file : std::string(), changes))) {
            notify(trf("Cannot write %s", utf8Of(path).c_str()), true);
            return false;
        }
    }
    if (!write) {
        m_textsAsked = std::move(others);
        return m_textsAsked.empty();
    }
    m_savedTexts = m_texts;
    refreshVoices();
    return true;
}

// Another program changed texts this one wants to write
void App::drawTextsDialog() {
    if (m_textsAsked.empty()) return;
    const std::string title = std::string(tr("Texts were changed by another program")) + "###textsAsk";
    if (!ImGui::IsPopupOpen("###textsAsk")) ImGui::OpenPopup("###textsAsk");
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted(tr("These lines in assets/strings have another text now:"));
    for (size_t i = 0; i < std::min<size_t>(m_textsAsked.size(), 10); ++i) ImGui::BulletText("%s", m_textsAsked[i].c_str());
    if (m_textsAsked.size() > 10) ImGui::TextDisabled("%s", trf("and %d more", static_cast<int>(m_textsAsked.size()) - 10).c_str());
    const bool mine = ImGui::Button(tr("Write the texts from here"));
    ImGui::SameLine();
    const bool theirs = ImGui::Button(tr("Keep those in the files"));
    ImGui::SameLine();
    const bool cancel = ImGui::Button(tr("Cancel")) || mkkit::cancelPressed();
    if (mine || theirs || cancel) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!mine && !theirs && !cancel) return;
    const std::vector<std::string> asked = std::exchange(m_textsAsked, {});
    if (theirs) {
        const Texts files = textsIn(pathOf(assetsDir()));
        for (const std::string& line : asked) { // "language: key"
            const size_t at = line.find(": ");
            const std::string language = line.substr(0, at), key = line.substr(at + 2);
            const std::string* has = textIn(files, language, key);
            m_textBase[language][key] = has ? std::optional(*has) : std::nullopt;
            for (Texts* t : {&m_texts, &m_savedTexts})
                if (const auto of = t->find(language); of != t->end()) {
                    of->second.erase(key);
                    if (of->second.empty()) t->erase(of);
                }
        }
        foldTexts();
    }
    if (mine || theirs) {
        save(true);
    } else {
        m_quitAsked = false;
        m_nextProject.clear();
    }
}

// ---------------------------------------------------------------- The Line section of the Event panel

void App::drawLine(EventDef& e) {
    std::string about;
    for (const std::string* s : {&e.dialogue, &e.speaker, &e.subtitle})
        if (!s->empty()) about += (about.empty() ? "" : ", ") + *s;
    const auto cueText = [](const EventDef& d) {
        std::string text;
        for (const Cue& c : d.cues) text += secondsText(c.seconds) + " " + c.key + " " + c.language + "\n";
        return text;
    };
    const bool ownIf = m_base && conditionsText(m_base->conditions) != conditionsText(e.conditions), ownCues = m_base && cueText(*m_base) != cueText(e);
    bool shown = false;
    {
        const OwnFont font(ownIf || ownCues || own(e, &EventDef::subtitle, &EventDef::subtitleSeconds, &EventDef::lineWait) || own(e, &EventDef::dialogue, &EventDef::speaker, &EventDef::mouth));
        shown = form::foldSection(tr("Subtitle and dialogue"), about.empty() ? tr("none") : about.c_str());
    }
    if (!shown) return;
    m_voicesShown = true;
    ImGui::PushID("line");
    const float square = ImGui::GetFrameHeight(), gap = ImGui::GetStyle().ItemInnerSpacing.x;
    const auto word = [&](const char* id, const char* hint, std::string& value, const std::vector<std::string>& known) {
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(std::max(ImGui::CalcItemWidth() - square - gap, 40.0f));
        std::string next = value;
        if (textField("##text", hint, next) && (next.empty() || validName(next))) value = next;
        ImGui::SameLine(0.0f, gap);
        if (ImGui::BeginCombo("##known", nullptr, ImGuiComboFlags_NoPreview)) {
            if (ImGui::Selectable(tr("(none)"), value.empty())) value.clear();
            for (const std::string& k : known)
                if (ImGui::Selectable(k.c_str(), k == value)) value = k;
            ImGui::EndCombo();
        }
        ImGui::PopID();
    };
    setting(e, tr("Dialogue"), tr("Code says say(\"greet\") and hears one of the events with this dialogue: of those whose conditions are true, the one with the most"), &EventDef::dialogue);
    word("dialogue", tr("e.g. greet"), e.dialogue, dialoguesOf(m_file));
    setting(e, tr("Speaker"), tr("Who says it: a condition like the others, and shown with the subtitle. Empty: anyone"), &EventDef::speaker);
    word("speaker", tr("anyone"), e.speaker, speakersOf(m_file));

    // ---- The condition as text, taken over while it can be read
    bool back = false;
    settingLabel(tr("Condition"), tr("All of it has to be true: health < 0.3 and situation = combat. Empty: always"), ownIf, back);
    if (back) e.conditions = m_base->conditions;
    const std::string of = (presetShown() ? "preset/" : "event/") + e.name;
    if (back || m_ifFor != of || (!m_ifHeld && m_ifParsed != conditionsText(e.conditions))) {
        m_ifFor = of;
        m_ifText = m_ifParsed = conditionsText(e.conditions);
        m_ifError.clear();
    }
    ImGui::SetNextItemWidth(std::max(ImGui::CalcItemWidth() - square - gap, 40.0f));
    const bool wrong = !m_ifError.empty();
    if (wrong) ImGui::PushStyleColor(ImGuiCol_Text, mkkit::danger());
    if (textField("##if", tr("always"), m_ifText)) {
        std::vector<ConditionDef> read;
        m_ifError.clear();
        if (trimmed(m_ifText).empty() || parseConditions(m_ifText, read, m_ifError)) {
            e.conditions = std::move(read);
            m_ifParsed = conditionsText(e.conditions);
        } else if (m_ifError.empty()) {
            m_ifError = tr("PARAMETER = VALUE, more of them joined with \"and\"");
        }
    }
    if (wrong) ImGui::PopStyleColor();
    m_ifHeld = ImGui::IsItemActive() || !m_ifError.empty();
    if (!m_ifError.empty()) ImGui::SetItemTooltip("%s", trf("Can't be read, the last one that could is used: %s", m_ifError.c_str()).c_str());
    ImGui::SameLine(0.0f, gap);
    if (iconButton(kIconAdd, tr("Add a condition"))) ImGui::OpenPopup("##addIf");
    if (ImGui::BeginPopup("##addIf")) {
        const std::vector<ParamDef> known = lineParams({});
        const auto add = [&](ConditionDef c) {
            e.conditions.push_back(std::move(c));
            m_ifHeld = false;
            m_ifFor.clear(); // the text again
        };
        for (const ParamDef& p : known) {
            if (p.states.empty()) {
                if (ImGui::MenuItem(p.name.c_str())) add(newCondition(p));
            } else if (ImGui::BeginMenu(p.name.c_str())) {
                for (const ParamState& s : p.states)
                    if (ImGui::MenuItem(s.name.c_str())) {
                        ConditionDef c;
                        c.param = p.name;
                        c.value = s.name;
                        add(std::move(c));
                    }
                ImGui::EndMenu();
            }
        }
        if (known.empty()) ImGui::TextDisabled("%s", tr("No line has a parameter yet: add one in Parameters, or write its name"));
        ImGui::EndPopup();
    }

    // ---- Subtitles. The texts are those of the language that is heard
    setting(e, tr("String key"), tr("Of the subtitle, in assets/strings/<language>.txt"), &EventDef::subtitle);
    std::string key = e.subtitle;
    if (textField("##subtitle", tr("e.g. sub.door"), key) && (key.empty() || textKey(key))) e.subtitle = key;
    if (!m_languages.empty()) {
        form::label(tr("Preview language"), tr("Which recordings and texts are heard and shown here. The game has its own setting"));
        languageCombo();
    }
    const auto textRow = [&](const char* id, const std::string& ofKey) {
        const std::string* now = textIn(m_allTexts, m_voiceLanguage, ofKey);
        std::string text = now ? escapedText(*now) : std::string();
        const bool changed = textField(id, trf("no text in %s", m_voiceLanguage.c_str()).c_str(), text);
        ImGui::SetItemTooltip("%s", tr("Written into assets/strings with Save. \\n is a new line"));
        if (changed) setText(m_voiceLanguage, ofKey, plainText(text));
    };
    if (!m_voiceLanguage.empty() && !e.subtitle.empty()) {
        form::label(tr("Text"), nullptr, form::kWide);
        textRow("##line", e.subtitle);
    }
    if (!e.subtitle.empty()) {
        setting(e, tr("Shown for"), nullptr, &EventDef::subtitleSeconds);
        ImGui::DragFloat("##shownFor", &e.subtitleSeconds, 0.05f, 0.2f, 30.0f, "%.1f s");
        ImGui::SetItemTooltip("%s", tr("A line played with say() shows it for as long as the line lasts"));
    }

    // ---- Later subtitles of a long line, by the seconds of its clip. They are flags on the large waveform too
    settingLabel(tr("Later subtitles"), tr("From a second of the clip on another text is shown. Drag its flag on the waveform"), ownCues, back);
    if (back) e.cues = m_base->cues;
    if (ImGui::Button(tr("Add at the playhead"))) addCue(e, m_sound.active && !m_sound.waiting ? static_cast<float>(m_sound.at) : e.cues.empty() ? 1.0f : e.cues.back().seconds + 1.0f);
    int removed = -1;
    bool split = false;
    for (const int i : cuesOf(e, m_voiceLanguage)) {
        Cue& c = e.cues[static_cast<size_t>(i)];
        ImGui::PushID(i);
        ImGui::SetNextItemWidth(70.0f * form::dpi());
        if (ImGui::DragFloat("##at", &c.seconds, 0.01f, 0.0f, 600.0f, "%.2f s", ImGuiSliderFlags_AlwaysClamp)) dragged(c.seconds, 10.0f);
        ImGui::SameLine();
        bool shows = c.key != "-";
        if (checkbox("##shows", &shows)) c.key = shows ? freeCueKey(e) : "-";
        ImGui::SetItemTooltip("%s", tr("Off: no subtitle from here on"));
        if (m_languages.size() > 1) {
            const bool all = c.language.empty();
            ImGui::SameLine();
            if (ImGui::Button(all ? tr("all") : c.language.c_str())) {
                if (all) split = true;
                else c.language.clear();
            }
            ImGui::SetItemTooltip("%s", all ? tr("The same times in every language. A click gives this language its own") : tr("For this language only. A click makes it count for all without their own"));
        }
        ImGui::SameLine();
        if (iconButton(kIconRemove, tr("Remove"), true)) removed = i;
        if (shows && c.key != "-" && !m_voiceLanguage.empty()) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            textRow("##text", c.key);
        }
        ImGui::PopID();
    }
    if (split) { // the language gets a copy of the common ones, to have times of its own
        const std::vector<Cue> all = e.cues;
        for (Cue c : all) {
            if (!c.language.empty()) continue;
            c.language = m_voiceLanguage;
            e.cues.push_back(std::move(c));
        }
    }
    if (removed >= 0) e.cues.erase(e.cues.begin() + removed);

    setting(e, tr("Line waits up to"), tr("With say(\"name\") lines play one after another, the higher priority first. One that waits longer than this is dropped."), &EventDef::lineWait);
    ImGui::DragFloat("##lineWait", &e.lineWait, 0.05f, 0.0f, 120.0f, "%.1f s", ImGuiSliderFlags_AlwaysClamp);
    setting(e, tr("Mouth value"), tr("Measures how loud the voice is now and which vowel it says, for a mouth: how far it opens (mouth, mouthOf) and the shape of the lips (mouthShape, mouthShapeOf). Works with any language."), &EventDef::mouth);
    checkbox("##mouth", &e.mouth);
    ImGui::PopID();
}

std::string App::freeCueKey(const EventDef& e) const {
    const std::string base = e.subtitle.empty() ? lineKey(e.name) : e.subtitle;
    const KeyOwners owners = keyOwners(m_file);
    for (int n = 2;; ++n) {
        const std::string key = partKey(owners, base, e.name, n);
        if (std::none_of(e.cues.begin(), e.cues.end(), [&](const Cue& c) { return c.key == key; })) return key;
    }
}
void App::addCue(EventDef& e, float seconds) const {
    Cue c;
    c.seconds = std::max(milliseconds(seconds), 0.0f);
    c.key = freeCueKey(e);
    if (std::any_of(e.cues.begin(), e.cues.end(), [&](const Cue& o) { return !m_voiceLanguage.empty() && o.language == m_voiceLanguage; })) c.language = m_voiceLanguage;
    e.cues.push_back(std::move(c));
}

// Parameters lines can ask for: those the conditions of one dialogue name, or (empty) all that lines declare or name
std::vector<ParamDef> App::lineParams(const std::string& dialogue) const {
    std::vector<ParamDef> out;
    const auto place = [&](const std::string& name) { return std::find_if(out.begin(), out.end(), [&](const ParamDef& o) { return o.name == name; }); };
    for (const EventDef& e : m_file.events) {
        if (dialogue.empty() ? !isLine(e) : e.dialogue != dialogue) continue;
        for (const ParamDef& p : e.params) {
            if (!dialogue.empty() && std::none_of(e.conditions.begin(), e.conditions.end(), [&](const ConditionDef& c) { return c.param == p.name; })) continue;
            if (const auto at = place(p.name); at == out.end()) out.push_back(p);
            else if (at->states.size() < p.states.size()) *at = p;
        }
        for (const ConditionDef& c : e.conditions) { // one that no line declares is a global parameter, or one the game gives
            auto at = place(c.param);
            if (at == out.end()) {
                ParamDef p;
                p.name = c.param;
                at = out.insert(out.end(), std::move(p));
            }
            if (!numberIn(c.value) && std::none_of(at->states.begin(), at->states.end(), [&](const ParamState& s) { return s.name == c.value; })) {
                ParamState s;
                s.name = c.value;
                at->states.push_back(std::move(s));
            }
        }
    }
    return out;
}

// ---------------------------------------------------------------- The Dialogue panel: what the game would hear

// To every running game that is ticked. false: none took it, and a notice says why
bool App::postToGames(const char* route, const std::string& body) {
    int sent = 0;
    std::string refused;
    for (size_t i = 0; i < m_live.size(); ++i) {
        if (!m_liveOn[i]) continue;
        const HttpResult r = request(m_live[i], "POST", route, body);
        if (r.status == 200) {
            ++sent;
        } else if (r.status) {
            Json answer;
            Json::parse(r.body, answer);
            refused = answer["error"].str();
        }
    }
    if (!sent) notify(refused.empty() ? std::string(tr("No running game answered (is it a development build of this project?)")) : trf("The game says: %s", refused.substr(0, 200).c_str()), true);
    return sent > 0;
}

void App::sayDialogue(bool inGame) {
    if (inGame) {
        std::string body = "event=" + urlEncode(m_sayDialogue);
        if (!m_saySpeaker.empty()) body += "&p.speaker=" + urlEncode(m_saySpeaker);
        for (const auto& [name, value] : m_sayGiven)
            if (!value.empty()) body += "&p." + urlEncode(name) + "=" + urlEncode(value);
        postToGames("audio/say", body);
        return;
    }
    if (!m_audio) return;
    Param p[16]; // a list in code has a fixed length: an empty name is no parameter
    std::fill(std::begin(p), std::end(p), Param{"", 0.0f});
    size_t n = 0;
    if (!m_saySpeaker.empty()) p[n++] = stateParam("speaker", m_saySpeaker.c_str());
    for (const auto& [name, value] : m_sayGiven) {
        if (value.empty() || n >= std::size(p)) continue;
        const std::optional<float> number = numberIn(value);
        p[n++] = number ? Param{name.c_str(), *number} : stateParam(name.c_str(), value.c_str());
    }
    m_mixer.say2D(m_sayDialogue, {p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13], p[14], p[15]});
}

void App::drawDialogue() {
    bool* open = m_shell.dock.panel("Dialogue"); // nullptr: closed
    if (!open) return;
    dockWithEvent();
    if (!ImGui::Begin(panelTitle(kIconPreview, "Dialogue").c_str(), open)) {
        ImGui::End();
        return;
    }
    m_voicesShown = true;
    const std::vector<std::string> all = dialoguesOf(m_file);
    if (all.empty()) {
        mkkit::emptyState(tr("Events with the same dialogue are the lines of one situation: say(\"greet\") picks the one whose conditions fit best."), [&] {
            if (ImGui::Button(tr("Import table..."))) askFile(FileAsk::ImportTable);
        });
        ImGui::End();
        return;
    }
    if (!holdsName(all, m_sayDialogue)) {
        m_sayDialogue = all.front();
        m_sayGiven.clear();
    }
    form::label(tr("Preview language"), tr("Which recordings and texts are heard and shown here. The game has its own setting"));
    languageCombo();
    form::label(tr("Dialogue"));
    if (ImGui::BeginCombo("##dialogue", m_sayDialogue.c_str())) {
        for (const std::string& name : all)
            if (ImGui::Selectable(name.c_str(), name == m_sayDialogue) && name != m_sayDialogue) {
                m_sayDialogue = name;
                m_sayGiven.clear();
            }
        ImGui::EndCombo();
    }
    form::label(tr("Speaker"));
    if (ImGui::BeginCombo("##speaker", m_saySpeaker.empty() ? tr("anyone") : m_saySpeaker.c_str())) {
        if (ImGui::Selectable(tr("anyone"), m_saySpeaker.empty())) m_saySpeaker.clear();
        for (const std::string& name : speakersOf(m_file))
            if (ImGui::Selectable(name.c_str(), name == m_saySpeaker)) m_saySpeaker = name;
        ImGui::EndCombo();
    }
    ImGui::PushID("given");
    for (const ParamDef& p : lineParams(m_sayDialogue)) {
        std::string& value = m_sayGiven[p.name];
        form::label(p.name.c_str(), tr("What the game gives with say. Not given: the default of the line, else the global value"));
        ImGui::PushID(p.name.c_str());
        if (p.states.empty()) {
            textField("##value", tr("not given"), value, ImGuiInputTextFlags_CharsScientific);
        } else if (ImGui::BeginCombo("##value", value.empty() ? tr("not given") : value.c_str())) {
            if (ImGui::Selectable(tr("not given"), value.empty())) value.clear();
            for (const ParamState& s : p.states)
                if (ImGui::Selectable(s.name.c_str(), s.name == value)) value = s.name;
            ImGui::EndCombo();
        }
        ImGui::PopID();
    }
    ImGui::PopID();

    form::label("");
    ImGui::BeginDisabled(!m_audio);
    if (ImGui::Button(tr("Say"))) sayDialogue(false);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(m_live.empty());
    if (ImGui::Button(tr("Say in the game"))) sayDialogue(true);
    ImGui::SetItemTooltip("%s", tr("With the lines the game has: save first"));
    ImGui::SameLine();
    if (ImGui::Button(tr("Use this language in the game")) && postToGames("audio/language", "language=" + urlEncode(m_voiceLanguage))) notify(trf("The game speaks %s until it is set again", m_voiceLanguage.c_str()));
    ImGui::EndDisabled();
    if (indexOf(m_file.events, m_sayDialogue) >= 0) ImGui::TextWrapped("%s", tr("An event has this name too: say plays that one."));

    // ---- What is said now
    std::vector<LineInfo> lines;
    m_mixer.lines(lines);
    for (const LineInfo& l : lines) {
        if (!l.playing) continue;
        ImGui::TextUnformatted((l.speaker.empty() ? l.event : l.speaker + ": " + l.event).c_str());
        if (l.speaker.empty()) continue;
        ImGui::SameLine();
        ImGui::ProgressBar(m_mixer.mouthOf(l.speaker), ImVec2(80.0f * form::dpi(), ImGui::GetTextLineHeight()), "");
        ImGui::SetItemTooltip("%s", tr("Mouth value"));
        const MouthShape shape = m_mixer.mouthShapeOf(l.speaker);
        const float vowels[] = {shape.a, shape.i, shape.u, shape.e, shape.o};
        const float* const most = std::max_element(std::begin(vowels), std::end(vowels));
        if (*most <= 0.1f) continue;
        ImGui::SameLine();
        ImGui::TextUnformatted(&"aiueo"[most - vowels], &"aiueo"[most - vowels] + 1);
    }
    for (const Subtitle& s : m_mixer.subtitles()) {
        const std::string* text = textIn(m_allTexts, m_voiceLanguage, s.key);
        ImGui::TextWrapped("%s", text ? text->c_str() : s.key.c_str());
    }

    // ---- The lines, and why one isn't picked
    form::section(tr("Lines"));
    const std::vector<Candidate> candidates = candidatesOf(m_file, m_sayDialogue, m_saySpeaker, m_sayGiven, [&](const std::string& name) -> std::optional<float> {
        const auto at = m_musicParams.find(name);
        return at == m_musicParams.end() ? std::nullopt : std::optional<float>(at->second);
    });
    const auto best = std::count_if(candidates.begin(), candidates.end(), [](const Candidate& c) { return c.best; });
    if (!best) ImGui::TextDisabled("%s", tr("No line fits: nothing is said."));
    else if (best > 1) ImGui::TextDisabled("%s", trf("%d lines fit equally: each is said once before one comes again.", static_cast<int>(best)).c_str());
    if (ImGui::BeginTable("##candidates", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_NoSavedSettings)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        for (const char* title : {tr("Line"), tr("Condition"), tr("Result")}) ImGui::TableSetupColumn(title, ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (const Candidate& c : candidates) {
            const int at = indexOf(m_file.events, c.event);
            if (at < 0) continue;
            const EventDef& e = m_file.events[static_cast<size_t>(at)];
            ImGui::PushID(at);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(c.event.c_str(), m_selected == at, ImGuiSelectableFlags_SpanAllColumns)) selectEvent(at);
            if (const std::string said = spokenText(piecesOf(e, m_allTexts, m_voiceLanguage)); !said.empty()) ImGui::SetItemTooltip("%s", said.c_str());
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(((e.speaker.empty() ? "" : e.speaker + (e.conditions.empty() ? "" : ", ")) + conditionsText(e.conditions)).c_str());
            ImGui::TableNextColumn();
            if (c.best) ImGui::TextColored(mkkit::good(), "%s", tr("is said"));
            else if (c.fits) ImGui::TextDisabled("%s", tr("fits, but another one has more conditions"));
            else ImGui::TextDisabled("%s", trf("not true: %s", c.why.c_str()).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::End();
}

// ---------------------------------------------------------------- The table

template <App::FileAsk What>
static void SDLCALL tookAnswer(void* user, const char* const* files, int) {
    if (files && files[0]) static_cast<App*>(user)->answerFile(What, files[0]);
}
// From another thread
void App::answerFile(FileAsk what, const std::string& path) {
    std::lock_guard<std::mutex> lock(m_pendingMutex);
    m_pendingFiles.emplace_back(what, path);
}
void App::askFile(FileAsk what) {
    if (m_project.empty()) return;
    static const SDL_DialogFileFilter filters[] = {{"CSV", "csv;tsv;txt"}};
    static const SDL_DialogFileFilter sounds[] = {{"WAV", "wav"}};
    static const SDL_DialogFileFilter sessions[] = {{"MKAS", "mkas"}};
    SDL_Window* parent = static_cast<SDL_Window*>(window);
    switch (what) {
    case FileAsk::ImportTable: SDL_ShowOpenFileDialog(tookAnswer<FileAsk::ImportTable>, this, parent, filters, 1, nullptr, false); break;
    case FileAsk::ExportTable: SDL_ShowSaveFileDialog(tookAnswer<FileAsk::ExportTable>, this, parent, filters, 1, "dialogue.csv"); break;
    case FileAsk::ExportMissing: SDL_ShowSaveFileDialog(tookAnswer<FileAsk::ExportMissing>, this, parent, filters, 1, "missing.csv"); break;
    case FileAsk::OpenSession: SDL_ShowOpenFileDialog(tookAnswer<FileAsk::OpenSession>, this, parent, sessions, 1, nullptr, false); break;
    case FileAsk::SaveSession: SDL_ShowSaveFileDialog(tookAnswer<FileAsk::SaveSession>, this, parent, sessions, 1, "session.mkas"); break;
    case FileAsk::RenderSynth: SDL_ShowSaveFileDialog(tookAnswer<FileAsk::RenderSynth>, this, parent, sounds, 1, m_synthOut.file.c_str()); break;
    }
}

void App::tookFile(FileAsk what, const std::string& path) {
    if (m_project.empty()) return;
    if (what == FileAsk::OpenSession || what == FileAsk::SaveSession) {
        tookSession(what, path);
        return;
    }
    if (what == FileAsk::RenderSynth) {
        tookSynth(path);
        return;
    }
    refreshVoices();
    if (what == FileAsk::ImportTable) {
        const std::optional<std::string> text = fileText(pathOf(path));
        if (!text) {
            notify(trf("Cannot read %s", path.c_str()), true);
            return;
        }
        Table table;
        std::vector<TableNote> notes;
        std::string error;
        if (!readTable(*text, table, notes, error)) {
            const TableNote why = tableError(error);
            notify(trf("Nothing was imported: %s", (*why.text ? trf(why.text, why.detail.c_str()) : std::string(tr(error.c_str()))).c_str()), true);
            return;
        }
        m_importTable = std::move(table);
        m_importNotes = std::move(notes);
        m_import.reset();
        planAgain();
        if (m_import->changes.empty() && m_import->notes.empty()) {
            notify(tr("The table has nothing new"));
            m_import.reset();
        }
        return;
    }
    const std::vector<std::vector<std::string>> rows = what == FileAsk::ExportTable ? tableOf(m_file, m_allTexts, m_languages) : missingTable();
    std::filesystem::path target = pathOf(path);
    if (!target.has_extension()) target += ".csv";
    if (writeWhole(target, csvText(rows))) notify(trf("Wrote %d row(s) to %s", static_cast<int>(rows.size()) - 1, utf8Of(target).c_str()));
    else notify(trf("Cannot write %s", utf8Of(target).c_str()), true);
}

// What the open table changes in the events as they are now. Ticks stay
void App::planAgain() {
    ImportPlan plan = planImport(m_file, m_allTexts, m_importTable);
    plan.notes.insert(plan.notes.begin(), m_importNotes.begin(), m_importNotes.end());
    if (m_import)
        for (LineChange& c : plan.changes)
            for (const LineChange& old : m_import->changes)
                if (old.event == c.event && old.kind == c.kind) c.take = old.take;
    m_import = std::move(plan);
    m_importState = stateText();
}

// New, changed and gone lines, before anything is changed
void App::drawImportDialog() {
    if (!m_import) return;
    ImportPlan& plan = *m_import;
    const float d = form::dpi();
    const std::string title = std::string(tr("Import table")) + "###import";
    if (!ImGui::IsPopupOpen("###import")) ImGui::OpenPopup("###import");
    const ImGuiViewport* view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(820.0f * d, view->WorkSize.x * 0.95f), std::min(560.0f * d, view->WorkSize.y * 0.9f)), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    int counts[3] = {}, taken = 0;
    for (const LineChange& c : plan.changes) {
        ++counts[static_cast<int>(c.kind)];
        taken += c.take;
    }
    ImGui::TextUnformatted(trf("%d new, %d changed, %d gone from the table", counts[0], counts[1], counts[2]).c_str());
    if (counts[2]) ImGui::TextDisabled("%s", tr("Lines that are gone stay unless you tick them."));
    const float buttons = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
    if (ImGui::BeginTable("##changes", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_NoSavedSettings, ImVec2(0.0f, -buttons))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("##take", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn(tr("Line"), ImGuiTableColumnFlags_WidthFixed, 170.0f * d);
        ImGui::TableSetupColumn("##kind", ImGuiTableColumnFlags_WidthFixed, 80.0f * d);
        ImGui::TableSetupColumn(tr("What changes"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        const auto warn = [&](const TableNote& n) {
            ImGui::PushStyleColor(ImGuiCol_Text, mkkit::warning());
            ImGui::TextWrapped("%s", trf(n.text, n.detail.c_str()).c_str());
            ImGui::PopStyleColor();
        };
        for (const TableNote& n : plan.notes) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(3);
            warn(n);
        }
        for (size_t i = 0; i < plan.changes.size(); ++i) {
            LineChange& c = plan.changes[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            checkbox("##take", &c.take);
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(c.id.c_str());
            ImGui::TableNextColumn();
            if (c.kind == LineEdit::New) ImGui::TextColored(mkkit::good(), "%s", tr("New"));
            else if (c.kind == LineEdit::Changed) ImGui::TextUnformatted(tr("Changed"));
            else ImGui::TextColored(mkkit::danger(), "%s", c.take ? tr("Deleted") : tr("Gone"));
            ImGui::TableNextColumn();
            for (const LineChange::Field& f : c.fields) {
                if (c.kind == LineEdit::New || f.was.empty()) ImGui::TextWrapped("%s: %s", f.name.c_str(), f.is.c_str());
                else ImGui::TextWrapped("%s: %s  >  %s", f.name.c_str(), f.was.c_str(), f.is.empty() ? "-" : f.is.c_str());
            }
            for (const TableNote& n : c.notes) warn(n);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::BeginDisabled(!taken);
    const bool yes = ImGui::Button(trf("Import %d", taken).c_str());
    ImGui::EndDisabled();
    ImGui::SameLine();
    const bool no = ImGui::Button(tr("Cancel")) || mkkit::cancelPressed();
    if (yes || no) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    if (!yes && !no) return;
    if (yes && stateText() != m_importState) { // the plan holds whole events: older ones would go over newer
        planAgain();
        m_notices.warn(tr("The project changed meanwhile: look at the list again"));
        return;
    }
    const ImportPlan done = std::move(plan);
    m_import.reset();
    if (!yes) return;
    for (const LineChange& c : done.changes)
        if (c.take)
            for (const auto& [language, texts] : c.texts)
                for (const auto& [key, text] : texts) rememberText(language, key);
    const Shown shown = shownNow();
    applyImport(m_file, m_texts, done);
    showAgain(shown);
    refreshVoices();
    notify(trf("Imported %d line(s). Save writes the events and the texts", taken));
}

} // namespace mkaudio::tool
