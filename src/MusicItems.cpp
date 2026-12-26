#include "MusicItems.h"

#include "EventText.h"

#include <algorithm>
#include <iterator>
#include <unordered_set>
#include <utility>

namespace mkaudio {
namespace {

constexpr std::string_view kWords[] = {"end", "bar", "beat", "immediate", "stop", "start", "same", "none"};
const char* const kCompares[] = {"=", "!=", "<", "<=", ">", ">="}; // in the order of Compare
constexpr std::string_view kHeaders[] = {"marker", "tempo", "section", "jump", "enter", "parameter", "stem", "group", "curve"};
constexpr std::string_view kPlain[] = {"tracks", "order", "gap", "repeats", "stingerDuck", "stingerAttack", "stingerRelease"};

template <size_t N>
bool among(const std::string_view (&words)[N], std::string_view word) {
    return std::find(std::begin(words), std::end(words), word) != std::end(words);
}

bool isPoint(std::string_view word) { return word == "end" || word == "bar" || word == "beat" || word == "immediate" || validMusicId(word); }

// The words of a jump or enter line, one after another
class Words {
public:
    explicit Words(std::string_view text) : m_words(splitWords(text)) {}
    bool done() const { return m_at == m_words.size(); }
    bool next(std::string& out) {
        if (done()) return false;
        out = m_words[m_at++];
        return true;
    }
    bool skip(std::string_view word) {
        if (done() || m_words[m_at] != word) return false;
        ++m_at;
        return true;
    }
    bool number(float& out, float least = 0.0f) {
        std::string word;
        return next(word) && parseFinite(word, out) && out >= least;
    }
    bool fill(FillDef& out) { return next(out.event) && validName(out.event) && number(out.beats); }

private:
    std::vector<std::string> m_words;
    size_t m_at = 0;
};

bool readCondition(Words& words, ConditionDef& out) {
    std::string op;
    if (!words.next(out.param) || !validId(out.param) || !words.next(op) || !words.next(out.value)) return false;
    const auto at = std::find(std::begin(kCompares), std::end(kCompares), op);
    if (at == std::end(kCompares)) return false;
    out.op = static_cast<Compare>(at - std::begin(kCompares));
    float number = 0.0f;
    return parseFinite(out.value, number) || validId(out.value);
}

bool readConditions(Words& words, std::vector<ConditionDef>& out) {
    do {
        out.emplace_back();
        if (!readCondition(words, out.back())) return false;
    } while (words.skip("and"));
    return true;
}

bool readJump(std::string_view text, JumpDef& out) {
    Words words(text);
    if (!words.next(out.from) || !words.next(out.to)) return false;
    if ((out.from != "*" && !validMusicId(out.from)) || (out.to != "stop" && !validMusicId(out.to))) return false;
    while (!words.done()) {
        if (words.skip("at")) {
            if (!words.next(out.at) || !isPoint(out.at)) return false;
        } else if (words.skip("if")) {
            if (!readConditions(words, out.conditions)) return false;
        } else if (words.skip("chance")) {
            if (!words.number(out.chance)) return false;
        } else if (words.skip("keep")) {
            out.keep = true;
        } else if (words.skip("fade")) {
            if (!words.number(out.fade)) return false;
        } else if (words.skip("fill")) {
            if (!words.fill(out.fill)) return false;
        } else {
            return false;
        }
    }
    return true;
}

bool readEnter(std::string_view text, EnterDef& out) {
    Words words(text);
    if (!words.next(out.from) || (out.from != "*" && !validName(out.from))) return false;
    while (!words.done()) {
        if (words.skip("at")) {
            if (!words.next(out.at) || !isPoint(out.at)) return false;
        } else if (words.skip("land")) {
            if (words.skip("start")) out.land = LandKind::Start;
            else if (words.skip("same")) out.land = LandKind::Same;
            else if (words.skip("section")) out.land = LandKind::Section;
            else if (words.skip("marker")) out.land = LandKind::Marker;
            else return false;
            out.landName.clear();
            if ((out.land == LandKind::Section || out.land == LandKind::Marker) && (!words.next(out.landName) || !validMusicId(out.landName))) return false;
        } else if (words.skip("out")) {
            if (!words.number(out.out)) return false;
        } else if (words.skip("in")) {
            if (!words.number(out.in)) return false;
        } else if (words.skip("fill")) {
            if (!words.fill(out.fill)) return false;
        } else {
            return false;
        }
    }
    return true;
}

bool readTempo(std::string_view text, TempoDef& out) {
    const std::vector<std::string> words = splitWords(text);
    return (words.size() == 2 || words.size() == 3) && parseFinite(words[0], out.at) && parseFinite(words[1], out.bpm) && (words.size() == 2 || parseUInt(words[2], out.beats));
}

bool readOrder(std::string_view text, Container& out) {
    Container c = Container::Random;
    if (!parseContainer(text, c) || (c != Container::Random && c != Container::Shuffle && c != Container::Sequence)) return false;
    out = c;
    return true;
}

// -1 unknown key, 0 bad value, 1 read
int setStem(StemDef& s, std::string_view key, const std::string& value) {
    if (key == "volume") return parseFinite(value, s.volume);
    if (key == "weight") return parseFinite(value, s.weight);
    if (key == "chance") return parseFinite(value, s.chance);
    if (key == "fade") return parseFinite(value, s.fade);
    if (key != "in") return -1;
    s.in = value;
    return 1;
}
int setGroup(StemGroupDef& g, std::string_view key, const std::string& value) {
    if (key == "count") return parseUInt(value, g.count);
    if (key == "avoid") return parseUInt(value, g.avoid);
    if (key == "weight") return parseFinite(value, g.weight);
    if (key == "chance") return parseFinite(value, g.chance);
    if (key == "every") {
        if (value != "section" && value != "play") return 0;
        g.everyPlay = value == "play";
        return 1;
    }
    if (key != "in") return -1;
    g.in = value;
    return 1;
}
int setPlain(MusicDef& m, std::string_view key, const std::string& value) {
    if (key == "tracks") {
        std::vector<std::string> names = splitWords(value);
        if (names.size() > kMaxItems || !std::all_of(names.begin(), names.end(), [](const std::string& n) { return validName(n); })) return 0;
        m.tracks = std::move(names);
        return 1;
    }
    if (key == "order") return readOrder(value, m.order);
    if (key == "gap") return parseFinite(value, m.gap);
    if (key == "repeats") return parseUInt(value, m.repeats);
    if (key == "stingerDuck") return parseFinite(value, m.stingerDuck);
    if (key == "stingerAttack") return parseFinite(value, m.stingerAttack);
    return parseFinite(value, m.stingerRelease); // stingerRelease: isMusicItem has let only these through
}

template <class T>
T* named(std::vector<T>& items, std::string_view name) {
    const auto at = std::find_if(items.begin(), items.end(), [&](const T& i) { return i.name == name; });
    return at == items.end() ? nullptr : &*at;
}

} // namespace

const char* compareName(Compare op) {
    const size_t i = static_cast<size_t>(op);
    return kCompares[i < std::size(kCompares) ? i : 0];
}

bool parseConditions(std::string_view text, std::vector<ConditionDef>& out, std::string& error) {
    out.clear();
    error.clear();
    Words words(text);
    if (readConditions(words, out) && words.done()) return true;
    out.clear();
    error = "\"" + std::string(trim(text)) + "\" is not PARAMETER = VALUE (also != < <= > >=), with \"and\" between them";
    return false;
}

bool validMusicId(std::string_view id) { return validId(id) && !among(kWords, id); }

std::pair<std::string, std::string> enterSource(const std::vector<MusicDef>& music, std::string_view from) {
    const auto there = [&](std::string_view name) { return std::any_of(music.begin(), music.end(), [&](const MusicDef& m) { return m.name == name; }); };
    if (from == "*" || from == "none" || there(from)) return {std::string(from), {}};
    for (size_t dot = from.rfind('.'); dot != std::string_view::npos && dot > 0; dot = from.rfind('.', dot - 1))
        if (there(from.substr(0, dot))) return {std::string(from.substr(0, dot)), std::string(from.substr(dot + 1))};
    return {std::string(from), {}};
}

bool isMusicItem(std::string_view key) { return key.find('.') != std::string_view::npos || among(kHeaders, key) || among(kPlain, key); }

void readMusicItems(MusicDef& m, const std::vector<EventLine>& lines, const EventNote& note) {
    std::unordered_set<std::string> ids, sections, markers; // parameters, stems and groups share theirs
    std::unordered_set<std::string_view> full;
    EventDef parts; // parameters and curves are read as those of an event
    std::vector<EventLine> own, settings;
    for (const EventLine& l : lines) {
        const std::string value(l.value);
        const auto bad = [&] { note(l.number, true, "bad value for " + std::string(l.key) + ": '" + value + "'"); };
        if (l.key.find('.') != std::string_view::npos) { // after all headers, wherever it stands
            settings.push_back(l);
            continue;
        }
        if (among(kPlain, l.key)) {
            if (!setPlain(m, l.key, value)) bad();
            continue;
        }
        const auto room = [&](size_t count) {
            if (count < kMaxItems) return true;
            if (full.insert(l.key).second) note(l.number, true, "more than " + std::to_string(kMaxItems) + " " + std::string(l.key) + " lines in one track, the rest is skipped");
            return false;
        };
        const size_t space = value.find_first_of(" \t");
        const std::string id = value.substr(0, space);
        const std::string rest(space == std::string::npos ? std::string_view() : trim(std::string_view(value).substr(space + 1)));
        const auto fresh = [&](std::unordered_set<std::string>& taken) {
            if (taken.insert(id).second) return true;
            note(l.number, true, "duplicate " + std::string(l.key) + " '" + id + "' skipped: the name is taken in this track");
            return false;
        };
        if (l.key == "marker") {
            MarkerDef marker{id, 0.0f};
            if (!validMusicId(id) || !parseFinite(rest, marker.at)) bad();
            else if (room(m.markers.size()) && fresh(markers)) m.markers.push_back(std::move(marker));
        } else if (l.key == "section") {
            SectionDef s;
            s.name = id;
            const std::vector<std::string> times = splitWords(rest);
            if (!validMusicId(id) || times.empty() || times.size() > 2 || !parseFinite(times[0], s.from) || (times.size() == 2 && !parseFinite(times[1], s.to))) bad();
            else if (room(m.sections.size()) && fresh(sections)) m.sections.push_back(std::move(s));
        } else if (l.key == "tempo") {
            TempoDef t;
            if (!readTempo(value, t)) bad();
            else if (room(m.tempos.size())) m.tempos.push_back(t);
        } else if (l.key == "jump") {
            JumpDef j;
            if (!readJump(value, j)) bad();
            else if (room(m.jumps.size())) m.jumps.push_back(std::move(j));
        } else if (l.key == "enter") {
            EnterDef e;
            if (!readEnter(value, e)) bad();
            else if (room(m.enters.size())) m.enters.push_back(std::move(e));
        } else if (l.key == "stem") {
            StemDef s;
            s.name = id;
            s.clip.name = rest;
            if (!validId(id)) bad();
            else if (room(m.stemItems.size()) && fresh(ids)) m.stemItems.push_back(std::move(s));
        } else if (l.key == "group") {
            StemGroupDef g;
            g.name = id;
            if (!validId(id) || !readOrder(rest, g.order)) bad();
            else if (room(m.groups.size()) && fresh(ids)) m.groups.push_back(std::move(g));
        } else if (l.key == "parameter") {
            if (!validId(id) || !rest.empty()) bad();
            else if (fresh(ids)) own.push_back(l);
        } else {
            own.push_back(l); // curve
        }
    }
    ItemReader reader(parts, own, note);
    for (const EventLine& l : settings) {
        const size_t dot = l.key.find('.');
        const std::string_view id = l.key.substr(0, dot), key = l.key.substr(dot + 1);
        const std::string value(l.value);
        int r = -1;
        if (StemDef* s = named(m.stemItems, id)) r = setStem(*s, key, value);
        else if (StemGroupDef* g = named(m.groups, id)) r = setGroup(*g, key, value);
        else if (named(parts.params, id)) {
            reader.read(l);
            continue;
        } else {
            note(l.number, false, "'" + std::string(l.key) + "' ignored: this track has no '" + std::string(id) + "'");
            continue;
        }
        if (r < 0) note(l.number, false, "unknown key '" + std::string(l.key) + "' ignored");
        else if (r == 0) note(l.number, true, "bad value for " + std::string(l.key) + ": '" + value + "'");
    }
    m.params = std::move(parts.params);
    m.curves = std::move(parts.curves);
}

bool hasMusicItems(const MusicDef& m) {
    static const MusicDef d;
    return !m.tempos.empty() || !m.sections.empty() || !m.jumps.empty() || !m.enters.empty() || !m.params.empty() || !m.stemItems.empty() || !m.groups.empty() ||
           !m.curves.empty() || !m.tracks.empty() || m.order != d.order || m.gap != d.gap || m.repeats != d.repeats || m.stingerDuck != d.stingerDuck ||
           m.stingerAttack != d.stingerAttack || m.stingerRelease != d.stingerRelease;
}

void writeMusicItems(std::string& out, const MusicDef& m) {
    static const MusicDef d;
    const auto fill = [&](const FillDef& f) {
        if (!f.event.empty()) out += " fill " + f.event + ' ' + exactNumber(f.beats);
    };
    const auto key = [&](const std::string& id, const char* name, float value, float usual) {
        if (value != usual) out += id + '.' + name + ' ' + exactNumber(value) + '\n';
    };
    for (const TempoDef& t : m.tempos) out += "tempo " + exactNumber(t.at) + ' ' + exactNumber(t.bpm) + (t.beats ? ' ' + std::to_string(t.beats) : std::string()) + '\n';
    for (const MarkerDef& k : m.markers) out += "marker " + k.name + ' ' + exactNumber(k.at) + '\n';
    for (const SectionDef& s : m.sections) out += "section " + s.name + ' ' + exactNumber(s.from) + (s.to != 0.0f ? ' ' + exactNumber(s.to) : std::string()) + '\n';
    EventDef parts;
    parts.params = m.params;
    writeItems(out, parts, nullptr);
    static const StemDef stem;
    for (const StemDef& s : m.stemItems) {
        out += "stem " + s.name + (s.clip.name.empty() ? "" : " " + s.clip.name) + '\n';
        key(s.name, "volume", s.volume, stem.volume);
        key(s.name, "weight", s.weight, stem.weight);
        key(s.name, "chance", s.chance, stem.chance);
        if (!s.in.empty()) out += s.name + ".in " + s.in + '\n';
        key(s.name, "fade", s.fade, stem.fade);
    }
    static const StemGroupDef group;
    for (const StemGroupDef& g : m.groups) {
        out += "group " + g.name + ' ' + containerName(g.order) + '\n';
        if (g.count != group.count) out += g.name + ".count " + std::to_string(g.count) + '\n';
        if (g.everyPlay) out += g.name + ".every play\n";
        if (g.avoid != group.avoid) out += g.name + ".avoid " + std::to_string(g.avoid) + '\n';
        if (!g.in.empty()) out += g.name + ".in " + g.in + '\n';
        key(g.name, "weight", g.weight, group.weight);
        key(g.name, "chance", g.chance, group.chance);
    }
    parts.params.clear();
    parts.curves = m.curves;
    writeItems(out, parts, nullptr);
    static const JumpDef jump;
    for (const JumpDef& j : m.jumps) {
        out += "jump " + j.from + ' ' + j.to;
        if (j.at != jump.at) out += " at " + j.at;
        for (size_t i = 0; i < j.conditions.size(); ++i) {
            const ConditionDef& c = j.conditions[i];
            out += (i ? " and " : " if ") + c.param + ' ' + compareName(c.op) + ' ' + c.value;
        }
        if (j.chance != jump.chance) out += " chance " + exactNumber(j.chance);
        if (j.keep) out += " keep";
        if (j.fade != jump.fade) out += " fade " + exactNumber(j.fade);
        fill(j.fill);
        out += '\n';
    }
    for (const EnterDef& e : m.enters) {
        out += "enter " + e.from;
        if (!e.at.empty()) out += " at " + e.at;
        if (e.land == LandKind::Same) out += " land same";
        else if (e.land == LandKind::Section) out += " land section " + e.landName;
        else if (e.land == LandKind::Marker) out += " land marker " + e.landName;
        if (e.out >= 0.0f) out += " out " + exactNumber(e.out);
        if (e.in >= 0.0f) out += " in " + exactNumber(e.in);
        fill(e.fill);
        out += '\n';
    }
    if (!m.tracks.empty()) {
        out += "tracks";
        for (const std::string& t : m.tracks) out += ' ' + t;
        out += '\n';
    }
    const auto plain = [&](const char* name, float value, float usual) {
        if (value != usual) out += std::string(name) + ' ' + exactNumber(value) + '\n';
    };
    if (m.order != d.order) out += std::string("order ") + containerName(m.order) + '\n';
    plain("gap", m.gap, d.gap);
    if (m.repeats != d.repeats) out += "repeats " + std::to_string(m.repeats) + '\n';
    plain("stingerDuck", m.stingerDuck, d.stingerDuck);
    plain("stingerAttack", m.stingerAttack, d.stingerAttack);
    plain("stingerRelease", m.stingerRelease, d.stingerRelease);
}

} // namespace mkaudio
