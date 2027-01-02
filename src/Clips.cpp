#include "mkaudio/Clips.h"

#include "mkaudio/Events.h" // validName, validId, freeId

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace mkaudio {
namespace {

// The bytes of a file that may end anywhere: what lies behind the end reads as 0 and `ok` turns false
struct Bytes {
    const uint8_t* data;
    size_t size;
    bool has(size_t at, size_t count) const { return at <= size && count <= size - at; }
    uint32_t u32(size_t at) const {
        return has(at, 4) ? static_cast<uint32_t>(data[at]) | static_cast<uint32_t>(data[at + 1]) << 8 | static_cast<uint32_t>(data[at + 2]) << 16 |
                                static_cast<uint32_t>(data[at + 3]) << 24
                          : 0;
    }
    bool is(size_t at, const char* id) const { return has(at, 4) && std::memcmp(data + at, id, 4) == 0; }
    Bytes part(size_t at, size_t count) const { return at >= size ? Bytes{data, 0} : Bytes{data + at, std::min(count, size - at)}; }
};

// Every chunk from `at` on: id at `at`, size, contents, and a byte more after an odd size
template <class Each>
void eachChunk(const Bytes& b, size_t at, Each&& each) {
    while (b.has(at, 8)) {
        const size_t size = b.u32(at + 4);
        each(at, b.part(at + 8, size));
        if (size > b.size - at - 8) return;
        at += 8 + size + (size & 1);
    }
}

constexpr size_t kMaxMarks = 1024; // as many as an event can have
constexpr size_t kMaxLabel = 64;   // characters of a label that are read

// A label up to its end, a zero byte or kMaxLabel characters of UTF-8, never a part of one
std::string labelOf(const char* text, size_t size) {
    size_t at = 0, count = 0;
    for (; at < size && text[at]; ++at)
        if ((static_cast<uint8_t>(text[at]) & 0xC0) != 0x80 && count++ == kMaxLabel) break;
    return std::string(text, std::min(at, kMaxLabel * 4)); // more only without UTF-8
}

// A file name without its folder and ending
std::string_view stemOf(std::string_view path) {
    if (const size_t slash = path.find_last_of("/\\"); slash != std::string_view::npos) path.remove_prefix(slash + 1);
    if (const size_t dot = path.find_last_of('.'); dot != std::string_view::npos && dot > 0) path = path.substr(0, dot);
    return path;
}
std::string_view folderOf(std::string_view path) {
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
}
bool digit(char c) { return c >= '0' && c <= '9'; }

// Without the number at its end. Empty if there is nothing else
std::string_view withoutNumber(std::string_view stem) {
    size_t end = stem.size();
    while (end > 0 && digit(stem[end - 1])) --end;
    if (end == stem.size()) return stem;
    while (end > 0 && (stem[end - 1] == ' ' || stem[end - 1] == '_' || stem[end - 1] == '-')) --end;
    return stem.substr(0, end);
}

// Whether the number at the end of a comes first. Any number of digits
bool numberLess(std::string_view a, std::string_view b) {
    const auto number = [](std::string_view s) {
        size_t from = s.size();
        while (from > 0 && digit(s[from - 1])) --from;
        while (from < s.size() && s[from] == '0') ++from;
        return s.substr(from);
    };
    const std::string_view x = number(a), y = number(b);
    return x.size() != y.size() ? x.size() < y.size() : x < y;
}

// Names no two of which are the same: "hit", "hit_2", "hit_3". It goes on counting where it was, so a thousand of one name take no time
class Names {
public:
    std::string free(const std::string& wish) {
        std::string name = wish;
        for (uint32_t& n = m_next.try_emplace(wish, 2).first->second; !m_taken.insert(name).second; ++n) name = wish + '_' + std::to_string(n);
        return name;
    }

private:
    std::unordered_set<std::string> m_taken;
    std::unordered_map<std::string, uint32_t> m_next;
};

// The next character of UTF-8 text from `at` on. A byte that starts none is its own
char32_t nextChar(std::string_view s, size_t& at) {
    const auto byte = [&](size_t i) { return static_cast<uint8_t>(s[i]); };
    const uint8_t first = byte(at++);
    const int more = first >= 0xF0 ? 3 : first >= 0xE0 ? 2 : first >= 0xC0 ? 1 : 0;
    char32_t c = more == 0 ? first : first & (0x3F >> more);
    for (int i = 0; i < more && at < s.size() && (byte(at) & 0xC0) == 0x80; ++i) c = c << 6 | (byte(at++) & 0x3F);
    return c;
}

// Names are ASCII: Korean is written in Latin letters (Revised Romanization, syllable by syllable), so that the name still says which
// sound it is. Both ways a file name can hold it: whole syllables, or their letters one after another (names made on macOS)
std::string romanized(std::string_view text) {
    static constexpr const char* kInitial[] = {"g", "kk", "n", "d", "tt", "r", "m", "b", "pp", "s", "ss", "", "j", "jj", "ch", "k", "t", "p", "h"};
    static constexpr const char* kVowel[] = {"a", "ae", "ya", "yae", "eo", "e", "yeo", "ye", "o", "wa", "wae", "oe", "yo", "u", "wo", "we", "wi", "yu", "eu", "ui", "i"};
    static constexpr const char* kFinal[] = {"",   "k",  "k", "k", "n", "n", "n", "t", "l", "k", "m", "l", "l", "l",
                                             "p", "l",  "m", "p", "p", "t", "t", "ng", "t", "t", "k", "t", "p", "t"};
    std::string out;
    for (size_t at = 0; at < text.size();) {
        const size_t from = at;
        const char32_t c = nextChar(text, at);
        if (c >= 0xAC00 && c <= 0xD7A3) {
            const uint32_t s = c - 0xAC00;
            out += kInitial[s / 588];
            out += kVowel[s / 28 % 21];
            out += kFinal[s % 28];
        } else if (c >= 0x1100 && c <= 0x1112) {
            out += kInitial[c - 0x1100];
        } else if (c >= 0x1161 && c <= 0x1175) {
            out += kVowel[c - 0x1161];
        } else if (c >= 0x11A8 && c <= 0x11C2) {
            out += kFinal[c - 0x11A7];
        } else {
            out += text.substr(from, at - from);
        }
    }
    return out;
}

std::string eventName(std::string_view wish) {
    std::string name;
    for (const char c : romanized(wish)) {
        if (validName(std::string_view(&c, 1))) name += c;
        else if (!name.empty() && name.back() != '_') name += '_';
    }
    while (!name.empty() && name.back() == '_') name.pop_back();
    if (!name.empty()) return name;
    // Other writing (kana, Chinese characters ...): a number made from the file's name, so two files get two names and the same file the same one
    if (std::all_of(wish.begin(), wish.end(), [](char c) { return static_cast<uint8_t>(c) < 0x80; })) return "sound";
    uint32_t hash = 2166136261u;
    for (const char c : wish) hash = (hash ^ static_cast<uint8_t>(c)) * 16777619u;
    name = "sound_";
    for (int shift = 12; shift >= 0; shift -= 4) name += "0123456789abcdef"[hash >> shift & 0xF];
    return name;
}

} // namespace

// Its own reader: miniaudio's leaves fields unset, or takes as much memory as a damaged size says
bool readWavMarks(const std::vector<uint8_t>& bytes, WavMarks& out) {
    out = {};
    const Bytes file{bytes.data(), bytes.size()};
    if (!file.is(0, "RIFF") || !file.is(8, "WAVE")) return false;
    double rate = 0.0;
    struct Cue {
        uint32_t id;
        uint32_t frame;
    };
    std::vector<Cue> cues;
    std::unordered_map<uint32_t, std::string> labels;
    bool loop = false;
    uint32_t first = 0, last = 0;
    eachChunk(file, 12, [&](size_t at, const Bytes& chunk) {
        if (file.is(at, "fmt ")) {
            rate = chunk.u32(4);
        } else if (file.is(at, "cue ")) {
            const uint32_t count = chunk.u32(0);
            for (size_t i = 0; i < count && cues.size() < kMaxMarks && chunk.has(4 + i * 24, 24); ++i) cues.push_back({chunk.u32(4 + i * 24), chunk.u32(4 + i * 24 + 20)});
        } else if (file.is(at, "LIST") && chunk.is(0, "adtl")) {
            eachChunk(chunk, 4, [&](size_t label, const Bytes& text) {
                if (!chunk.is(label, "labl") || !text.has(0, 5)) return;
                labels.emplace(text.u32(0), labelOf(reinterpret_cast<const char*>(text.data + 4), std::min(text.size - 4, kMaxLabel * 4 + 1)));
            });
        } else if (file.is(at, "smpl")) {
            const uint32_t count = chunk.u32(28);
            for (size_t i = 0; i < count && !loop && chunk.has(36 + i * 24, 24); ++i) {
                const size_t l = 36 + i * 24;
                if (chunk.u32(l + 4) != 0 || chunk.u32(l + 12) < chunk.u32(l + 8)) continue; // there and back, or backwards
                loop = true;
                first = chunk.u32(l + 8);
                last = chunk.u32(l + 12);
            }
        }
    });
    if (rate <= 0.0 || (cues.empty() && !loop)) return false;
    std::stable_sort(cues.begin(), cues.end(), [](const Cue& a, const Cue& b) { return a.frame < b.frame; });
    Names names;
    uint32_t unnamed = 0;
    for (const Cue& c : cues) {
        const auto label = labels.find(c.id);
        std::string wish = label == labels.end() ? std::string() : label->second;
        std::replace_if(wish.begin(), wish.end(), [](char ch) { return ch == '.' || ch == '/' || ch == '\\'; }, '_'); // it isn't a path
        const bool named = std::any_of(wish.begin(), wish.end(), [](char ch) { return ch != '_' && validId(std::string_view(&ch, 1)); });
        if (!named) wish = "marker_" + std::to_string(++unnamed);
        out.marks.push_back({names.free(freeId({}, wish)), c.frame / rate});
    }
    out.loop = loop;
    if (loop) {
        out.loopFrom = first / rate;
        out.loopTo = (static_cast<double>(last) + 1.0) / rate;
    }
    return true;
}

std::vector<ClipGroup> groupClips(const std::vector<std::string>& files) {
    std::vector<ClipGroup> out;
    std::map<std::pair<std::string, std::string>, size_t> groups; // folder, name without its number
    for (const std::string& file : files) {
        const std::string_view stem = stemOf(file), name = withoutNumber(stem);
        if (!name.empty()) {
            const auto [at, fresh] = groups.try_emplace({std::string(folderOf(file)), std::string(name)}, out.size());
            if (!fresh) {
                out[at->second].files.push_back(file);
                continue;
            }
        }
        out.push_back({std::string(name.empty() ? stem : name), {file}});
    }
    Names names;
    for (ClipGroup& g : out) {
        std::stable_sort(g.files.begin(), g.files.end(), [](const std::string& a, const std::string& b) { return numberLess(stemOf(a), stemOf(b)); });
        g.name = names.free(eventName(g.files.size() == 1 ? stemOf(g.files.front()) : std::string_view(g.name)));
    }
    return out;
}

} // namespace mkaudio
