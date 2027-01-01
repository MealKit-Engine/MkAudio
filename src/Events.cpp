#include "mkaudio/Events.h"

#include "EffectDefs.h"
#include "EventItems.h"
#include "EventText.h"
#include "MusicItems.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace mkaudio {
namespace {

// One event key: file name and EventDef field. Exact: a number of format 3, written so that it reads back the same
enum class Kind : uint8_t { Float, Exact, Bool, UInt, String, Clips, ContainerKind, StealKind, Weights, FalloffKind, Words, Color, Compress };
struct Key {
    const char* name;
    Kind kind;
    float EventDef::*f = nullptr;
    bool EventDef::*b = nullptr;
    uint32_t EventDef::*u = nullptr;
    std::string EventDef::*s = nullptr;
    bool own = false; // of this event alone: a preset doesn't hand it on
};

// Write order = the order of this table
const Key kKeys[] = {
    {"clips", Kind::Clips},
    {"weights", Kind::Weights},
    {"container", Kind::ContainerKind},
    {"param", Kind::String, nullptr, nullptr, nullptr, &EventDef::param},
    {"paramMin", Kind::Float, &EventDef::paramMin},
    {"paramMax", Kind::Float, &EventDef::paramMax},
    {"volume", Kind::Float, &EventDef::volume},
    {"volumeRandom", Kind::Float, &EventDef::volumeRandom},
    {"pitch", Kind::Float, &EventDef::pitch},
    {"pitchRandom", Kind::Float, &EventDef::pitchRandom},
    {"delay", Kind::Float, &EventDef::delay},
    {"delayRandom", Kind::Float, &EventDef::delayRandom},
    {"fadeIn", Kind::Float, &EventDef::fadeIn},
    {"fadeOut", Kind::Float, &EventDef::fadeOut},
    {"repeatMin", Kind::Float, &EventDef::repeatMin},
    {"repeatMax", Kind::Float, &EventDef::repeatMax},
    {"volumeAtMin", Kind::Float, &EventDef::volumeAtMin},
    {"volumeAtMax", Kind::Float, &EventDef::volumeAtMax},
    {"pitchAtMin", Kind::Float, &EventDef::pitchAtMin},
    {"pitchAtMax", Kind::Float, &EventDef::pitchAtMax},
    {"lowpassAtMin", Kind::Float, &EventDef::lowpassAtMin},
    {"lowpassAtMax", Kind::Float, &EventDef::lowpassAtMax},
    {"spatial", Kind::Bool, nullptr, &EventDef::spatial},
    {"minDistance", Kind::Float, &EventDef::minDistance},
    {"maxDistance", Kind::Float, &EventDef::maxDistance},
    {"falloff", Kind::FalloffKind},
    {"doppler", Kind::Float, &EventDef::doppler},
    {"bus", Kind::String, nullptr, nullptr, nullptr, &EventDef::bus},
    {"loop", Kind::Bool, nullptr, &EventDef::loop},
    {"stream", Kind::Bool, nullptr, &EventDef::stream},
    {"bank", Kind::String, nullptr, nullptr, nullptr, &EventDef::bank},
    {"priority", Kind::UInt, nullptr, nullptr, &EventDef::priority},
    {"maxInstances", Kind::UInt, nullptr, nullptr, &EventDef::maxInstances},
    {"steal", Kind::StealKind},
    {"cooldown", Kind::Float, &EventDef::cooldown},
    {"subtitle", Kind::String, nullptr, nullptr, nullptr, &EventDef::subtitle},
    {"subtitleSeconds", Kind::Float, &EventDef::subtitleSeconds},
    {"lineWait", Kind::Float, &EventDef::lineWait},
    {"occlusionVolume", Kind::Float, &EventDef::occlusionVolume},
    {"occlusionLowpass", Kind::Float, &EventDef::occlusionLowpass},
    // Format 3
    {"chance", Kind::Exact, &EventDef::chance},
    {"avoid", Kind::UInt, nullptr, nullptr, &EventDef::avoid},
    {"scatterMin", Kind::Exact, &EventDef::scatterMin},
    {"scatterMax", Kind::Exact, &EventDef::scatterMax},
    {"scatterHeight", Kind::Exact, &EventDef::scatterHeight},
    {"length", Kind::Exact, &EventDef::length},
    {"loopStart", Kind::Exact, &EventDef::loopStart},
    {"loudness", Kind::Exact, &EventDef::loudness},
    {"size", Kind::Exact, &EventDef::size},
    {"coneInner", Kind::Exact, &EventDef::coneInner},
    {"coneOuter", Kind::Exact, &EventDef::coneOuter},
    {"coneVolume", Kind::Exact, &EventDef::coneVolume},
    {"coneLowpass", Kind::Exact, &EventDef::coneLowpass},
    {"dialogue", Kind::String, nullptr, nullptr, nullptr, &EventDef::dialogue},
    {"speaker", Kind::String, nullptr, nullptr, nullptr, &EventDef::speaker},
    {"mouth", Kind::Bool, nullptr, &EventDef::mouth},
    {"compress", Kind::Compress, nullptr, nullptr, nullptr, &EventDef::compress},
    {"folder", Kind::String, nullptr, nullptr, nullptr, &EventDef::folder, true},
    {"tag", Kind::Words, nullptr, nullptr, nullptr, nullptr, true},
    {"color", Kind::Color, nullptr, nullptr, nullptr, nullptr, true},
};

const EventDef kDefaults;

const Key* findKey(std::string_view name) {
    static const std::unordered_map<std::string_view, const Key*> keys = [] {
        std::unordered_map<std::string_view, const Key*> out;
        for (const Key& k : kKeys) out.emplace(k.name, &k);
        return out;
    }();
    const auto at = keys.find(name);
    return at == keys.end() ? nullptr : at->second;
}

bool parseColor(const std::string& text, uint32_t& out) { // RRGGBB
    if (text.size() != 6 || text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return false;
    out = static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 16));
    return true;
}

bool parseCompress(const std::string& value, std::string& out) {
    const std::vector<std::string> words = splitWords(value);
    if (words.size() == 1 && (words[0] == "auto" || words[0] == "none")) {
        out = words[0] == "auto" ? std::string() : words[0];
        return true;
    }
    uint32_t amount = 0;
    if (words.size() != 2 || !parseUInt(words[1], amount)) return false;
    const bool vorbis = words[0] == "vorbis";
    if ((!vorbis && words[0] != "opus") || amount < (vorbis ? 1u : 16u) || amount > (vorbis ? 10u : 256u)) return false;
    out = words[0] + ' ' + std::to_string(amount);
    return true;
}

// Reads one key. false if the value is bad
bool setKey(EventDef& e, const Key& k, const std::string& value) {
    switch (k.kind) {
    case Kind::Float: return parseFinite(value, e.*k.f);
    case Kind::Exact: return parseFinite(value, e.*k.f);
    case Kind::Bool: return parseBool(value, e.*k.b);
    case Kind::UInt: return parseUInt(value, e.*k.u);
    case Kind::String: e.*k.s = value; return true;
    case Kind::Clips: e.clips = splitClips(value); return true;
    case Kind::ContainerKind: return parseContainer(value, e.container);
    case Kind::StealKind:
        if (value == "oldest") e.steal = Steal::Oldest;
        else if (value == "quietest") e.steal = Steal::Quietest;
        else if (value == "none") e.steal = Steal::None;
        else return false;
        return true;
    case Kind::Weights: return parseWeights(value, e.weights);
    case Kind::FalloffKind:
        if (value == "linear") e.falloff = Falloff::Linear;
        else if (value == "inverse") e.falloff = Falloff::Inverse;
        else if (value == "squared") e.falloff = Falloff::Squared;
        else return false;
        return true;
    case Kind::Words: e.tags = splitWords(value); return true;
    case Kind::Compress: return parseCompress(value, e.compress);
    case Kind::Color: e.hasColor = parseColor(value, e.color); return e.hasColor;
    }
    return false;
}

bool sameKey(const EventDef& a, const EventDef& b, const Key& k) {
    switch (k.kind) {
    case Kind::Float:
    case Kind::Exact: return a.*k.f == b.*k.f;
    case Kind::Bool: return a.*k.b == b.*k.b;
    case Kind::UInt: return a.*k.u == b.*k.u;
    case Kind::String:
    case Kind::Compress: return a.*k.s == b.*k.s;
    case Kind::Clips: return std::equal(a.clips.begin(), a.clips.end(), b.clips.begin(), b.clips.end(), [](const ClipRef& x, const ClipRef& y) { return x.name == y.name; });
    case Kind::ContainerKind: return a.container == b.container;
    case Kind::StealKind: return a.steal == b.steal;
    case Kind::Weights: return a.weights == b.weights;
    case Kind::FalloffKind: return a.falloff == b.falloff;
    case Kind::Words: return a.tags == b.tags;
    case Kind::Color: return a.hasColor == b.hasColor && (!a.hasColor || a.color == b.color);
    }
    return true;
}

void copyKey(const EventDef& from, EventDef& to, const Key& k) {
    switch (k.kind) {
    case Kind::Float:
    case Kind::Exact: to.*k.f = from.*k.f; break;
    case Kind::Bool: to.*k.b = from.*k.b; break;
    case Kind::UInt: to.*k.u = from.*k.u; break;
    case Kind::String:
    case Kind::Compress: to.*k.s = from.*k.s; break;
    case Kind::Clips: to.clips = from.clips; break;
    case Kind::ContainerKind: to.container = from.container; break;
    case Kind::StealKind: to.steal = from.steal; break;
    case Kind::Weights: to.weights = from.weights; break;
    case Kind::FalloffKind: to.falloff = from.falloff; break;
    case Kind::Words: to.tags = from.tags; break;
    case Kind::Color:
        to.color = from.color;
        to.hasColor = from.hasColor;
        break;
    }
}

// exact: numbers that read back the same
std::string keyText(const EventDef& e, const Key& k, bool exact = false) {
    switch (k.kind) {
    case Kind::Float: return exact ? exactNumber(e.*k.f) : number(e.*k.f);
    case Kind::Exact: return exactNumber(e.*k.f);
    case Kind::Bool: return e.*k.b ? "true" : "false";
    case Kind::UInt: return std::to_string(e.*k.u);
    case Kind::String: return e.*k.s;
    case Kind::Compress: return (e.*k.s).empty() ? "auto" : e.*k.s;
    case Kind::Clips: return clipNames(e.clips);
    case Kind::ContainerKind: return containerName(e.container);
    case Kind::StealKind: return stealName(e.steal);
    case Kind::Weights: {
        std::string value;
        if (evenWeights(e.weights)) return value;
        for (const float w : e.weights) value += (value.empty() ? "" : " ") + number(w);
        return value;
    }
    case Kind::FalloffKind: return falloffName(e.falloff);
    case Kind::Words: {
        std::string value;
        for (const std::string& tag : e.tags) value += (value.empty() || tag.empty() ? "" : " ") + tag;
        return value;
    }
    case Kind::Color: {
        char text[8];
        std::snprintf(text, sizeof(text), "%06x", static_cast<unsigned>(e.color & 0xFFFFFFu));
        return text;
    }
    }
    return {};
}

// A "key value" line if different from the default, or from the preset
void writeKey(std::string& out, const EventDef& e, const Key& k, const EventDef* base) {
    if (k.own) base = nullptr;
    if (sameKey(e, base ? *base : kDefaults, k)) return;
    // The range may come from a declared parameter of the preset, which is exact
    const bool exact = !e.base.empty() && (k.f == &EventDef::paramMin || k.f == &EventDef::paramMax);
    const std::string value = keyText(e, k, exact);
    if (base ? value == keyText(*base, k, exact) : value.empty() && (k.kind == Kind::Clips || k.kind == Kind::Weights || k.kind == Kind::Words)) return;
    out += k.name;
    if (!base || !value.empty()) out += " " + value; // from a preset, the key alone empties it
    out += "\n";
}

// `param` is declared too: its range is the declared one
const ParamDef* declaredParam(const EventDef& e) {
    if (!e.param.empty())
        for (const ParamDef& p : e.params)
            if (p.name == e.param) return &p;
    return nullptr;
}

void takeRange(EventDef& e) {
    if (const ParamDef* p = declaredParam(e)) {
        e.paramMin = p->min;
        e.paramMax = p->max;
    }
}

// Everything between two block headers
std::string eventLines(const EventDef& e, const EventDef* base) {
    std::string out;
    if (!e.base.empty()) out += "base " + e.base + "\n";
    const bool declared = declaredParam(e) != nullptr;
    for (const Key& k : kKeys)
        if (!declared || (k.f != &EventDef::paramMin && k.f != &EventDef::paramMax)) writeKey(out, e, k, base);
    writeItems(out, e, base);
    return out;
}

// Reads the lines of an event or preset on top of what its preset has. The name and base stay
void readEvent(EventDef& e, const EventDef* base, const std::vector<EventLine>& lines, const EventNote& note) {
    std::string name = std::move(e.name), from = std::move(e.base);
    e = base ? *base : EventDef{};
    e.name = std::move(name);
    e.base = std::move(from);
    if (base)
        for (const Key& k : kKeys)
            if (k.own) copyKey(kDefaults, e, k);
    ItemReader items(e, lines, note);
    for (const EventLine& l : lines) {
        if (const Key* k = findKey(l.key)) {
            const std::string value(l.value);
            if (!setKey(e, *k, value)) note(l.number, k->kind != Kind::Color, "bad value for " + std::string(l.key) + ": '" + value + "'");
        } else if (l.key == "base") { // read before (baseIn)
            if (!l.value.empty() && !validName(l.value)) note(l.number, true, "bad value for base: '" + std::string(l.value) + "'");
        } else if (!items.read(l)) {
            note(l.number, false, "unknown key '" + std::string(l.key) + "' ignored");
        }
    }
    takeRange(e);
}

// The preset the lines of a block ask for: the last good "base" line, null without one
const EventLine* baseIn(const std::vector<EventLine>& lines) {
    const EventLine* out = nullptr;
    for (const EventLine& l : lines)
        if (l.key == "base" && (l.value.empty() || validName(l.value))) out = &l;
    return out;
}

// "key value" of a trimmed line
EventLine splitLine(uint32_t number, std::string_view line) {
    const size_t space = line.find_first_of(" \t");
    return {number, line.substr(0, space), space == std::string_view::npos ? std::string_view() : trim(line.substr(space + 1))};
}

std::vector<EventLine> splitLines(std::string_view text) {
    std::vector<EventLine> out;
    while (!text.empty()) {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = trim(text.substr(0, end));
        if (!line.empty()) out.push_back(splitLine(static_cast<uint32_t>(out.size() + 1), line));
        text.remove_prefix(std::min(end + 1, text.size()));
    }
    return out;
}

bool parseQuantize(const std::string& text, Quantize& out) {
    if (text == "immediate") out = Quantize::Immediate;
    else if (text == "beat") out = Quantize::Beat;
    else if (text == "bar") out = Quantize::Bar;
    else return false;
    return true;
}

// Keys of the other blocks: -1 unknown, 0 bad value, 1 read. Dotted keys of a bus are read when all its effects are known
int setBusKey(BusDef& b, const std::string& key, const std::string& value) {
    if (key == "parent") b.parent = value;
    else if (key == "duckBy") b.duckBy = value;
    else if (key == "volume") return parseFinite(value, b.volume);
    else if (key == "reverb") return parseBool(value, b.reverb);
    else if (key == "limiter") return parseBool(value, b.limiter);
    else if (key == "compressor") return parseBool(value, b.compressor);
    else if (key == "sidechain") b.sidechain = value;
    else if (key == "vca") {
        if (!validName(value)) return 0;
        b.vca = value;
    }
    else if (key == "sub") return parseFinite(value, b.sub);
    else if (key == "send") {
        if (b.sends.size() >= kMaxItems) return 0;
        return readSend(b.sends, value);
    } else if (key == "effect") {
        const std::vector<std::string> words = splitWords(value);
        EffectKind kind = EffectKind::Eq;
        if (words.size() != 2 || !validId(words[0]) || !effectNamed(words[1], kind) || b.effects.size() >= kMaxItems) return 0;
        for (const EffectDef& e : b.effects)
            if (e.id == words[0]) return 0;
        b.effects.push_back(defaultEffect(kind));
        b.effects.back().id = words[0];
    } else if (const BusKey* k = busKeyNamed(key)) {
        return k->value == &BusDef::hdrWindow || k->value == &BusDef::hdrRelease ? parseFinite(value, b.*k->value) : parseFinite(value, b.*k->value);
    } else {
        return -1;
    }
    return 1;
}

// "wood volume 0.35 lowpass 1200"
bool readMaterial(const std::string& value, MaterialDef& out) {
    const std::vector<std::string> words = splitWords(value);
    if (words.empty() || words.size() % 2 == 0 || !validName(words[0])) return false;
    out.name = words[0];
    for (size_t i = 1; i < words.size(); i += 2)
        if ((words[i] != "volume" && words[i] != "lowpass") || !parseFinite(words[i + 1], words[i] == "volume" ? out.volume : out.lowpass)) return false;
    return true;
}

int setSnapshotKey(SnapshotDef& s, const std::string& key, const std::string& value) {
    if (key == "fade") return parseFinite(value, s.fade);
    if (key == "output") return parseBool(value, s.output);
    if (key == "priority") {
        float v = 0.0f;
        if (!parseFinite(value, v) || v != std::floor(v) || std::fabs(v) > 1e6f) return 0;
        s.priority = static_cast<int>(v);
        return 1;
    }
    if (key == "set") { // "<bus> <what> <value>", the last one of a bus and what
        const std::vector<std::string> words = splitWords(value);
        float v = 0.0f;
        bool on = false;
        if (words.size() != 3 || !validName(words[0]) || !validName(words[1])) return 0;
        if (!parseFinite(words[2], v)) {
            if (!parseBool(words[2], on)) return 0;
            v = on ? 1.0f : 0.0f;
        }
        for (SnapshotSet& set : s.sets)
            if (set.bus == words[0] && set.what == words[1]) {
                set.value = v;
                return 1;
            }
        s.sets.push_back({words[0], words[1], v});
        return 1;
    }
    if (key != "volume" && key != "lowpass") return -1;
    const size_t sp = value.find(' '); // "<bus> <value>"
    if (sp == std::string::npos) return 0;
    const std::string bus = value.substr(0, sp);
    float v = 0.0f;
    if (!validName(bus) || !parseFinite(std::string(trim(std::string_view(value).substr(sp + 1))), v)) return 0;
    SnapshotBus* sb = nullptr;
    for (SnapshotBus& existing : s.buses)
        if (existing.bus == bus) sb = &existing;
    if (!sb) {
        s.buses.emplace_back();
        sb = &s.buses.back();
        sb->bus = bus;
    }
    (key == "volume" ? sb->volume : sb->lowpass) = v;
    return 1;
}

int setMusicKey(MusicDef& m, const std::string& key, const std::string& value) {
    if (key == "stems") m.stems = splitClips(value);
    else if (key == "stemParam") m.stemParam = value;
    else if (key == "bus") m.bus = value;
    else if (key == "bpm") {
        float v = 0.0f;
        if (!parseFinite(value, v) || v <= 0.0f) return 0;
        m.bpm = v;
    } else if (key == "beatsPerBar") {
        uint32_t v = 0;
        if (!parseUInt(value, v) || v == 0) return 0;
        m.beatsPerBar = v;
    }
    else if (key == "offset") return parseFinite(value, m.offset);
    else if (key == "transition") return parseQuantize(value, m.transition);
    else if (key == "crossfade") return parseFinite(value, m.crossfade);
    else if (key == "paramMin") return parseFinite(value, m.paramMin);
    else if (key == "paramMax") return parseFinite(value, m.paramMax);
    else if (key == "stemFade") return parseFinite(value, m.stemFade);
    else if (key == "volume") return parseFinite(value, m.volume);
    else if (key == "loop") return parseBool(value, m.loop);
    else if (key == "loopStart") return parseFinite(value, m.loopStart);
    else if (key == "loopEnd") return parseFinite(value, m.loopEnd);
    else return -1;
    return 1;
}

// UTF-8 path (C++20: a char8_t string instead of u8path)
std::filesystem::path pathOf(const std::string& utf8) { return std::filesystem::path(std::u8string(utf8.begin(), utf8.end())); }

} // namespace

// "parameter" and "curve" lines of a mixbus or snapshot block and the "<id>.<key>" lines of those parameters, read as those of an event
void readValueItems(std::vector<ParamDef>& params, std::vector<CurveDef>& curves, const std::vector<EventLine>& lines, const char* what, const EventNote& note) {
    EventDef parts;
    ItemReader reader(parts, lines, note);
    for (const EventLine& l : lines) {
        const size_t dot = l.key.find('.');
        if (dot == std::string_view::npos) continue;
        const std::string_view id = l.key.substr(0, dot);
        if (std::any_of(parts.params.begin(), parts.params.end(), [&](const ParamDef& p) { return p.name == id; })) reader.read(l);
        else note(l.number, false, "'" + std::string(l.key) + "' ignored: this " + what + " has no parameter '" + std::string(id) + "'");
    }
    params = std::move(parts.params);
    curves = std::move(parts.curves);
}

void writeValueItems(std::string& out, const std::vector<ParamDef>& params, const std::vector<CurveDef>& curves) {
    if (params.empty() && curves.empty()) return;
    EventDef parts;
    parts.params = params;
    parts.curves = curves;
    writeItems(out, parts, nullptr);
}

const char* falloffName(Falloff f) { return f == Falloff::Inverse ? "inverse" : f == Falloff::Squared ? "squared" : "linear"; }
const char* stealName(Steal s) { return s == Steal::Quietest ? "quietest" : s == Steal::None ? "none" : "oldest"; }
const char* quantizeName(Quantize q) { return q == Quantize::Immediate ? "immediate" : q == Quantize::Beat ? "beat" : "bar"; }

bool validName(std::string_view name) {
    if (name.empty()) return false;
    for (const char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

std::string voicePath(std::string_view clip, std::string_view language) {
    constexpr std::string_view kVoices = "voices/";
    if (language.empty() || !clip.starts_with(kVoices)) return std::string(clip);
    return std::string(kVoices) + std::string(language) + '/' + std::string(clip.substr(kVoices.size()));
}

void applyVcas(EventFile& file) {
    for (BusDef& b : file.buses) {
        const auto at = std::find_if(file.vcas.begin(), file.vcas.end(), [&](const VcaDef& v) { return v.name == b.vca; });
        b.vcaVolume = at == file.vcas.end() ? 1.0f : at->volume;
    }
}

bool parseEvents(std::string_view text, EventFile& out, std::vector<ParseMessage>* messages) {
    out = {};
    auto note = [&](uint32_t line, bool error, std::string msg) {
        if (messages) messages->push_back({line, error, std::move(msg)});
    };
    if (text.size() >= 3 && static_cast<unsigned char>(text[0]) == 0xEF && static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF)
        text.remove_prefix(3); // BOM
    enum class Block { None, Event, Bus, Snapshot, Music, Skip } block = Block::None;
    struct Lines { // of an event or preset, read when all presets are known
        bool preset;
        size_t index;
        std::vector<EventLine> lines;
    };
    std::vector<Lines> blocks;
    struct BusLine {
        size_t bus;
        EventLine line;
    };
    std::vector<BusLine> busLines; // "<effect>.<key>" and "<parameter>.<key>"
    std::map<size_t, std::vector<EventLine>> busValues, snapshotValues; // "parameter" and "curve" lines, by block; of a snapshot its "<id>.<key>" too
    std::map<size_t, std::vector<EventLine>> musicLines; // by track
    std::unordered_set<std::string> names; // "<header> <name>" of every block so far
    bool ours = true; // not a file of another kind
    uint32_t lineNo = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string_view::npos) end = text.size();
        const std::string_view line = trim(text.substr(pos, end - pos));
        pos = end + 1;
        ++lineNo;
        if (line.empty() || line[0] == '#') continue;
        const EventLine parts = splitLine(lineNo, line);

        if (parts.key == "@format") { // "@format audio-events <N>"
            const std::string value(parts.value);
            const size_t sp = value.find(' ');
            const std::string kind = value.substr(0, sp);
            uint32_t version = 0;
            if (kind != kEventsFormatKind) {
                note(lineNo, true, "this is a '" + kind + "' file, not " + kEventsFormatKind);
                ours = false;
                break;
            }
            if (sp == std::string::npos || !parseUInt(value.substr(sp + 1), version) || version == 0) note(lineNo, false, "bad format line");
            else if (version > kEventsFormatVersion)
                note(lineNo, false, "written in format " + std::to_string(version) + ", this reads up to " + std::to_string(kEventsFormatVersion) +
                                        " - unknown keys are ignored");
            continue;
        }
        const bool preset = parts.key == "preset";
        if (preset || parts.key == "event" || parts.key == "mixbus" || parts.key == "snapshot" || parts.key == "music") { // block header ("bus" is a key inside events, so bus blocks are mixbus)
            const std::string key(parts.key), value(parts.value);
            const bool valid = validName(value);
            if (!valid || !names.insert(key + ' ' + value).second) {
                note(lineNo, true, std::string(valid ? "duplicate " : "invalid ") + key + " name '" + value + "' skipped");
                block = Block::Skip;
                continue;
            }
            if (preset || key == "event") {
                std::vector<EventDef>& defs = preset ? out.presets : out.events;
                defs.emplace_back();
                defs.back().name = value;
                blocks.push_back({preset, defs.size() - 1, {}});
                block = Block::Event;
            } else if (key == "mixbus") {
                out.buses.emplace_back();
                out.buses.back().name = value;
                block = Block::Bus;
            } else if (key == "snapshot") {
                out.snapshots.emplace_back();
                out.snapshots.back().name = value;
                block = Block::Snapshot;
            } else {
                out.music.emplace_back();
                out.music.back().name = value;
                block = Block::Music;
            }
            continue;
        }
        if (block == Block::Skip) continue;
        if (block == Block::Event) {
            blocks.back().lines.push_back(parts);
            continue;
        }
        const std::string key(parts.key), value(parts.value);
        if (block == Block::Music && isMusicItem(parts.key)) { // read when all of the block is known
            musicLines[out.music.size() - 1].push_back(parts);
            continue;
        }
        if (block == Block::None && key == "material") { // no block of its own: an older reader would take the lines in it for the block before
            MaterialDef m;
            if (readMaterial(value, m)) out.materials.push_back(std::move(m));
            else note(lineNo, true, "bad value for material: '" + value + "'");
            continue;
        }
        if (block == Block::None && key == "vca") {
            const std::vector<std::string> words = splitWords(value);
            VcaDef v;
            if (words.size() == 2 && validName(words[0]) && parseFinite(words[1], v.volume) && v.volume >= 0.0f &&
                std::none_of(out.vcas.begin(), out.vcas.end(), [&](const VcaDef& o) { return o.name == words[0]; })) {
                v.name = words[0];
                out.vcas.push_back(std::move(v));
            } else note(lineNo, true, "bad value for vca: '" + value + "'");
            continue;
        }
        if (block == Block::None) {
            note(lineNo, true, "'" + key + "' before the first event, mixbus, snapshot or music");
            continue;
        }
        if ((block == Block::Bus || block == Block::Snapshot) && (key == "parameter" || key == "curve" || (block == Block::Snapshot && key.find('.') != std::string::npos))) {
            (block == Block::Bus ? busValues : snapshotValues)[block == Block::Bus ? out.buses.size() - 1 : out.snapshots.size() - 1].push_back(parts);
            continue;
        }
        if (block == Block::Bus && key.find('.') != std::string::npos) {
            busLines.push_back({out.buses.size() - 1, parts});
            continue;
        }
        const int r = block == Block::Bus        ? setBusKey(out.buses.back(), key, value)
                      : block == Block::Snapshot ? setSnapshotKey(out.snapshots.back(), key, value)
                                                 : setMusicKey(out.music.back(), key, value);
        const char* what = block == Block::Bus ? "bus" : block == Block::Snapshot ? "snapshot" : "music";
        if (r < 0) note(lineNo, false, std::string("unknown ") + what + " key '" + key + "' ignored");
        else if (r == 0) note(lineNo, true, "bad value for " + key + ": '" + value + "'");
    }

    // Which dotted lines of a bus are a parameter's: those with the name of one that isn't an effect's
    std::erase_if(busLines, [&](const BusLine& l) {
        const auto values = busValues.find(l.bus);
        if (values == busValues.end()) return false;
        const std::string_view id = l.line.key.substr(0, l.line.key.find('.'));
        const std::vector<EffectDef>& effects = out.buses[l.bus].effects;
        if (std::any_of(effects.begin(), effects.end(), [&](const EffectDef& e) { return e.id == id; })) return false;
        const bool declared = std::any_of(values->second.begin(), values->second.end(), [&](const EventLine& v) { return v.key == "parameter" && v.value == id; });
        if (declared) values->second.push_back(l.line);
        return declared;
    });
    for (const BusLine& l : busLines) {
        std::vector<EffectDef>& effects = out.buses[l.bus].effects;
        const size_t dot = l.line.key.find('.');
        const auto at = std::find_if(effects.begin(), effects.end(), [&](const EffectDef& e) { return e.id == l.line.key.substr(0, dot); });
        const std::string key(l.line.key), value(l.line.value);
        const int r = at == effects.end() ? -1 : setEffectValue(*at, l.line.key.substr(dot + 1), value);
        if (at == effects.end()) note(l.line.number, false, "'" + key + "' ignored: this bus has no effect '" + key.substr(0, dot) + "'");
        else if (r < 0) note(l.line.number, false, "unknown bus key '" + key + "' ignored");
        else if (r == 0) note(l.line.number, true, "bad value for " + key + ": '" + value + "'");
    }

    const EventNote noted = note;
    for (const auto& [track, lines] : musicLines) readMusicItems(out.music[track], lines, noted);
    for (const auto& [i, lines] : busValues) readValueItems(out.buses[i].params, out.buses[i].curves, lines, "bus", noted);
    for (const auto& [i, lines] : snapshotValues) readValueItems(out.snapshots[i].params, out.snapshots[i].curves, lines, "snapshot", noted);

    // Presets first, each after the one it is made from
    std::vector<size_t> presetLines(out.presets.size());
    for (size_t i = 0; i < blocks.size(); ++i) {
        const Lines& b = blocks[i];
        if (b.preset) presetLines[b.index] = i;
        if (const EventLine* l = baseIn(b.lines)) (b.preset ? out.presets : out.events)[b.index].base = std::string(l->value);
    }
    const PresetGraph graph(out.presets);
    for (const uint32_t i : graph.order) readEvent(out.presets[i], graph.baseOfPreset(i), blocks[presetLines[i]].lines, noted);
    for (const Lines& b : blocks) {
        EventDef& def = (b.preset ? out.presets : out.events)[b.index];
        if (!b.preset) readEvent(def, graph.baseOf(def), b.lines, noted);
        if (def.base.empty()) continue;
        const uint32_t at = baseIn(b.lines)->number;
        if (graph.find(def.base) < 0) note(at, true, "no preset '" + def.base + "'");
        else if (b.preset && graph.loops[b.index]) note(at, true, "preset '" + def.name + "' is made from itself: its base is ignored");
    }
    applyVcas(out);
    if (messages) std::stable_sort(messages->begin(), messages->end(), [](const ParseMessage& a, const ParseMessage& b) { return a.line < b.line; });
    return ours;
}

uint32_t eventsFormatOf(const EventFile& file) {
    if (!file.presets.empty() || !file.materials.empty() || !file.vcas.empty()) return 3;
    const BusDef bus;
    for (const BusDef& b : file.buses)
        if (!b.params.empty() || !b.curves.empty() || !b.vca.empty() || !b.effects.empty() || !b.sends.empty() || b.hdrWindow != bus.hdrWindow || b.hdrRelease != bus.hdrRelease || b.sub != bus.sub) return 3;
    for (const SnapshotDef& s : file.snapshots)
        if (s.priority != 0 || s.output || !s.sets.empty() || !s.params.empty() || !s.curves.empty()) return 3;
    for (const MusicDef& m : file.music)
        if (!m.markers.empty() || hasMusicItems(m)) return 3;
    const Key* const added = findKey("chance"); // the first key of format 3
    for (const EventDef& e : file.events) {
        if (!e.base.empty() || hasItems(e) || e.container == Container::Shuffle || e.container == Container::Layer) return 3;
        for (const Key* k = added; k != std::end(kKeys); ++k)
            if (!sameKey(e, kDefaults, *k)) return 3;
    }
    return 2;
}

std::string writeEvents(const EventFile& file) {
    const uint32_t version = eventsFormatOf(file);
    std::string out = version < 3 ? "# MealKit audio events. Edit them in MkAudio or by hand: \"event|mixbus|snapshot|music <name>\", then \"key value\" lines.\n"
                                  : "# MealKit audio events. Edit them in MkAudio or by hand: \"preset|mixbus|snapshot|music|event <name>\", then \"key value\" lines; "
                                    "\"<id>.<key> value\" sets a part of an event.\n";
    out += std::string("@format ") + kEventsFormatKind + " " + std::to_string(version) + "\n";
    if (!file.materials.empty()) out += "\n";
    static const MaterialDef defaultMaterial;
    for (const MaterialDef& m : file.materials) {
        out += "material " + m.name;
        if (m.volume != defaultMaterial.volume) out += " volume " + exactNumber(m.volume);
        if (m.lowpass != defaultMaterial.lowpass) out += " lowpass " + exactNumber(m.lowpass);
        out += "\n";
    }
    if (!file.vcas.empty()) out += "\n";
    for (const VcaDef& v : file.vcas) out += "vca " + v.name + " " + exactNumber(v.volume) + "\n";
    const PresetGraph graph(file.presets);
    for (size_t i = 0; i < file.presets.size(); ++i) // first, so an older reader doesn't take their lines for the block before
        out += "\npreset " + file.presets[i].name + "\n" + eventLines(file.presets[i], graph.baseOfPreset(i));
    static const BusDef defaultBus;
    for (const BusDef& b : file.buses) {
        out += "\nmixbus " + b.name + "\n";
        if (b.parent != defaultBus.parent) out += "parent " + b.parent + "\n";
        if (b.volume != defaultBus.volume) out += "volume " + number(b.volume) + "\n";
        if (b.reverb != defaultBus.reverb) out += std::string("reverb ") + (b.reverb ? "true" : "false") + "\n";
        if (b.duckBy != defaultBus.duckBy) out += "duckBy " + b.duckBy + "\n";
        if (b.duckVolume != defaultBus.duckVolume) out += "duckVolume " + number(b.duckVolume) + "\n";
        if (b.duckAttack != defaultBus.duckAttack) out += "duckAttack " + number(b.duckAttack) + "\n";
        if (b.duckRelease != defaultBus.duckRelease) out += "duckRelease " + number(b.duckRelease) + "\n";
        if (b.limiter != defaultBus.limiter) out += std::string("limiter ") + (b.limiter ? "true" : "false") + "\n";
        if (b.ceiling != defaultBus.ceiling) out += "ceiling " + number(b.ceiling) + "\n";
        if (b.compressor != defaultBus.compressor) out += std::string("compressor ") + (b.compressor ? "true" : "false") + "\n";
        if (b.sidechain != defaultBus.sidechain) out += "sidechain " + b.sidechain + "\n";
        if (!b.vca.empty()) out += "vca " + b.vca + "\n";
        for (const BusKey& k : busKeys().first(kBusEffectKeys))
            if (b.*k.value != defaultBus.*k.value) out += std::string(k.key.name) + " " + number(b.*k.value) + "\n";
        if (b.hdrWindow != defaultBus.hdrWindow) out += "hdrWindow " + exactNumber(b.hdrWindow) + "\n";
        if (b.hdrRelease != defaultBus.hdrRelease) out += "hdrRelease " + exactNumber(b.hdrRelease) + "\n";
        if (b.sub != defaultBus.sub) out += "sub " + exactNumber(b.sub) + "\n";
        for (const EffectDef& e : b.effects) {
            out += "effect " + e.id + " " + effectName(e.kind) + "\n";
            writeEffectValues(out, e, defaultEffect(e.kind));
        }
        for (const SendDef& s : b.sends) out += "send " + s.bus + " " + exactNumber(s.amount) + "\n";
        writeValueItems(out, b.params, b.curves);
    }
    static const SnapshotDef defaultSnapshot;
    for (const SnapshotDef& sn : file.snapshots) {
        out += "\nsnapshot " + sn.name + "\n";
        if (sn.fade != defaultSnapshot.fade) out += "fade " + number(sn.fade) + "\n";
        if (sn.priority != 0) out += "priority " + std::to_string(sn.priority) + "\n";
        if (sn.output) out += "output true\n";
        for (const SnapshotBus& sb : sn.buses) {
            if (sb.volume != 1.0f) out += "volume " + sb.bus + " " + number(sb.volume) + "\n";
            if (sb.lowpass != 0.0f) out += "lowpass " + sb.bus + " " + number(sb.lowpass) + "\n";
        }
        for (const SnapshotSet& set : sn.sets) out += "set " + set.bus + " " + set.what + " " + exactNumber(set.value) + "\n";
        writeValueItems(out, sn.params, sn.curves);
    }
    static const MusicDef d;
    for (const MusicDef& mu : file.music) {
        out += "\nmusic " + mu.name + "\n";
        std::string stems;
        for (const ClipRef& c : mu.stems) stems += (stems.empty() ? "" : " ") + c.name;
        if (!stems.empty()) out += "stems " + stems + "\n";
        const auto num = [&](const char* key, float v, float def) {
            if (v != def) out += std::string(key) + " " + number(v) + "\n";
        };
        num("bpm", mu.bpm, d.bpm);
        if (mu.beatsPerBar != d.beatsPerBar) out += "beatsPerBar " + std::to_string(mu.beatsPerBar) + "\n";
        num("offset", mu.offset, d.offset);
        if (mu.transition != d.transition) out += std::string("transition ") + quantizeName(mu.transition) + "\n";
        num("crossfade", mu.crossfade, d.crossfade);
        if (mu.stemParam != d.stemParam) out += "stemParam " + mu.stemParam + "\n";
        num("paramMin", mu.paramMin, d.paramMin);
        num("paramMax", mu.paramMax, d.paramMax);
        num("stemFade", mu.stemFade, d.stemFade);
        num("volume", mu.volume, d.volume);
        if (mu.bus != d.bus) out += "bus " + mu.bus + "\n";
        if (mu.loop != d.loop) out += std::string("loop ") + (mu.loop ? "true" : "false") + "\n";
        num("loopStart", mu.loopStart, d.loopStart);
        num("loopEnd", mu.loopEnd, d.loopEnd);
        writeMusicItems(out, mu);
    }
    for (const EventDef& e : file.events) out += "\nevent " + e.name + "\n" + eventLines(e, graph.baseOf(e));
    return out;
}

bool loadEventFile(const std::string& path, EventFile& out, std::vector<ParseMessage>* messages) {
    std::ifstream in(pathOf(path), std::ios::binary);
    if (!in) {
        out = {};
        return false;
    }
    std::ostringstream text;
    text << in.rdbuf();
    return parseEvents(text.str(), out, messages);
}

// The comment lines of the file being replaced, put into the new text: before the line each stood above. A comment inside a block whose
// line is no longer written (a value back at its default) goes under the block's first line; one of a block that is gone goes with it.
namespace {
struct CommentLine {
    std::string block, text; // block: "event <name>", "mixbus <name>" ...; empty before the first
};

std::vector<CommentLine> commentLines(std::string_view text) {
    std::vector<CommentLine> out;
    std::string block;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        const size_t start = line.find_first_not_of(" \t\r");
        if (start == std::string_view::npos) continue;
        line = line.substr(start, line.find_last_not_of(" \t\r") + 1 - start);
        const std::string_view word = line.substr(0, line.find_first_of(" \t"));
        if (word == "preset" || word == "mixbus" || word == "snapshot" || word == "music" || word == "event") block = line;
        out.push_back({block, std::string(line)});
    }
    return out;
}

std::string keepComments(std::string_view before, const std::string& written) {
    const std::vector<CommentLine> old = commentLines(before);
    const std::vector<CommentLine> lines = commentLines(written);
    const auto wordOf = [](const std::string& l) { return l.substr(0, l.find_first_of(" \t")); };
    std::vector<std::vector<std::string>> above(lines.size() + 1); // [n]: comments written above the n-th line that isn't empty
    std::vector<std::string> pending;
    std::string pendingBlock;
    const auto place = [&](const CommentLine* anchor) {
        size_t at = lines.size(), header = lines.size(), sameWord = lines.size();
        if (anchor) {
            // Above a block's first line, the comment belongs to that block, else to the one it stood in
            const std::string& block = anchor->block == anchor->text ? anchor->block : pendingBlock;
            for (size_t i = 0; i < lines.size(); ++i) {
                if (lines[i].block != block) continue;
                if (header == lines.size()) header = i;
                if (lines[i].text == anchor->text) {
                    at = i;
                    break;
                }
                if (sameWord == lines.size() && wordOf(lines[i].text) == wordOf(anchor->text)) sameWord = i;
            }
            if (at == lines.size()) at = sameWord;
            if (at == lines.size() && header < lines.size()) at = block.empty() ? header : header + 1;
            if (at == lines.size() && !block.empty()) return pending.clear(); // the block is gone
        }
        above[at].insert(above[at].end(), pending.begin(), pending.end());
        pending.clear();
    };
    for (const CommentLine& l : old) {
        if (l.text[0] == '#') {
            if (l.text.rfind("# MealKit audio events.", 0) == 0) continue; // the line writeEvents makes itself
            if (pending.empty()) pendingBlock = l.block;
            pending.push_back(l.text);
        } else if (!pending.empty()) place(&l);
    }
    if (!pending.empty()) place(nullptr);

    std::string out;
    size_t n = 0;
    std::string_view rest = written;
    while (!rest.empty()) {
        const size_t end = rest.find('\n');
        const std::string_view line = rest.substr(0, end);
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (line.find_first_not_of(" \t\r") != std::string_view::npos)
            for (const std::string& c : above[n++]) (out += c) += '\n';
        (out += line) += '\n';
    }
    for (const std::string& c : above[lines.size()]) (out += c) += '\n';
    return out;
}
} // namespace

bool saveEventFile(const std::string& path, const EventFile& file) {
    const std::filesystem::path target = pathOf(path);
    std::filesystem::path temp = target;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        std::string text = writeEvents(file);
        std::ifstream in(target, std::ios::binary);
        if (in) {
            std::ostringstream before;
            before << in.rdbuf();
            text = keepComments(before.str(), text);
        }
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return false;
    }
    std::error_code ec;
    std::filesystem::rename(temp, target, ec); // same folder, so it's a swap
    if (ec) std::filesystem::remove(temp, ec);
    return !ec;
}

void resolveClips(EventFile& file, const std::function<std::string(const std::string&)>& resolve) {
    forEachFile(file, [&](ClipRef& c) { c.file = resolve(c.name); });
}

// ---------------------------------------------------------------- Presets
const EventDef* findPreset(const EventFile& file, std::string_view name) {
    for (const EventDef& p : file.presets)
        if (p.name == name) return &p;
    return nullptr;
}

namespace {

// Puts what an event sets itself (eventLines) on top of another base. Clips keep the files they were resolved to
void rebase(EventDef& e, const EventDef* base, const std::string& own, const EventNote& note) {
    std::unordered_map<std::string, std::string> files;
    const auto keep = [&](const ClipRef& c) {
        if (!c.file.empty()) files.emplace(c.name, c.file);
    };
    forEachClip(std::as_const(e), keep);
    forEachImpulse(std::as_const(e.effects), keep);
    readEvent(e, base, splitLines(own), note);
    const auto give = [&](ClipRef& c) {
        if (const auto at = files.find(c.name); c.file.empty() && at != files.end()) c.file = at->second;
    };
    forEachClip(e, give);
    forEachImpulse(e.effects, give);
}

} // namespace

bool changePreset(EventFile& file, std::string_view name, const EventDef& preset, std::vector<std::string>* lost) {
    const EventDef* const old = findPreset(file, name);
    if (!old || !validName(preset.name) || (preset.name != name && findPreset(file, preset.name))) return false;
    const size_t changed = static_cast<size_t>(old - file.presets.data());
    const EventDef next = preset; // may be part of the file
    const std::string from(name);

    // Everything made from it, with what it sets itself
    struct Made {
        EventDef* def;
        std::string own;
    };
    std::vector<Made> made;
    std::vector<EventDef> presets = file.presets; // the new ones
    presets[changed] = next;
    if (next.name != from)
        for (EventDef& p : presets)
            if (p.base == from) p.base = next.name;
    const PresetGraph graph(presets);
    if (graph.loops[changed]) return false;
    const PresetGraph before(file.presets);
    std::vector<bool> follows(presets.size(), false);
    follows[changed] = true;
    for (const uint32_t i : graph.order)
        if (i != changed && !graph.loops[i] && graph.bases[i] >= 0 && follows[static_cast<size_t>(graph.bases[i])]) {
            follows[i] = true;
            made.push_back({&presets[i], eventLines(file.presets[i], before.baseOfPreset(i))});
        }
    for (EventDef& e : file.events) {
        const int at = e.base.empty() ? -1 : before.find(e.base);
        if (at < 0 || !follows[static_cast<size_t>(at)]) continue;
        made.push_back({&e, eventLines(e, before.baseOf(e))});
        if (e.base == from) e.base = next.name;
    }
    for (Made& m : made) {
        const std::string& who = m.def->name;
        rebase(*m.def, graph.baseOf(*m.def), m.own, [&](uint32_t, bool, std::string text) {
            if (lost) lost->push_back(who + ": " + text);
        });
    }
    file.presets = std::move(presets);
    return true;
}

bool setBase(const EventFile& file, EventDef& event, std::string_view base, std::vector<std::string>* lost) {
    if (base.empty()) {
        event.base.clear();
        return true;
    }
    const EventDef* const next = findPreset(file, base);
    if (!next) return false;
    const std::string own = eventLines(event, event.base.empty() ? nullptr : findPreset(file, event.base));
    event.base = std::string(base);
    rebase(event, next, own, [&](uint32_t, bool, std::string text) {
        if (lost) lost->push_back(event.name + ": " + text);
    });
    return true;
}

void applyChange(const EventFile& file, const EventDef& before, const EventDef& after, EventDef& target, std::vector<std::string>* lost) {
    if (before.base != after.base && !setBase(file, target, after.base, lost)) target.base = after.base; // not there: no preset, as in a file
    const auto baseOf = [&](const EventDef& e) { return e.base.empty() ? nullptr : findPreset(file, e.base); };
    const EventDef *const beforeBase = baseOf(before), *const afterBase = baseOf(after), *const targetBase = baseOf(target);
    const auto lose = [&](const std::string& text) {
        if (lost) lost->push_back(target.name + ": " + text);
    };
    const auto from = [](const EventDef* base, const Key& k) -> const EventDef& { return base && !k.own ? *base : kDefaults; };
    const bool declared = declaredParam(after) != nullptr, sameClips = sameKey(target, before, *findKey("clips"));
    for (const Key& k : kKeys) {
        if (declared && (k.f == &EventDef::paramMin || k.f == &EventDef::paramMax)) continue; // comes with the declaration
        const bool own = !sameKey(after, from(afterBase, k), k);
        if (sameKey(before, after, k) || (!own && sameKey(before, from(beforeBase, k), k))) continue; // or another preset did it
        if ((k.kind == Kind::Clips || k.kind == Kind::Weights) && !sameClips) {
            lose(std::string("'") + k.name + "' left out: this event has other clips");
            continue;
        }
        copyKey(own ? after : from(targetBase, k), target, k);
    }
    applyItems(before, beforeBase, after, afterBase, target, targetBase, lose);
    takeRange(target);
}

} // namespace mkaudio
