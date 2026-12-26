#pragma once

// Dialogue without any drawing: texts of assets/strings, the table a writer works on, recordings by language, and which line `say` picks.
#include "MusicEdit.h" // conditionText
#include "Shorthand.h"
#include "mkaudio/Check.h"
#include "mkaudio/Csv.h"
#include "mkaudio/Events.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// language -> key -> text
using Texts = std::map<std::string, std::map<std::string, std::string>>;

inline constexpr std::string_view kVoices = "voices/";
inline bool isVoice(std::string_view clip) { return clip.substr(0, kVoices.size()) == kVoices; }

inline std::filesystem::path utf8Path(std::string_view text) { return std::filesystem::path(std::u8string(text.begin(), text.end())); }
inline std::string utf8Text(const std::filesystem::path& p) {
    const std::u8string s = p.generic_u8string();
    return std::string(s.begin(), s.end());
}
inline std::optional<std::string> fileText(const std::filesystem::path& file) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) return std::nullopt;
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
// Written beside it first, so a full disk doesn't leave half
inline bool writeWhole(const std::filesystem::path& file, std::string_view text) {
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    std::filesystem::path next = file;
    next += ".new";
    {
        std::ofstream out(next, std::ios::binary | std::ios::trunc);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        if (!out) return false;
    }
    std::filesystem::rename(next, file, ec);
    if (!ec) return true;
    std::error_code gone;
    std::filesystem::remove(next, gone);
    return false;
}

// ---------------------------------------------------------------- Languages

// "ko", "en", "pt-BR": the engine takes the same folders for languages, so voices/guard stays a folder of clips
inline bool languageName(std::string_view s) {
    size_t small = 0;
    while (small < s.size() && s[small] >= 'a' && s[small] <= 'z') ++small;
    if (small < 2 || small > 3 || (small < s.size() && s[small] != '-') || s.back() == '-') return false;
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c) || c == '-'; });
}
inline std::vector<std::string> voiceLanguages(const std::filesystem::path& assets) {
    std::vector<std::string> out;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(assets / "voices", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::error_code is;
        if (const std::string name = utf8Text(it->path().filename()); it->is_directory(is) && languageName(name)) out.push_back(name);
    }
    std::sort(out.begin(), out.end());
    return out;
}
// The file of a clip: in the language, then in the other one, then as it is written, then in any language
inline std::string resolveVoice(const std::filesystem::path& assets, const std::string& name, const std::string& language, const std::string& fallback) {
    const auto file = [&](const std::string& at) {
        std::error_code ec;
        const std::filesystem::path p = assets / utf8Path(at);
        if (!std::filesystem::is_regular_file(p, ec)) return std::string();
        const std::u8string s = p.u8string();
        return std::string(s.begin(), s.end());
    };
    if (!isVoice(name)) return file(name);
    for (const std::string* l : {&language, &fallback})
        if (!l->empty())
            if (std::string found = file(voicePath(name, *l)); !found.empty()) return found;
    if (std::string found = file(name); !found.empty()) return found;
    for (const std::string& l : voiceLanguages(assets))
        if (std::string found = file(voicePath(name, l)); !found.empty()) return found;
    return {};
}
// The language of a file resolveVoice found, by its folder. Empty: it is the same in all of them
inline std::string spokenIn(const std::filesystem::path& assets, const std::string& file) {
    const std::string name = utf8Text(utf8Path(file).lexically_relative(assets));
    if (!isVoice(name)) return {};
    const size_t end = name.find('/', kVoices.size());
    const std::string language = end == std::string::npos ? std::string() : name.substr(kVoices.size(), end - kVoices.size());
    return languageName(language) ? language : std::string();
}
// "voices/en/guard/hurt.wav" is "voices/guard/hurt.wav" in an event
inline std::string withoutLanguage(const std::string& name) {
    if (!isVoice(name)) return name;
    const size_t end = name.find('/', kVoices.size());
    return end == std::string::npos || !languageName(std::string_view(name).substr(kVoices.size(), end - kVoices.size())) ? name : std::string(kVoices) + name.substr(end + 1);
}
// What is heard where a language has no recording: English, else the first
inline std::string fallbackOf(const std::vector<std::string>& languages) {
    if (languages.empty()) return {};
    return std::find(languages.begin(), languages.end(), "en") != languages.end() ? std::string("en") : languages.front();
}

// ---------------------------------------------------------------- assets/strings/<language>.txt ("key = text", module-loc)

inline std::string escapedText(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '\n') out += "\\n";
        else if (c == '\\') out += "\\\\";
        else if (c != '\r') out += c;
    }
    return out;
}
inline std::string plainText(std::string_view text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const bool pair = text[i] == '\\' && i + 1 < text.size() && (text[i + 1] == 'n' || text[i + 1] == '\\');
        out += pair ? (text[i + 1] == 'n' ? '\n' : '\\') : text[i];
        i += pair;
    }
    return out;
}
inline std::string_view trimmed(std::string_view s) {
    const size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
    return a == std::string_view::npos ? std::string_view() : s.substr(a, b + 1 - a);
}
// As it comes back from such a file: without spaces at its ends and without \r. Another form would look like a change by another program
inline std::string storedText(std::string_view text) {
    const std::string line = escapedText(text);
    return plainText(trimmed(line));
}
// What the game takes as a key (module-loc)
inline bool textKey(std::string_view s) {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    return !s.empty() && letter(s[0]) && std::all_of(s.begin(), s.end(), [&](char c) { return letter(c) || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'; });
}
// The key of a line of such a file, empty: a comment or something else
inline std::string_view keyOf(std::string_view line) {
    if (line.substr(0, 3) == "\xEF\xBB\xBF") line.remove_prefix(3);
    line = trimmed(line);
    const size_t eq = line.find('=');
    return line.empty() || line[0] == '#' || line[0] == '@' || eq == std::string_view::npos ? std::string_view() : trimmed(line.substr(0, eq));
}
template <class Visit> // (line with its end, line without)
void eachLine(std::string_view text, const Visit& visit) {
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        visit(text.substr(at, std::min(end + 1, text.size()) - at), text.substr(at, end - at));
        at = end + 1;
    }
}
inline std::map<std::string, std::string> readTexts(std::string_view text) {
    std::map<std::string, std::string> out;
    eachLine(text, [&](std::string_view, std::string_view line) {
        if (const std::string_view key = keyOf(line); !key.empty()) out.emplace(std::string(key), plainText(trimmed(line.substr(line.find('=') + 1))));
    });
    return out;
}
// The file with these keys changed (nullopt: gone); every other line stays as it is. New ones go behind the last line of dialogue
inline std::string withTexts(std::string_view file, const std::map<std::string, std::optional<std::string>>& changes) {
    const std::string end = file.find("\r\n") != std::string_view::npos ? "\r\n" : "\n";
    std::string out;
    size_t behind = std::string::npos;
    std::set<std::string> done;
    eachLine(file, [&](std::string_view whole, std::string_view line) {
        const std::string key(keyOf(line));
        const auto change = key.empty() ? changes.end() : changes.find(key);
        if (change == changes.end()) {
            out += whole;
        } else if (change->second && done.insert(key).second) {
            out += std::string(line.substr(0, line.find('=') + 1)) + " " + escapedText(*change->second) + (whole.size() > line.size() ? end : "");
        }
        if (key.rfind("line.", 0) == 0) behind = out.size();
    });
    std::string added;
    for (const auto& [key, text] : changes)
        if (text && !done.contains(key)) added += key + " = " + escapedText(*text) + end;
    if (added.empty()) return out;
    if (out.empty()) out = "@format strings 1" + end + end, behind = out.size();
    if (behind == std::string::npos) behind = out.size();
    if (behind > 0 && out[behind - 1] != '\n') out.insert(behind, end), behind += end.size();
    return out.insert(behind, added);
}
inline Texts textsIn(const std::filesystem::path& assets) {
    Texts out;
    std::error_code ec;
    for (auto it = std::filesystem::directory_iterator(assets / "strings", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        const std::string language = utf8Text(it->path().stem());
        if (it->path().extension() != ".txt" || !languageName(language)) continue; // editor.ko.txt is for the editor
        if (const auto text = fileText(it->path())) out[language] = readTexts(*text);
    }
    return out;
}
// `over` on top of what the files have
inline Texts merged(Texts files, const Texts& over) {
    for (const auto& [language, texts] : over)
        for (const auto& [key, text] : texts) files[language][key] = text;
    return files;
}
inline const std::string* textIn(const Texts& texts, const std::string& language, const std::string& key) {
    const auto of = texts.find(language);
    if (of == texts.end()) return nullptr;
    const auto at = of->second.find(key);
    return at == of->second.end() ? nullptr : &at->second;
}

// Texts that aren't written yet travel with the undo steps of the events, as comments behind them
inline std::string noteOf(const Texts& texts) {
    std::string out;
    for (const auto& [language, keys] : texts)
        for (const auto& [key, text] : keys) out += "# text " + language + " " + key + " " + escapedText(text) + "\n";
    return out;
}
inline Texts readNote(std::string_view state) {
    Texts out;
    eachLine(state, [&](std::string_view, std::string_view line) {
        constexpr std::string_view kStart = "# text ";
        if (line.substr(0, kStart.size()) != kStart) return;
        line.remove_prefix(kStart.size());
        const size_t a = line.find(' '), b = a == std::string_view::npos ? a : line.find(' ', a + 1);
        if (b != std::string_view::npos) out[std::string(line.substr(0, a))][std::string(line.substr(a + 1, b - a - 1))] = plainText(line.substr(b + 1));
    });
    return out;
}

// ---------------------------------------------------------------- A line and what it says

// Events a writer sees: line.<id>, and those with a dialogue or speaker
inline bool isLine(const EventDef& e) { return !e.dialogue.empty() || !e.speaker.empty() || e.name.rfind("line.", 0) == 0; }
inline std::string lineId(std::string_view event) { return std::string(event.substr(0, 5) == "line." ? event.substr(5) : event); }
inline std::string lineKey(std::string_view event) { return "line." + lineId(event); }

inline std::string conditionsText(const std::vector<ConditionDef>& conditions) {
    std::string out;
    for (const ConditionDef& c : conditions) out += (out.empty() ? "" : " and ") + conditionText(c);
    return out;
}

// "Stop there! {2.4} I said stop.": from second 2.4 on it is the other text. Nothing behind a time: no subtitle from there on. {todo}: there is one,
// but not in this language yet
inline constexpr std::string_view kTodo = "{todo}";
struct TextPiece {
    float at = 0.0f;
    std::string text;
    bool missing = false; // {todo}
    bool hidden() const { return text.empty() && !missing; }
    bool operator==(const TextPiece&) const = default;
};
inline float milliseconds(float seconds) { return std::round(seconds * 1000.0f) / 1000.0f; }
inline std::string secondsText(float seconds) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.6g", static_cast<double>(milliseconds(seconds)));
    return text;
}
inline std::vector<TextPiece> timedText(std::string_view cell) {
    std::vector<TextPiece> out(1);
    size_t begin = 0;
    const auto close = [&](size_t end) {
        const std::string_view text = trimmed(cell.substr(begin, end - begin));
        out.back().missing = text == kTodo;
        if (!out.back().missing) out.back().text = storedText(text);
    };
    for (size_t at = cell.find('{'); at != std::string_view::npos; at = cell.find('{', at + 1)) {
        const size_t to = cell.find('}', at);
        if (to == std::string_view::npos) break;
        const std::string inner(cell.substr(at + 1, to - at - 1)); // {player} is a value of the game
        if (inner.empty() || inner.find_first_not_of("0123456789.") != std::string::npos || std::count(inner.begin(), inner.end(), '.') > 1 || inner == ".") continue;
        close(at);
        out.push_back({milliseconds(std::strtof(inner.c_str(), nullptr)), {}, false});
        begin = to + 1;
    }
    close(cell.size());
    return out;
}
inline std::string timedText(const std::vector<TextPiece>& pieces) {
    std::string out;
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (i) out += (out.empty() ? "{" : " {") + secondsText(pieces[i].at) + "}";
        if (!pieces[i].hidden()) out += (out.empty() ? "" : " ") + (pieces[i].missing ? std::string(kTodo) : pieces[i].text);
    }
    return out;
}
// Without the times, for a voice
inline std::string spokenText(const std::vector<TextPiece>& pieces) {
    std::string out;
    for (const TextPiece& p : pieces)
        if (!p.text.empty()) out += (out.empty() ? "" : " ") + p.text;
    return out;
}

// The cues a language has: its own, else those for all. By time
inline std::vector<int> cuesOf(const EventDef& e, const std::string& language) {
    const bool own = std::any_of(e.cues.begin(), e.cues.end(), [&](const Cue& c) { return !language.empty() && c.language == language; });
    std::vector<int> out;
    for (size_t i = 0; i < e.cues.size(); ++i)
        if (e.cues[i].language == (own ? language : std::string())) out.push_back(static_cast<int>(i));
    std::stable_sort(out.begin(), out.end(), [&](int a, int b) { return e.cues[static_cast<size_t>(a)].seconds < e.cues[static_cast<size_t>(b)].seconds; });
    return out;
}
inline std::vector<TextPiece> piecesOf(const EventDef& e, const Texts& texts, const std::string& language) {
    const auto piece = [&](float at, const std::string& key) {
        const bool shows = !key.empty() && key != "-";
        const std::string* t = shows ? textIn(texts, language, key) : nullptr;
        const std::string text = t ? *t : std::string();
        return TextPiece{at, text, shows && text.empty()};
    };
    std::vector<TextPiece> out{piece(0.0f, e.subtitle)};
    for (const int i : cuesOf(e, language)) out.push_back(piece(milliseconds(e.cues[static_cast<size_t>(i)].seconds), e.cues[static_cast<size_t>(i)].key));
    return out;
}

// Which events say a key. The key of line.<id> belongs to that event even before it has a text: the third part of "guard" must not become the text
// of a line "guard.3"
using KeyOwners = std::map<std::string, std::set<std::string>>;
inline void ownKeys(const EventDef& e, KeyOwners& out) {
    if (e.name.rfind("line.", 0) == 0) out[e.name].insert(e.name);
    if (!e.subtitle.empty() && e.subtitle != "-") out[e.subtitle].insert(e.name);
    for (const Cue& c : e.cues)
        if (c.key != "-") out[c.key].insert(e.name);
}
inline KeyOwners keyOwners(const EventFile& file) {
    KeyOwners out;
    for (const std::vector<EventDef>* list : {&file.events, &file.presets})
        for (const EventDef& e : *list) ownKeys(e, out);
    return out;
}
inline bool othersKey(const KeyOwners& owners, const std::string& key, const std::string& event) {
    const auto at = owners.find(key);
    return at != owners.end() && std::any_of(at->second.begin(), at->second.end(), [&](const std::string& o) { return o != event; });
}
// "line.guard.2" and so on: the first from n on that no other event has. n is its number then
inline std::string partKey(const KeyOwners& owners, const std::string& base, const std::string& event, int& n) {
    while (othersKey(owners, base + "." + std::to_string(n), event)) ++n;
    return base + "." + std::to_string(n);
}
// Subtitle and cues of a line from what each language says. Cues are for all languages while their times are the same. The texts go into `texts`
// under keys that no other event has
inline void setPieces(EventDef& e, const std::map<std::string, std::vector<TextPiece>>& says, Texts& texts, const KeyOwners& owners = {}) {
    std::string key = lineKey(e.name);
    for (int n = 2; othersKey(owners, key, e.name); ++n) key = lineKey(e.name) + "-" + std::to_string(n);
    std::vector<std::string> keys{key}; // of the parts
    for (const auto& [language, pieces] : says)
        for (int n = 2; keys.size() < pieces.size(); ++n) {
            if (keys.size() > 1) n = std::max(n, std::atoi(keys.back().c_str() + key.size() + 1) + 1);
            keys.push_back(partKey(owners, key, e.name, n));
        }
    const auto shape = [](const std::vector<TextPiece>& p) {
        std::vector<std::pair<float, bool>> out;
        for (size_t i = 1; i < p.size(); ++i) out.emplace_back(p[i].at, p[i].hidden());
        return out;
    };
    e.subtitle.clear();
    e.cues.clear();
    bool same = true;
    for (const auto& [language, pieces] : says) {
        same = same && shape(pieces) == shape(says.begin()->second);
        if (!pieces.front().hidden()) e.subtitle = key;
    }
    bool first = true;
    for (const auto& [language, pieces] : says) {
        for (size_t i = 0; i < pieces.size(); ++i) {
            const std::string& of = keys[i];
            if (!pieces[i].text.empty()) texts[language][of] = pieces[i].text;
            if (!i || (same && !first)) continue;
            Cue c;
            c.seconds = pieces[i].at;
            c.key = pieces[i].hidden() ? "-" : of;
            if (!same) c.language = language;
            e.cues.push_back(std::move(c));
        }
        first = false;
    }
}

// ---------------------------------------------------------------- The table

struct TableRow {
    size_t number = 0; // in the file, from 1
    std::map<std::string, std::string> cells; // by the name of the column
};
struct Table {
    std::vector<std::string> columns;
    std::vector<TableRow> rows;
    bool has(const std::string& column) const { return std::find(columns.begin(), columns.end(), column) != columns.end(); }
};
// What is wrong, as a format with one %s (Dialogue.cpp has them for the translation)
struct TableNote {
    const char* text = "";
    std::string detail;
};
inline constexpr const char* kNoteBadId = "no id a sound can have, left out: %s";
inline constexpr const char* kNoteTwice = "the id is there twice, the first row counts: %s";
inline constexpr const char* kNoteBase = "there is no such preset, left as it was: %s";
inline constexpr const char* kNoteName = "names use letters, digits, _ - . only, left as it was: %s";
inline constexpr const char* kNoteCondition = "the condition can't be read, left as it was: %s";
inline constexpr const char* kNotePriority = "the priority isn't a number from 0 to 100, left as it was: %s";
inline constexpr const char* kNoteFile = "a clip name can't have spaces or \"..\", left as it was: %s";
inline constexpr const char* kNoteClips = "the event plays more than one clip, they stay: %s";
inline constexpr const char* kNoteColumn = "a column nobody knows, left out: %s";

// What readTable says, for the translation: the number of a line apart from the words. text "": the detail is the whole text, a format without %s
inline TableNote tableError(const std::string& error) {
    constexpr std::string_view kLine = "line ", kQuote = ": a quote isn't closed"; // parseCsv
    const std::string_view all = error;
    if (all.starts_with(kLine) && all.ends_with(kQuote) && all.size() > kLine.size() + kQuote.size())
        return {"line %s: a quote isn't closed", std::string(all.substr(kLine.size(), all.size() - kLine.size() - kQuote.size()))};
    return {"", error};
}

// The first row names the columns. error: nothing can be read
inline bool readTable(std::string_view text, Table& out, std::vector<TableNote>& notes, std::string& error) {
    std::vector<std::vector<std::string>> rows;
    if (!parseCsv(text, rows, error)) return false;
    if (rows.empty()) {
        error = "the table is empty";
        return false;
    }
    out = {};
    std::vector<std::string> names;
    for (const std::string& cell : rows.front()) {
        std::string name(trimmed(cell));
        for (size_t i = 0; i < name.size() && name[i] != '.'; ++i) name[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
        const bool known = name == "id" || name == "dialogue" || name == "speaker" || name == "if" || name == "file" || name == "priority" || name == "base" ||
                           (name.rfind("text.", 0) == 0 && languageName(name.substr(5)));
        if (!known && !name.empty()) notes.push_back({kNoteColumn, name});
        names.push_back(known && !out.has(name) ? name : std::string());
        if (!names.back().empty()) out.columns.push_back(names.back());
    }
    if (!out.has("id")) {
        error = "the table has no column \"id\"";
        return false;
    }
    for (size_t r = 1; r < rows.size(); ++r) {
        TableRow row;
        row.number = r + 1;
        bool any = false;
        for (size_t c = 0; c < names.size(); ++c) {
            if (names[c].empty()) continue;
            std::string& cell = row.cells[names[c]];
            if (c < rows[r].size()) cell = std::string(trimmed(rows[r][c]));
            any = any || !cell.empty();
        }
        if (any) out.rows.push_back(std::move(row));
    }
    return true;
}

inline std::vector<std::string> clipNames(const EventDef& e) {
    std::vector<std::string> out;
    forEachClip(e, [&](const ClipRef& c) { out.push_back(c.name); });
    return out;
}

// Where "guard" and "line.guard" are both lines, the second has its whole name in the table
inline std::string tableId(const EventFile& file, const EventDef& e) {
    const std::string id = lineId(e.name);
    return id != e.name && std::any_of(file.events.begin(), file.events.end(), [&](const EventDef& o) { return o.name == id && isLine(o); }) ? e.name : id;
}

enum class LineEdit : uint8_t { New, Changed, Gone };
struct LineChange {
    LineEdit kind = LineEdit::New;
    std::string id, event;
    struct Field {
        std::string name, was, is;
    };
    std::vector<Field> fields;
    std::vector<TableNote> notes;
    bool take = true; // Gone: only when it is ticked
    EventDef result;
    Texts texts;
};
struct ImportPlan {
    std::vector<LineChange> changes; // new and changed ones in the order of the table, then those that are gone
    std::vector<TableNote> notes;    // of rows that change nothing, and of the table
};

// What the table would change. Nothing is changed here. A column that isn't there and an empty text leave what the event has
inline ImportPlan planImport(const EventFile& file, const Texts& texts, const Table& table) {
    ImportPlan plan;
    const EventDef plain;
    std::set<std::string> seen, ids; // events of the table, and its ids as they are written
    for (const TableRow& row : table.rows)
        if (const auto at = row.cells.find("id"); at != row.cells.end()) ids.insert(at->second);
    const auto named = [&](const std::string& name) -> const EventDef* {
        const auto at = std::find_if(file.events.begin(), file.events.end(), [&](const EventDef& e) { return e.name == name; });
        return at == file.events.end() ? nullptr : &*at;
    };
    // The event of an id: line.<id>. One of that very name when it is a line, or when line.<id> has a row of its own (tableId)
    const auto eventName = [&](const std::string& id) {
        if (id.rfind("line.", 0) == 0) return id;
        const EventDef* plainOne = named(id);
        const bool line = plainOne && isLine(*plainOne);
        return ids.contains("line." + id) || line ? id : "line." + id;
    };
    KeyOwners owners = keyOwners(file);
    for (const std::string& id : ids)
        if (const std::string name = eventName(id); name.rfind("line.", 0) == 0) owners[name].insert(name); // what a row will say, for the parts of those before it
    std::set<std::string> languages;
    for (const auto& [language, keys] : texts) languages.insert(language);
    for (const std::string& column : table.columns)
        if (column.rfind("text.", 0) == 0) languages.insert(column.substr(5));

    for (const TableRow& row : table.rows) {
        const auto cell = [&](const std::string& name) -> const std::string* {
            const auto at = row.cells.find(name);
            return at == row.cells.end() ? nullptr : &at->second;
        };
        const std::string& written = *cell("id");
        const std::string id = ids.contains(lineId(written)) ? written : lineId(written); // two of them: the whole name
        if (!validName(id) || lineId(id).empty()) {
            plan.notes.push_back({kNoteBadId, "\"" + id + "\" (" + std::to_string(row.number) + ")"});
            continue;
        }
        const std::string event = eventName(written);
        const EventDef* was = named(event);
        LineChange c;
        c.kind = was ? LineEdit::Changed : LineEdit::New;
        c.id = id;
        c.event = event;
        if (!seen.insert(c.event).second) {
            plan.notes.push_back({kNoteTwice, id + " (" + std::to_string(row.number) + ")"});
            continue;
        }
        EventDef& e = c.result;
        if (was) e = *was;
        else e.name = c.event, e.bus = "voice";
        const auto changed = [&](const std::string& name, const std::string& from, const std::string& to) {
            if (from != to) c.fields.push_back({name, from, to});
        };
        const auto note = [&](const char* text, const std::string& detail) { c.notes.push_back({text, id + ": " + detail}); };
        if (const std::string* base = cell("base"); base && *base != e.base) {
            const std::string before = e.base;
            if ((!base->empty() && !findPreset(file, *base)) || !setBase(file, e, *base)) note(kNoteBase, *base);
            else changed("base", before, *base);
        }
        const EventDef* preset = e.base.empty() ? nullptr : findPreset(file, e.base);
        const auto word = [&](const char* name, std::string EventDef::*field) {
            const std::string* v = cell(name);
            if (!v || *v == e.*field) return;
            if (!v->empty() && !validName(*v)) {
                note(kNoteName, *v);
                return;
            }
            changed(name, e.*field, *v);
            e.*field = *v;
        };
        word("dialogue", &EventDef::dialogue);
        word("speaker", &EventDef::speaker);
        if (const std::string* v = cell("if")) {
            std::vector<ConditionDef> conditions;
            std::string error;
            if (!v->empty() && !parseConditions(*v, conditions, error)) {
                note(kNoteCondition, *v);
            } else if (conditionsText(conditions) != conditionsText(e.conditions)) {
                changed("if", conditionsText(e.conditions), conditionsText(conditions));
                e.conditions = std::move(conditions);
            }
        }
        if (const std::string* v = cell("priority")) {
            uint32_t priority = preset ? preset->priority : plain.priority; // empty: as the preset
            bool ok = v->empty();
            if (!ok && v->size() <= 3 && v->find_first_not_of("0123456789") == std::string::npos) {
                priority = static_cast<uint32_t>(std::atoi(v->c_str()));
                ok = priority <= 100;
            }
            if (ok) {
                changed("priority", std::to_string(e.priority), std::to_string(priority));
                e.priority = priority;
            } else {
                note(kNotePriority, *v);
            }
        }
        const std::vector<std::string> clips = clipNames(e);
        const std::string* asked = cell("file");
        std::string clip = asked ? *asked : std::string();
        std::replace(clip.begin(), clip.end(), '\\', '/');
        if (clip.empty() && !was) clip = std::string(kVoices) + (e.speaker.empty() ? std::string() : e.speaker + "/") + id + ".wav";
        if (!clip.empty() && (clips.size() != 1 || clips.front() != clip)) {
            if (clip.find_first_of(" \t\n:") != std::string::npos || clip.find("..") != std::string::npos || clip.front() == '/') {
                note(kNoteFile, clip);
            } else if (clips.size() > 1) {
                note(kNoteClips, clip);
            } else {
                changed("file", clips.empty() ? std::string() : clips.front(), clip);
                ClipRef ref;
                ref.name = clip;
                if (clips.empty()) e.clips = {ref};
                else forEachClip(e, [&](ClipRef& r) { r = ref; });
            }
        }
        // ---- What it says
        std::map<std::string, std::vector<TextPiece>> says;
        bool different = false;
        for (const std::string& language : languages) {
            std::vector<TextPiece> now = piecesOf(e, texts, language);
            if (const std::string* v = cell("text." + language); v && !v->empty()) {
                if (std::vector<TextPiece> given = timedText(*v); given != now) {
                    changed("text." + language, timedText(now), timedText(given));
                    now = std::move(given);
                    different = true;
                }
            }
            if (!spokenText(now).empty()) says[language] = std::move(now);
        }
        if (different) {
            setPieces(e, says, c.texts, owners);
            ownKeys(e, owners);
        }
        if (was && c.fields.empty()) plan.notes.insert(plan.notes.end(), c.notes.begin(), c.notes.end());
        else plan.changes.push_back(std::move(c));
    }
    for (const EventDef& e : file.events) {
        if (!isLine(e) || seen.contains(e.name)) continue;
        LineChange c;
        c.kind = LineEdit::Gone;
        c.id = tableId(file, e), c.event = e.name;
        c.take = false;
        plan.changes.push_back(std::move(c));
    }
    return plan;
}
// The ticked ones. New events go behind the last line there is, so lines stay together
inline void applyImport(EventFile& file, Texts& texts, const ImportPlan& plan) {
    size_t behind = file.events.size();
    for (size_t i = 0; i < file.events.size(); ++i)
        if (isLine(file.events[i])) behind = i + 1;
    for (const LineChange& c : plan.changes) {
        if (!c.take) continue;
        const auto at = std::find_if(file.events.begin(), file.events.end(), [&](const EventDef& e) { return e.name == c.event; });
        if (c.kind == LineEdit::Gone) {
            if (at == file.events.end()) continue;
            if (static_cast<size_t>(at - file.events.begin()) < behind) --behind;
            file.events.erase(at);
            continue;
        }
        if (at != file.events.end()) *at = c.result;
        else file.events.insert(file.events.begin() + static_cast<std::ptrdiff_t>(behind++), c.result);
        texts = merged(std::move(texts), c.texts);
    }
}
inline std::vector<std::vector<std::string>> tableOf(const EventFile& file, const Texts& texts, const std::vector<std::string>& languages) {
    std::vector<std::vector<std::string>> rows{{"id", "dialogue", "speaker", "if", "file", "priority", "base"}};
    for (const std::string& language : languages) rows.front().push_back("text." + language);
    for (const EventDef& e : file.events) {
        if (!isLine(e)) continue;
        const std::vector<std::string> clips = clipNames(e);
        std::vector<std::string> row{tableId(file, e), e.dialogue, e.speaker, conditionsText(e.conditions), clips.size() == 1 ? clips.front() : std::string(), std::to_string(e.priority), e.base};
        for (const std::string& language : languages) {
            const std::vector<TextPiece> pieces = piecesOf(e, texts, language);
            row.push_back(spokenText(pieces).empty() ? std::string() : timedText(pieces));
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

// ---------------------------------------------------------------- Recordings

// The file of a voice below assets/voices, empty: the name leads out of it. Names come from the events file of any project
inline std::filesystem::path voiceTarget(const std::filesystem::path& assets, const std::string& file) {
    const std::filesystem::path p = utf8Path(file);
    if (file.empty() || p.has_root_path() || file.find("..") != std::string::npos || file.find(':') != std::string::npos) return {};
    return assets / "voices" / p;
}

struct VoiceClip {
    std::string event, clip; // clip: voices/... as the event names it
};
inline std::vector<VoiceClip> voiceClips(const EventFile& file) {
    std::vector<VoiceClip> out;
    std::set<std::string> seen;
    for (const EventDef& e : file.events)
        for (const std::string& clip : clipNames(e))
            if (isVoice(clip) && !voiceTarget({}, clip.substr(kVoices.size())).empty() && seen.insert(clip).second) out.push_back({e.name, clip});
    return out;
}
// Text-to-speech files: assets/voices/placeholders.txt has the hash of each. One with other bytes is a real recording. A file has two hashes while it
// is replaced (putPlaceholder)
using Placeholders = std::map<std::string, std::set<std::string>>; // "en/guard/hurt.wav" -> hashes
inline constexpr const char* kPlaceholdersFile = "placeholders.txt";

inline std::string hashOf(std::string_view bytes) { // FNV-1a, 64 bit
    uint64_t h = 14695981039346656037ull;
    for (const char c : bytes) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h));
    return text;
}
inline Placeholders readPlaceholders(const std::filesystem::path& assets) {
    Placeholders out;
    const auto text = fileText(assets / "voices" / kPlaceholdersFile);
    if (!text) return out;
    eachLine(*text, [&](std::string_view, std::string_view line) {
        line = trimmed(line);
        if (line.find(' ') == 16) out[std::string(trimmed(line.substr(16)))].insert(std::string(line.substr(0, 16)));
    });
    return out;
}
inline bool writePlaceholders(const std::filesystem::path& assets, const Placeholders& all) {
    std::string text = "# Voices made by a text-to-speech program: hash and file. A file with other bytes is a recording. Written by MkAudio\n";
    for (const auto& [file, hashes] : all)
        for (const std::string& hash : hashes) text += hash + " " + file + "\n";
    return writeWhole(assets / "voices" / kPlaceholdersFile, text);
}

enum class Recording : uint8_t { Missing, Placeholder, Recorded };
// file: below voices/, with its language
inline Recording recordingOf(const std::filesystem::path& assets, const Placeholders& all, const std::string& file) {
    const auto bytes = fileText(assets / "voices" / utf8Path(file));
    if (!bytes) { // one that is there but can't be read now (another program has it open) must not be written over
        std::error_code ec;
        return std::filesystem::symlink_status(assets / "voices" / utf8Path(file), ec).type() == std::filesystem::file_type::not_found ? Recording::Missing : Recording::Recorded;
    }
    const auto at = all.find(file);
    return at != all.end() && at->second.contains(hashOf(*bytes)) ? Recording::Placeholder : Recording::Recorded;
}
// The hash first: a voice that isn't on the list would count as a recording. The one before stays until the new file is there
inline bool putPlaceholder(const std::filesystem::path& assets, const std::string& file, std::string_view bytes) {
    const std::filesystem::path target = voiceTarget(assets, file);
    if (target.empty()) return false;
    const Placeholders before = readPlaceholders(assets);
    Placeholders made = before;
    made[file].insert(hashOf(bytes));
    if (!writePlaceholders(assets, made)) return false;
    if (!writeWhole(target, bytes)) {
        writePlaceholders(assets, before);
        return false;
    }
    made[file] = {hashOf(bytes)};
    writePlaceholders(assets, made); // when this fails, the older hash is only one too many
    return true;
}
// What the check has to know of the project's languages. texts: with those that aren't written yet
inline void voiceOptions(const std::filesystem::path& assets, const Texts& texts, CheckOptions& out) {
    out.languages = voiceLanguages(assets);
    const Placeholders made = readPlaceholders(assets);
    for (const std::string& language : out.languages) {
        std::error_code ec;
        const std::filesystem::path root = assets / "voices" / utf8Path(language);
        for (auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code is;
            if (!it->is_regular_file(is)) continue;
            const std::string file = language + "/" + utf8Text(it->path().lexically_relative(root));
            out.voiceFiles.push_back(std::string(kVoices) + file);
            if (made.contains(file) && recordingOf(assets, made, file) == Recording::Placeholder) out.placeholders.push_back(out.voiceFiles.back());
        }
    }
    std::sort(out.voiceFiles.begin(), out.voiceFiles.end());
    std::sort(out.placeholders.begin(), out.placeholders.end());
    for (const auto& [language, keys] : texts)
        for (const auto& [key, text] : keys) out.texts[language].push_back(key);
}
inline std::string voiceFile(const std::string& clip, const std::string& language) { return voicePath(clip, language).substr(kVoices.size()); }

// ---------------------------------------------------------------- Which line is said

// Parameters as the game gives them: a number or a state
using Given = std::map<std::string, std::string>;
using GlobalValue = std::function<std::optional<float>(const std::string&)>;
struct Candidate {
    std::string event;
    bool fits = false, best = false; // best: one of those with the most conditions
    size_t conditions = 0;           // a speaker counts as one
    std::string why;                 // the first thing that isn't true
};
inline std::optional<float> numberIn(const std::string& text) {
    char* end = nullptr;
    const float v = std::strtof(text.c_str(), &end);
    if (text.empty() || *end || !std::isfinite(v)) return std::nullopt;
    return v;
}
// The same as the runtime: what is given, else the default of the event, else the global value. One nobody gave makes it false
inline bool holdsTrue(const EventDef& e, const ConditionDef& c, const Given& given, const GlobalValue& global) {
    const ParamDef* p = findParam(e, c.param);
    const auto number = [&](const std::string& text) -> std::optional<float> {
        if (const auto n = numberIn(text)) return n;
        if (p)
            for (const ParamState& s : p->states)
                if (s.name == text) return s.value;
        return std::nullopt;
    };
    const auto compared = [&](float a, float b) {
        switch (c.op) {
        case Compare::Equal: return a == b;
        case Compare::NotEqual: return a != b;
        case Compare::Less: return a < b;
        case Compare::LessEqual: return a <= b;
        case Compare::Greater: return a > b;
        case Compare::GreaterEqual: return a >= b;
        }
        return false;
    };
    std::optional<float> value;
    if (const auto at = given.find(c.param); at != given.end() && !at->second.empty()) {
        const bool words = !numberIn(at->second) && !numberIn(c.value);
        if (words && c.op == Compare::Equal) return at->second == c.value;
        if (words && c.op == Compare::NotEqual) return at->second != c.value;
        value = number(at->second);
    } else if (p) {
        value = p->hasInitial ? p->initial : p->min;
    } else if (global) {
        value = global(c.param);
    }
    const std::optional<float> wanted = number(c.value);
    return value && wanted && compared(*value, *wanted);
}
inline std::vector<Candidate> candidatesOf(const EventFile& file, const std::string& dialogue, const std::string& speaker, const Given& given, const GlobalValue& global = nullptr) {
    std::vector<Candidate> out;
    size_t most = 0;
    for (const EventDef& e : file.events) {
        if (dialogue.empty() || e.dialogue != dialogue) continue;
        Candidate c;
        c.event = e.name;
        c.conditions = e.conditions.size() + (e.speaker.empty() ? 0 : 1);
        if (!e.speaker.empty() && !speaker.empty() && e.speaker != speaker) c.why = "speaker = " + e.speaker;
        for (const ConditionDef& d : e.conditions)
            if (c.why.empty() && !holdsTrue(e, d, given, global)) c.why = conditionText(d);
        c.fits = c.why.empty();
        if (c.fits) most = std::max(most, c.conditions);
        out.push_back(std::move(c));
    }
    for (Candidate& c : out) c.best = c.fits && c.conditions == most;
    return out;
}
inline std::vector<std::string> dialoguesOf(const EventFile& file) {
    std::set<std::string> names;
    for (const EventDef& e : file.events)
        if (!e.dialogue.empty()) names.insert(e.dialogue);
    return {names.begin(), names.end()};
}
inline std::vector<std::string> speakersOf(const EventFile& file) {
    std::set<std::string> names;
    for (const EventDef& e : file.events)
        if (!e.speaker.empty()) names.insert(e.speaker);
    return {names.begin(), names.end()};
}

} // namespace mkaudio::tool
