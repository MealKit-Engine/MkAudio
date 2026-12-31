// The names of sounds in code (mkaudio/PlayedNames.h)
#include "mkaudio/PlayedNames.h"

#include "mkaudio/Names.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <set>
#include <utility>

namespace mkaudio {
namespace {

constexpr struct {
    std::string_view name;
    PlayedKind kind;
} kCalls[] = {{"play", PlayedKind::Event},      {"play2D", PlayedKind::Event},        {"say", PlayedKind::Event},       {"say2D", PlayedKind::Event},
              {"playMusic", PlayedKind::Music}, {"playMusicFrom", PlayedKind::Music}, {"stinger", PlayedKind::Stinger}, {"setSnapshot", PlayedKind::Snapshot}};
constexpr size_t kLongestName = 256;

bool wordStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || static_cast<unsigned char>(c) >= 0x80; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool wordPart(char c) { return wordStart(c) || digit(c); }
bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f'; }

struct Token {
    enum class Kind : uint8_t { Word, Text, Mark } kind = Kind::Mark; // a Mark is one character, "::" for that. Numbers and characters are marks '0'
    std::string text;
    uint32_t line = 0;
};

class Scan {
public:
    Scan(std::string_view source, std::vector<PlayedName>& named, std::set<uint32_t>& silent) : s(source), m_named(named), m_silent(silent) {}

    std::vector<Token> tokens() {
        std::vector<Token> out;
        bool fresh = true; // nothing but spaces on this line yet
        while (at < s.size()) {
            const char c = s[at];
            if (c == '\n') fresh = true;
            if (space(c)) {
                step();
            } else if (c == '\\' && (look(1) == '\n' || look(1) == '\r')) {
                step();
            } else if (c == '/' && look(1) == '/') {
                comment();
            } else if (c == '/' && look(1) == '*') {
                at += 2;
                while (at < s.size() && !(s[at] == '*' && look(1) == '/')) step();
                at = std::min(at + 2, s.size());
            } else if (c == '#' && fresh && includes()) {
                while (at < s.size() && s[at] != '\n') step();
            } else {
                fresh = false;
                token(out);
            }
        }
        return out;
    }

private:
    char look(size_t ahead) const { return at + ahead < s.size() ? s[at + ahead] : '\0'; }
    void step() {
        if (s[at] == '\n') ++line;
        ++at;
    }
    bool includes() const {
        size_t i = at + 1;
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        return s.substr(i).starts_with("include");
    }

    void comment() { // to the end of the line, also over a line that ends with a backslash
        const uint32_t from = line;
        const size_t begin = at + 2;
        while (at < s.size() && s[at] != '\n') {
            if (s[at] == '\\' && (look(1) == '\n' || (look(1) == '\r' && look(2) == '\n'))) at += look(1) == '\n' ? 1 : 2;
            step();
        }
        std::string_view text = s.substr(std::min(begin, s.size()), at > begin ? at - begin : 0);
        while (!text.empty() && space(text.front())) text.remove_prefix(1);
        constexpr std::string_view kSign = "sounds:";
        if (!text.starts_with(kSign)) return;
        text.remove_prefix(kSign.size());
        while (!text.empty() && space(text.front())) text.remove_prefix(1);
        while (!text.empty() && space(text.back())) text.remove_suffix(1);
        if (text == "none") {
            m_silent.insert(from);
            return;
        }
        for (size_t i = 0; i < text.size();) {
            size_t end = i;
            while (end < text.size() && !space(text[end]) && text[end] != ',') ++end;
            std::string_view name = text.substr(i, end - i);
            i = end + 1;
            PlayedName n;
            n.prefix = name.ends_with('*');
            if (n.prefix) name.remove_suffix(1);
            if (name.empty() && !n.prefix) continue; // "*" alone: all of them
            n.name = std::string(name);
            n.line = from;
            m_named.push_back(std::move(n));
        }
    }

    void token(std::vector<Token>& out) {
        const uint32_t from = line;
        const char c = s[at];
        if (wordStart(c)) {
            const size_t begin = at;
            while (at < s.size() && wordPart(s[at])) ++at;
            const std::string_view word = s.substr(begin, at - begin);
            const bool raw = word == "R" || word == "LR" || word == "uR" || word == "UR" || word == "u8R";
            if (look(0) == '"' && raw) {
                out.push_back({Token::Kind::Text, rawText(), from});
            } else if (look(0) == '"' && (word == "L" || word == "u" || word == "U" || word == "u8")) {
                out.push_back({Token::Kind::Text, text(), from});
            } else if (look(0) == '\'' && (word == "L" || word == "u" || word == "U" || word == "u8")) {
                character();
                out.push_back({Token::Kind::Mark, "0", from});
            } else {
                out.push_back({Token::Kind::Word, std::string(word), from});
            }
            return;
        }
        if (c == '"') {
            std::string value = text();
            if (!out.empty() && out.back().kind == Token::Kind::Text) out.back().text += value; // two in a row are one
            else out.push_back({Token::Kind::Text, std::move(value), from});
            return;
        }
        if (digit(c) || (c == '.' && digit(look(1)))) { // with 1'000 and 1.5e-3f
            while (at < s.size() && (wordPart(s[at]) || s[at] == '.' || (s[at] == '\'' && wordPart(look(1))) || ((s[at] == '+' || s[at] == '-') && std::string_view("eEpP").find(s[at - 1]) != std::string_view::npos))) ++at;
            out.push_back({Token::Kind::Mark, "0", from});
            return;
        }
        if (c == '\'') {
            character();
            out.push_back({Token::Kind::Mark, "0", from});
            return;
        }
        const size_t size = (c == ':' && look(1) == ':') || (c == '=' && look(1) == '=') || (c == '!' && look(1) == '=') ? 2 : 1;
        out.push_back({Token::Kind::Mark, std::string(s.substr(at, size)), from});
        at += size;
    }

    void character() {
        ++at;
        while (at < s.size() && s[at] != '\'' && s[at] != '\n') at += s[at] == '\\' && at + 1 < s.size() && s[at + 1] != '\n' ? 2 : 1;
        if (at < s.size() && s[at] == '\'') ++at;
    }

    std::string text() {
        std::string out;
        ++at;
        while (at < s.size() && s[at] != '"' && s[at] != '\n') {
            if (s[at] != '\\' || at + 1 >= s.size()) {
                out += s[at++];
                continue;
            }
            const char c = s[++at];
            if (c == 'x') {
                int value = 0;
                for (++at; at < s.size(); ++at) {
                    const char h = s[at];
                    const int part = digit(h) ? h - '0' : h >= 'a' && h <= 'f' ? h - 'a' + 10 : h >= 'A' && h <= 'F' ? h - 'A' + 10 : -1;
                    if (part < 0) break;
                    value = (value * 16 + part) & 0xFF;
                }
                out += static_cast<char>(value);
            } else if (c >= '0' && c <= '7') { // as the header of names writes other letters
                int value = 0;
                for (int i = 0; i < 3 && at < s.size() && s[at] >= '0' && s[at] <= '7'; ++i) value = value * 8 + (s[at++] - '0');
                out += static_cast<char>(value);
            } else if (c == '\n' || c == '\r') { // goes on in the next line
                if (c == '\r') ++at;
                if (at < s.size() && s[at] == '\n') step();
            } else {
                out += c == 'n' ? '\n' : c == 't' ? '\t' : c;
                ++at;
            }
        }
        if (at < s.size() && s[at] == '"') ++at;
        return out;
    }

    std::string rawText() { // at the quote of R"end(...)end"
        const size_t open = s.find('(', at);
        if (open == std::string_view::npos || open - at > 17) { // not one
            ++at;
            return {};
        }
        const std::string end = ")" + std::string(s.substr(at + 1, open - at - 1)) + "\"";
        const size_t close = s.find(end, open + 1);
        const std::string value(s.substr(open + 1, (close == std::string_view::npos ? s.size() : close) - open - 1));
        const size_t after = close == std::string_view::npos ? s.size() : close + end.size();
        while (at < after) step();
        return value;
    }

    std::string_view s;
    std::vector<PlayedName>& m_named;
    std::set<uint32_t>& m_silent; // lines that play no sounds
    size_t at = 0;
    uint32_t line = 1;
};

bool nameLike(std::string_view text) {
    return !text.empty() && text.size() <= kLongestName && std::none_of(text.begin(), text.end(), [](char c) { return space(c) || static_cast<unsigned char>(c) < 0x20; });
}

} // namespace

std::vector<PlayedName> playedNames(std::string_view source) {
    std::vector<PlayedName> out;
    std::set<uint32_t> silent;
    const std::vector<Token> tokens = Scan(source, out, silent).tokens();
    const auto is = [&](size_t i, std::string_view mark) { return i < tokens.size() && tokens[i].kind == Token::Kind::Mark && tokens[i].text == mark; };
    const auto word = [&](size_t i, std::string_view text) { return i < tokens.size() && tokens[i].kind == Token::Kind::Word && tokens[i].text == text; };

    // Which texts are played as they are: those of the first argument, also with ? :, but not what is given on to something else in it
    std::vector<uint8_t> played(tokens.size(), 0), given(tokens.size(), 0); // given: somewhere in the first argument
    std::vector<PlayedKind> kinds(tokens.size(), PlayedKind::Event); // of every text in the first argument
    for (size_t i = 0; i + 1 < tokens.size(); ++i) {
        if (tokens[i].kind != Token::Kind::Word || !is(i + 1, "(")) continue;
        const auto call = std::find_if(std::begin(kCalls), std::end(kCalls), [&](const auto& c) { return c.name == tokens[i].text; });
        if (call == std::end(kCalls)) continue;
        int depth = 0;
        for (size_t k = i + 2; k < tokens.size(); ++k) {
            if (is(k, "(") || is(k, "[") || is(k, "{")) ++depth;
            if (is(k, ")") || is(k, "]") || is(k, "}")) --depth;
            if (depth < 0 || (depth == 0 && is(k, ",")) || is(k, ";")) break;
            if (tokens[k].kind != Token::Kind::Text) continue;
            if (silent.contains(tokens[k].line)) continue;
            given[k] = 1;
            kinds[k] = call->kind;
            if (depth > 0) continue;
            const bool begins = k == i + 2 || is(k - 1, "?") || is(k - 1, ":"), ends = is(k + 1, ",") || is(k + 1, ")") || is(k + 1, ":");
            played[k] = begins && ends;
        }
    }
    const auto ofSpace = [](const std::string& space) { return space == "music" ? PlayedKind::Music : space == "snapshot" ? PlayedKind::Snapshot : PlayedKind::Event; };
    for (size_t i = 0; i < tokens.size(); ++i) {
        const Token& t = tokens[i];
        PlayedName n;
        n.line = t.line;
        if (t.kind == Token::Kind::Text && nameLike(t.text)) {
            size_t next = i + 1;
            while (is(next, ")")) ++next; // std::string("step_") + ground
            n.name = t.text;
            n.prefix = (given[i] != 0 || t.text.ends_with('_') || t.text.ends_with('.')) && is(next, "+"); // elsewhere only what looks like the start of a name
            n.call = played[i] != 0;
            n.kind = kinds[i];
            out.push_back(std::move(n));
        } else if (word(i, "sounds") && is(i + 1, "::") && (word(i + 2, "event") || word(i + 2, "music") || word(i + 2, "snapshot")) && is(i + 3, "::") && i + 4 < tokens.size() &&
                   tokens[i + 4].kind == Token::Kind::Word) {
            n.name = tokens[i + 4].text;
            n.kind = ofSpace(tokens[i + 2].text);
            n.constant = true;
            out.push_back(std::move(n));
            i += 4;
        } else if ((word(i, "event") || word(i, "music") || word(i, "snapshot")) && is(i + 1, "::") && i + 2 < tokens.size() && tokens[i + 2].kind == Token::Kind::Word) {
            n.name = tokens[i + 2].text; // after "using namespace sounds". Of something else it does no harm
            n.kind = ofSpace(t.text);
            n.constant = true;
            out.push_back(std::move(n));
            i += 2;
        }
    }
    return out;
}

PlayedCheck checkPlayed(const EventFile& file, const std::vector<PlayedName>& played) {
    using Names = std::set<std::string, std::less<>>;
    Names events, music, snapshots, used, constants;
    std::vector<std::string_view> prefixes;
    for (const EventDef& e : file.events) {
        events.insert(e.name);
        if (!e.dialogue.empty()) events.insert(e.dialogue);
    }
    for (const MusicDef& m : file.music) {
        music.insert(m.name);
        for (const JumpDef& j : m.jumps) used.insert(j.fill.event);
        for (const EnterDef& e : m.enters) used.insert(e.fill.event);
    }
    for (const SnapshotDef& s : file.snapshots) snapshots.insert(s.name);
    for (const EventDef& e : file.events) { // what another event starts is played
        for (const ActionDef& a : e.actions)
            if (a.kind == ActionKind::Play && a.target != e.name) used.insert(a.target);
        const auto part = [&](const ClipRef& c) {
            if (isEventClip(c) && c.name.substr(kEventClip.size()) != e.name) used.insert(c.name.substr(kEventClip.size()));
        };
        for (const ClipRef& c : e.clips) part(c);
        for (const NodeDef& n : e.nodes) {
            part(n.clip);
            for (const ClipRef& c : n.clips) part(c);
        }
    }

    PlayedCheck out;
    std::set<std::pair<PlayedKind, std::string>> told;
    for (const PlayedName& p : played) {
        if (p.constant) constants.insert(p.name);
        else if (p.prefix) prefixes.push_back(p.name);
        else used.insert(p.name);
        const Names& known = p.kind == PlayedKind::Music ? music : p.kind == PlayedKind::Snapshot ? snapshots : events; // a stinger is an event
        if (p.call && !p.prefix && !p.constant && !known.contains(p.name) && told.emplace(p.kind, p.name).second) out.unknown.push_back(&p);
    }
    const auto isUsed = [&](const std::string& name) {
        return used.contains(name) || constants.contains(constantName(name)) || std::any_of(prefixes.begin(), prefixes.end(), [&](std::string_view p) { return name.starts_with(p); });
    };
    for (const EventDef& e : file.events)
        if (!isUsed(e.name) && (e.dialogue.empty() || !isUsed(e.dialogue))) out.never.push_back(e.name);
    return out;
}

} // namespace mkaudio
