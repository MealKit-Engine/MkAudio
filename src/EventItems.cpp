#include "EventItems.h"

#include "EffectDefs.h"
#include "EventText.h"
#include "MusicItems.h" // compareName
#include "SynthDefs.h"
#include "mkaudio/Check.h" // kMaxNesting

#include <algorithm>
#include <cmath>
#include <iterator>
#include <type_traits>
#include <utility>

namespace mkaudio {
namespace {

constexpr size_t kMaxPoints = 256; // of one curve
constexpr std::string_view kReservedId = "send"; // "send.<bus>" is a curve target, not a part

bool plainWord(std::string_view text) { return validName(text) && text.find('.') == std::string_view::npos; }

// Names in the order of the enum
const char* const kContainers[] = {"random", "switch", "blend", "sequence", "shuffle", "layer"};
const char* const kShapes[] = {"linear", "hold", "smooth", "in", "out", "exp"};
const char* const kSources[] = {"game", "distance", "angle", "speed"};
const char* const kModulators[] = {"lfo", "adsr", "follower"};
const char* const kLfoShapes[] = {"sine", "triangle", "square", "saw", "random", "noise"};
const char* const kParts[] = {"body", "start", "end"};
const char* const kNodes[] = {"clip", "group", "track", "synth"}; // headers

template <class E, size_t N>
const char* nameOf(const char* const (&names)[N], E value) {
    const size_t i = static_cast<size_t>(value);
    return names[i < N ? i : 0];
}
template <class E, size_t N>
bool parseName(const char* const (&names)[N], std::string_view text, E& out) {
    for (size_t i = 0; i < N; ++i)
        if (text == names[i]) {
            out = static_cast<E>(i);
            return true;
        }
    return false;
}

// ---------------------------------------------------------------- Dotted keys
bool readValue(const std::string& text, float& out) { return parseFinite(text, out); }
bool readValue(const std::string& text, bool& out) { return parseBool(text, out); }
bool readValue(const std::string& text, uint32_t& out) { return parseUInt(text, out); }
bool readValue(const std::string& text, std::string& out) {
    out = text;
    return true;
}
bool readValue(const std::string& text, std::vector<ClipRef>& out) {
    out = splitClips(text);
    return true;
}
bool readValue(const std::string& text, std::vector<float>& out) { return parseWeights(text, out); }
bool readValue(const std::string& text, ParamSource& out) { return parseName(kSources, text, out); }
bool readValue(const std::string& text, LfoShape& out) { return parseName(kLfoShapes, text, out); }
bool readValue(const std::string& text, Part& out) { return parseName(kParts, text, out); }

std::string textOf(float v) { return exactNumber(v); }
std::string textOf(bool v) { return v ? "true" : "false"; }
std::string textOf(uint32_t v) { return std::to_string(v); }
std::string textOf(const std::string& v) { return v; }
std::string textOf(const std::vector<ClipRef>& v) { return clipNames(v); }
std::string textOf(const std::vector<float>& v) {
    std::string out;
    if (evenWeights(v)) return out;
    for (const float w : v) out += (out.empty() ? "" : " ") + exactNumber(w);
    return out;
}
std::string textOf(ParamSource v) { return paramSourceName(v); }
std::string textOf(LfoShape v) { return lfoShapeName(v); }
std::string textOf(Part v) { return partName(v); }

template <class T>
bool sameValue(const T& a, const T& b) {
    if constexpr (std::is_same_v<T, std::vector<float>>)
        return a == b || (evenWeights(a) && evenWeights(b));
    else if constexpr (std::is_same_v<T, std::vector<ClipRef>>)
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const ClipRef& x, const ClipRef& y) { return x.name == y.name; });
    else
        return a == b;
}

template <class T>
struct Field {
    const char* name;
    uint8_t kinds; // the kinds of T that have it, a bit each
    bool (*read)(const std::string& text, T& item);
    std::string (*text)(const T& item); // empty: the key alone
    bool (*same)(const T& a, const T& b);
    void (*copy)(const T& from, T& to);
};
template <class T>
struct Owner;
template <class T, class V>
struct Owner<V T::*> {
    using type = T;
};
template <auto M>
Field<typename Owner<decltype(M)>::type> field(const char* name, uint8_t kinds = 0xFF) {
    using T = typename Owner<decltype(M)>::type;
    return {name, kinds, [](const std::string& text, T& item) { return readValue(text, item.*M); }, [](const T& item) { return textOf(item.*M); },
            [](const T& a, const T& b) { return sameValue(a.*M, b.*M); }, [](const T& from, T& to) { to.*M = from.*M; }};
}
template <class E>
constexpr uint8_t bit(E kind) {
    return static_cast<uint8_t>(1u << static_cast<uint8_t>(kind));
}

// Write order = the order of these tables
const Field<ParamDef> kParamFields[] = {
    field<&ParamDef::min>("min"),
    field<&ParamDef::max>("max"),
    {"default", 0xFF,
     [](const std::string& text, ParamDef& p) { // alone: back to min
         if (!text.empty() && !parseFinite(text, p.initial)) return false;
         p.hasInitial = !text.empty();
         return true;
     },
     [](const ParamDef& p) { return p.hasInitial ? exactNumber(p.initial) : std::string(); },
     [](const ParamDef& a, const ParamDef& b) { return a.hasInitial == b.hasInitial && (!a.hasInitial || a.initial == b.initial); },
     [](const ParamDef& from, ParamDef& to) {
         to.hasInitial = from.hasInitial;
         to.initial = from.initial;
     }},
    field<&ParamDef::speed>("speed"),
    field<&ParamDef::source>("source"),
};

constexpr uint8_t kLfo = bit(ModulatorKind::Lfo), kAdsr = bit(ModulatorKind::Adsr), kFollower = bit(ModulatorKind::Follower);
const Field<ModulatorDef> kModulatorFields[] = {
    field<&ModulatorDef::rate>("rate", kLfo),
    field<&ModulatorDef::shape>("shape", kLfo),
    field<&ModulatorDef::phase>("phase", kLfo),
    field<&ModulatorDef::bus>("bus", kFollower),
    field<&ModulatorDef::min>("min", kFollower),
    field<&ModulatorDef::max>("max", kFollower),
    field<&ModulatorDef::attack>("attack", kAdsr | kFollower),
    field<&ModulatorDef::decay>("decay", kAdsr),
    field<&ModulatorDef::sustain>("sustain", kAdsr),
    field<&ModulatorDef::release>("release", kAdsr | kFollower),
};

constexpr uint8_t kClip = bit(NodeKind::Clip), kGroup = bit(NodeKind::Group), kTrack = bit(NodeKind::Track), kSynth = bit(NodeKind::Synth);
const Field<NodeDef> kNodeFields[] = {
    field<&NodeDef::in>("in", kClip | kGroup | kSynth),
    field<&NodeDef::clips>("clips", kGroup),
    field<&NodeDef::weights>("weights", kGroup),
    field<&NodeDef::param>("param", kGroup),
    field<&NodeDef::avoid>("avoid", kGroup),
    field<&NodeDef::part>("part", kClip | kGroup | kSynth),
    field<&NodeDef::at>("at", kClip | kGroup | kSynth),
    field<&NodeDef::when>("when", kClip | kGroup | kSynth),
    field<&NodeDef::weight>("weight", kClip | kGroup | kSynth),
    field<&NodeDef::chance>("chance", kClip | kGroup | kSynth),
    field<&NodeDef::volume>("volume", kClip | kGroup | kTrack | kSynth),
    field<&NodeDef::volumeRandom>("volumeRandom", kClip | kGroup | kTrack | kSynth),
    field<&NodeDef::pitch>("pitch", kClip | kGroup | kTrack | kSynth),
    field<&NodeDef::pitchRandom>("pitchRandom", kClip | kGroup | kTrack | kSynth),
    field<&NodeDef::from>("from", kClip),
    field<&NodeDef::to>("to", kClip),
    field<&NodeDef::fadeIn>("fadeIn", kClip),
    field<&NodeDef::fadeOut>("fadeOut", kClip),
    field<&NodeDef::loop>("loop", kClip),
    field<&NodeDef::loopFrom>("loopFrom", kClip),
    field<&NodeDef::loopTo>("loopTo", kClip),
};

// -1 unknown key, 0 bad value, 1 read
template <class T, size_t N>
int setField(const Field<T> (&fields)[N], uint8_t kind, std::string_view key, const std::string& value, T& item) {
    for (const Field<T>& f : fields)
        if ((f.kinds & kind) && key == f.name) return f.read(value, item);
    return -1;
}

// "surface.state wood 1"; a name alone is one more than the state before it
bool setState(ParamDef& p, const std::string& value) {
    const std::vector<std::string> words = splitWords(value);
    float v = 0.0f, asNumber = 0.0f;
    if (words.empty() || words.size() > 2 || !plainWord(words[0]) || parseFloat(words[0], asNumber)) return false; // a number would mean itself in `when`
    if (words.size() == 2 && !parseFinite(words[1], v)) return false;
    size_t at = 0;
    while (at < p.states.size() && p.states[at].name != words[0]) ++at;
    if (words.size() == 1 && at > 0) v = p.states[at - 1].value + 1.0f;
    if (at == p.states.size()) {
        if (at >= kMaxItems) return false;
        p.states.push_back({words[0], v});
    } else {
        p.states[at].value = v;
    }
    return true;
}

// "10:20000:exp"
bool parsePoint(std::string_view text, CurvePoint& out) {
    const size_t a = text.find(':');
    if (a == std::string_view::npos) return false;
    const size_t b = text.find(':', a + 1);
    const std::string_view y = text.substr(a + 1, b == std::string_view::npos ? b : b - a - 1);
    return parseFinite(std::string(text.substr(0, a)), out.x) && parseFinite(std::string(y), out.y) &&
           (b == std::string_view::npos || parseName(kShapes, text.substr(b + 1), out.shape));
}

// ---------------------------------------------------------------- Writing
void line(std::string& out, const std::string& id, const char* key, const std::string& value) {
    out += id;
    out += '.';
    out += key;
    if (!value.empty()) out += ' ' + value;
    out += '\n';
}

template <class T, size_t N>
void writeFields(std::string& out, const std::string& id, const Field<T> (&fields)[N], uint8_t kind, const T& item, const T& base) {
    for (const Field<T>& f : fields)
        if ((f.kinds & kind) && !f.same(item, base)) line(out, id, f.name, f.text(item));
}

void writeStates(std::string& out, const ParamDef& p, const ParamDef& base) {
    for (size_t i = 0; i < p.states.size(); ++i)
        if (i >= base.states.size() || p.states[i].value != base.states[i].value) line(out, p.name, "state", p.states[i].name + ' ' + exactNumber(p.states[i].value));
}

void writeHeader(std::string& out, const ParamDef& p) { out += "parameter " + p.name + '\n'; }
void writeHeader(std::string& out, const ModulatorDef& m) { out += "modulator " + m.name + ' ' + modulatorName(m.kind) + '\n'; }
void writeHeader(std::string& out, const NodeDef& n) {
    out += nameOf(kNodes, n.kind);
    out += ' ' + n.id;
    if (n.kind == NodeKind::Clip && !n.clip.name.empty()) out += ' ' + n.clip.name;
    if (n.kind == NodeKind::Group) out += std::string(" ") + containerName(n.container);
    if (n.kind == NodeKind::Synth) out += ' ' + synthKindText(n.synth);
    out += '\n';
}
void writeHeader(std::string& out, const CurveDef& c) {
    out += "curve " + c.from + ' ' + c.target;
    for (const CurvePoint& p : c.points) {
        out += ' ' + exactNumber(p.x) + ':' + exactNumber(p.y);
        if (p.shape != CurveShape::Linear) out += std::string(":") + curveShapeName(p.shape);
    }
    out += '\n';
}
void writeHeader(std::string& out, const MarkerDef& m) { out += "marker " + m.name + ' ' + exactNumber(m.at) + '\n'; }
void writeHeader(std::string& out, const EffectDef& e) { out += "effect " + e.id + ' ' + effectName(e.kind) + '\n'; }
void writeHeader(std::string& out, const Cue& c) { out += "cue " + exactNumber(c.seconds) + ' ' + c.key + (c.language.empty() ? "" : ' ' + c.language) + '\n'; }
void writeHeader(std::string& out, const SendDef& s) { out += "send " + s.bus + ' ' + exactNumber(s.amount) + '\n'; }

const char* const kWhen[] = {"start", "end"};
const char* const kVerbs[] = {"play", "stop", "snapshot", "set", "music"};
bool takesValue(ActionKind k) { return k == ActionKind::Snapshot || k == ActionKind::Set; }

void writeHeader(std::string& out, const ActionDef& a) {
    out += std::string("do ") + kWhen[static_cast<int>(a.when)] + ' ' + kVerbs[static_cast<int>(a.kind)] + ' ' + a.target;
    if (takesValue(a.kind)) out += ' ' + a.value;
    if (a.after > 0.0f) out += " after " + exactNumber(a.after);
    if (a.fade > 0.0f) out += " fade " + exactNumber(a.fade);
    if (a.with) out += " with";
    out += '\n';
}

// "start play boom after 0.5 with". All of the line or nothing
bool parseAction(const std::string& text, ActionDef& out) {
    const std::vector<std::string> words = splitWords(text);
    if (words.size() < 3 || !parseName(kWhen, words[0], out.when) || !parseName(kVerbs, words[1], out.kind) || !validName(words[2])) return false;
    out.target = words[2];
    size_t at = 3;
    if (takesValue(out.kind)) {
        if (words.size() < 4) return false;
        out.value = words[at++];
        if (out.kind == ActionKind::Snapshot && out.value != "on" && out.value != "off") return false;
        if (out.kind == ActionKind::Set && !validName(out.value)) return false;
    }
    while (at < words.size()) {
        const std::string& word = words[at++];
        if (word == "with") {
            if (out.kind != ActionKind::Play || out.when != ActionWhen::Start) return false; // nothing is left to stay with at the end
            out.with = true;
        } else if ((word == "after" || word == "fade") && at < words.size()) {
            float& v = word == "after" ? out.after : out.fade;
            if (!parseFinite(words[at++], v) || v < 0.0f) return false;
        } else return false;
    }
    return true;
}

// The dotted keys of an object that differ from another one with the same header
void writeKeys(std::string& out, const ParamDef& p, const ParamDef& base) {
    writeFields(out, p.name, kParamFields, 0xFF, p, base);
    writeStates(out, p, base);
}
void writeKeys(std::string& out, const ModulatorDef& m, const ModulatorDef& base) { writeFields(out, m.name, kModulatorFields, bit(m.kind), m, base); }
void writeKeys(std::string& out, const NodeDef& n, const NodeDef& base) {
    writeFields(out, n.id, kNodeFields, bit(n.kind), n, base);
    if (n.kind == NodeKind::Synth) writeSynthValues(out, n.id, n.synth, &base.synth);
}
void writeKeys(std::string& out, const EffectDef& e, const EffectDef& base) { writeEffectValues(out, e, base); }

ParamDef fresh(const ParamDef&) { return {}; }
ModulatorDef fresh(const ModulatorDef& m) { return defaultModulator(m.kind); }
NodeDef fresh(const NodeDef& n) {
    NodeDef out;
    if (n.kind == NodeKind::Synth) {
        out.synth = defaultSynth(n.synth.kind);
        out.synth.other = n.synth.other;
    }
    return out;
}
EffectDef fresh(const EffectDef& e) { return defaultEffect(e.kind); }

// The difference can be told by dotted keys alone
bool sameHeader(const ParamDef& a, const ParamDef& b) {
    if (a.name != b.name || a.states.size() < b.states.size()) return false;
    for (size_t i = 0; i < b.states.size(); ++i)
        if (a.states[i].name != b.states[i].name) return false;
    return true;
}
bool sameHeader(const ModulatorDef& a, const ModulatorDef& b) { return a.name == b.name && a.kind == b.kind; }
bool sameHeader(const NodeDef& a, const NodeDef& b) {
    return a.id == b.id && a.kind == b.kind && (a.kind != NodeKind::Clip || a.clip.name == b.clip.name) && (a.kind != NodeKind::Group || a.container == b.container) &&
           (a.kind != NodeKind::Synth || sameSynthKind(a.synth, b.synth));
}
bool sameHeader(const MarkerDef& a, const MarkerDef& b) { return a.name == b.name && a.at == b.at; }
bool sameHeader(const EffectDef& a, const EffectDef& b) { return a.id == b.id && a.kind == b.kind; }
bool sameHeader(const SendDef& a, const SendDef& b) { return a.bus == b.bus && a.amount == b.amount; }
bool sameHeader(const Cue& a, const Cue& b) { return a.seconds == b.seconds && a.key == b.key && a.language == b.language; }
bool sameHeader(const ConditionDef& a, const ConditionDef& b) { return a.param == b.param && a.op == b.op && a.value == b.value; }
bool sameHeader(const ActionDef& a, const ActionDef& b) { return a == b; }
bool sameHeader(const CurveDef& a, const CurveDef& b) {
    return a.from == b.from && a.target == b.target && std::equal(a.points.begin(), a.points.end(), b.points.begin(), b.points.end(), [](const CurvePoint& p, const CurvePoint& q) {
        return p.x == q.x && p.y == q.y && p.shape == q.shape;
    });
}

template <class T>
void writeKind(std::string& out, const char* plural, const std::vector<T>& items, const std::vector<T>* base) {
    constexpr bool keys = !std::is_same_v<T, CurveDef> && !std::is_same_v<T, MarkerDef> && !std::is_same_v<T, SendDef> && !std::is_same_v<T, Cue> && !std::is_same_v<T, ActionDef>;
    if (base && !base->empty()) {
        if (items.empty()) {
            out += std::string("none ") + plural + '\n';
            return;
        }
        if (std::equal(items.begin(), items.end(), base->begin(), base->end(), [](const T& a, const T& b) { return sameHeader(a, b); })) {
            if constexpr (keys)
                for (size_t i = 0; i < items.size(); ++i) writeKeys(out, items[i], (*base)[i]);
            return;
        }
    }
    for (const T& item : items) {
        writeHeader(out, item);
        if constexpr (keys) writeKeys(out, item, fresh(item));
    }
}

template <class T>
bool sameList(const std::vector<T>& a, const std::vector<T>& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const T& x, const T& y) { return sameHeader(x, y); });
}

const char* const kPlurals[] = {"parameters", "modulators", "curves", "structure", "markers", "effects", "sends", "if", "cue", "do"}; // in the order of ItemReader::Kind

} // namespace

const char* containerName(Container c) { return nameOf(kContainers, c); }
const char* curveShapeName(CurveShape s) { return nameOf(kShapes, s); }
const char* paramSourceName(ParamSource s) { return nameOf(kSources, s); }
const char* modulatorName(ModulatorKind k) { return nameOf(kModulators, k); }
const char* lfoShapeName(LfoShape s) { return nameOf(kLfoShapes, s); }
const char* partName(Part p) { return nameOf(kParts, p); }
bool parseContainer(std::string_view text, Container& out) { return parseName(kContainers, text, out); }

ModulatorDef defaultModulator(ModulatorKind kind) {
    ModulatorDef m;
    m.kind = kind;
    if (kind == ModulatorKind::Follower) {
        m.attack = 0.02f;
        m.release = 0.2f;
    }
    return m;
}

float curveValue(const std::vector<CurvePoint>& points, float x) {
    if (points.empty()) return 1.0f;
    size_t next = 0;
    while (next < points.size() && !(x < points[next].x)) ++next;
    if (next == 0) return points.front().y;
    if (next == points.size()) return points.back().y;
    const CurvePoint &a = points[next - 1], &b = points[next]; // a.x <= x < b.x
    const float t = (x - a.x) / (b.x - a.x);
    float at = t;
    switch (a.shape) {
    case CurveShape::Linear: break;
    case CurveShape::Hold: return a.y;
    case CurveShape::Smooth: at = t * t * (3.0f - 2.0f * t); break;
    case CurveShape::In: at = t * t; break;
    case CurveShape::Out: at = t * (2.0f - t); break;
    case CurveShape::Exp:
        if (a.y > 0.0f && b.y > 0.0f) return a.y * std::pow(b.y / a.y, t);
        break;
    }
    return a.y + (b.y - a.y) * at;
}

const std::string& paramOf(const EventDef& event, const NodeDef* group) { return group && !group->param.empty() ? group->param : event.param; }

const std::string& whenParamOf(const EventDef& event, const NodeDef& part) {
    static const std::string none;
    if (part.in.empty()) return event.param;
    const auto in = std::find_if(event.nodes.begin(), event.nodes.end(), [&](const NodeDef& n) { return n.id == part.in; });
    return in == event.nodes.end() ? none : paramOf(event, &*in);
}

namespace {

// What the part is in (null: the event, or nothing there)
const NodeDef* parentOf(const EventDef& event, const NodeDef& part) {
    if (part.in.empty()) return nullptr;
    const auto in = std::find_if(event.nodes.begin(), event.nodes.end(), [&](const NodeDef& n) { return n.id == part.in; });
    return in == event.nodes.end() ? nullptr : &*in;
}

} // namespace

bool usesAt(const EventDef& event, const NodeDef& part) {
    if (part.in.empty()) return part.part == Part::Body && (part.kind == NodeKind::Track || event.container == Container::Layer);
    const NodeDef* in = parentOf(event, part);
    return in && (in->kind == NodeKind::Track || (in->kind == NodeKind::Group && in->container == Container::Layer));
}

bool hasTimeline(const EventDef& event) {
    return event.length > 0.0f || std::any_of(event.nodes.begin(), event.nodes.end(), [&](const NodeDef& n) {
        return n.kind == NodeKind::Track || (n.in.empty() && n.part != Part::Body) || (n.at > 0.0f && usesAt(event, n));
    });
}

CurveTarget splitTarget(std::string_view target) {
    const size_t dot = target.rfind('.');
    if (dot == std::string_view::npos || target.starts_with("send.")) return {{}, target};
    return {target.substr(0, dot), target.substr(dot + 1)};
}

bool comesRound(const EventDef& event) {
    return event.loop && (event.length > 0.0f || std::any_of(event.nodes.begin(), event.nodes.end(), [&](const NodeDef& n) {
        const NodeDef* top = &n;
        for (uint32_t depth = 0; !top->in.empty() && depth <= kMaxNesting + 1; ++depth) {
            top = parentOf(event, *top);
            if (!top) return false;
        }
        return top->part == Part::Body && (n.kind == NodeKind::Track || (n.at > 0.0f && usesAt(event, n)));
    }));
}

double lengthOf(const EventDef& event, const std::function<double(const ClipRef&)>& seconds) {
    if (event.length > 0.0f) return static_cast<double>(event.length);
    double end = 0.0;
    const auto add = [&](double at, double length, double pitch) {
        if (length > 0.0) end = std::max(end, at + length / std::max(pitch * static_cast<double>(event.pitch), 0.01));
    };
    for (const ClipRef& c : event.clips) add(0.0, seconds(c), 1.0);
    for (const NodeDef& n : event.nodes) {
        double pitch = 1.0;
        const NodeDef* top = &n;
        uint32_t depth = 0;
        for (const NodeDef* at = &n; at && depth <= kMaxNesting + 1; ++depth, at = parentOf(event, *at)) {
            pitch *= static_cast<double>(std::max(at->pitch, 0.0f));
            top = at;
        }
        if (!top->in.empty() || depth > kMaxNesting + 1 || top->part != Part::Body) continue; // it isn't in the event, or it isn't its body
        const double at = startOf(event, n);
        if (n.kind == NodeKind::Clip) {
            const double from = static_cast<double>(std::max(n.from, 0.0f)), whole = seconds(n.clip);
            add(at, (n.to > 0.0f ? std::min(static_cast<double>(n.to), whole) : whole) - from, pitch);
        } else if (n.kind == NodeKind::Synth) {
            if (n.synth.other.empty()) add(at, synthSeconds(n.synth), pitch);
        } else {
            for (const ClipRef& c : n.clips) add(at, seconds(c), pitch);
        }
    }
    return end;
}

double startOf(const EventDef& event, const NodeDef& part) {
    double at = 0.0;
    const NodeDef* n = &part;
    for (uint32_t depth = 0; n && depth <= kMaxNesting + 1; ++depth, n = parentOf(event, *n))
        if (usesAt(event, *n)) at += static_cast<double>(std::max(n->at, 0.0f));
    return at;
}

bool validId(std::string_view id) { return plainWord(id) && id != kReservedId; }

std::string freeId(const EventDef& event, std::string_view wish) {
    const size_t slash = wish.find_last_of("/\\");
    if (slash != std::string_view::npos) wish.remove_prefix(slash + 1);
    if (const size_t dot = wish.find_last_of('.'); dot != std::string_view::npos && dot > 0) wish = wish.substr(0, dot);
    std::string id;
    for (const char c : wish) {
        if (validId(std::string_view(&c, 1))) id += c;
        else if (!id.empty() && id.back() != '_') id += '_';
    }
    while (!id.empty() && id.back() == '_') id.pop_back();
    if (id.empty()) id = "clip";
    const auto taken = [&](const std::string& s) {
        if (s == kReservedId) return true;
        const auto named = [&](const auto& item) { return item.name == s; };
        return std::any_of(event.params.begin(), event.params.end(), named) || std::any_of(event.modulators.begin(), event.modulators.end(), named) ||
               std::any_of(event.markers.begin(), event.markers.end(), named) ||
               std::any_of(event.nodes.begin(), event.nodes.end(), [&](const NodeDef& n) { return n.id == s; }) ||
               std::any_of(event.effects.begin(), event.effects.end(), [&](const EffectDef& e) { return e.id == s; });
    };
    if (!taken(id)) return id;
    for (uint32_t i = 2;; ++i)
        if (std::string s = id + '_' + std::to_string(i); !taken(s)) return s;
}

// ---------------------------------------------------------------- Clips
void forEachClip(EventDef& event, const std::function<void(ClipRef&)>& visit) {
    const auto file = [&](ClipRef& c) {
        if (!isEventClip(c)) visit(c);
    };
    for (ClipRef& c : event.clips) file(c);
    for (NodeDef& n : event.nodes) {
        if (n.kind == NodeKind::Clip) file(n.clip);
        else if (n.kind == NodeKind::Group)
            for (ClipRef& c : n.clips) file(c);
    }
}

void forEachClip(const EventDef& event, const std::function<void(const ClipRef&)>& visit) {
    forEachClip(const_cast<EventDef&>(event), [&](ClipRef& c) { visit(c); });
}

namespace {

NodeDef* groupOf(EventDef& event, std::string_view id) {
    for (NodeDef& n : event.nodes)
        if (n.kind == NodeKind::Group && n.id == id) return &n;
    return nullptr;
}

} // namespace

void expandClips(EventDef& event, std::string_view group) {
    NodeDef* g = group.empty() ? nullptr : groupOf(event, group);
    if (!group.empty() && !g) return;
    const std::string parent(group);
    const std::vector<ClipRef> clips = std::exchange(g ? g->clips : event.clips, {});
    const std::vector<float> weights = std::exchange(g ? g->weights : event.weights, {});
    // Before the other children, which come after the plain clips
    size_t at = g ? static_cast<size_t>(g - event.nodes.data()) + 1 : 0;
    for (size_t i = 0; i < at; ++i)
        if (event.nodes[i].in == parent && g) at = i;
    for (size_t i = 0; i < clips.size(); ++i) {
        NodeDef n;
        n.id = freeId(event, clips[i].name);
        n.in = parent;
        n.clip = clips[i];
        n.weight = i < weights.size() ? weights[i] : 1.0f;
        event.nodes.insert(event.nodes.begin() + static_cast<std::ptrdiff_t>(at + i), std::move(n));
    }
}

bool compactClips(EventDef& event, std::string_view group) {
    NodeDef* g = group.empty() ? nullptr : groupOf(event, group);
    if (!group.empty() && !g) return false;
    std::vector<ClipRef> clips = g ? g->clips : event.clips;
    std::vector<float> weights = g ? g->weights : event.weights;
    weights.resize(clips.size(), 1.0f);
    const size_t before = clips.size();
    for (const NodeDef& n : event.nodes) {
        if (n.in != group) continue;
        NodeDef plain;
        plain.weight = n.weight;
        plain.in = n.in;
        const bool simple = n.kind == NodeKind::Clip && !n.clip.name.empty() && n.clip.name.find_first_of(" \t\n\v\f\r") == std::string::npos &&
                            std::all_of(std::begin(kNodeFields), std::end(kNodeFields), [&](const Field<NodeDef>& f) { return f.same(n, plain); }) &&
                            std::none_of(event.curves.begin(), event.curves.end(), [&](const CurveDef& c) { return c.target.rfind(n.id + '.', 0) == 0; });
        if (!simple) return false;
        clips.push_back(n.clip);
        weights.push_back(n.weight);
    }
    if (clips.size() == before) return false;
    if (evenWeights(weights)) weights.clear();
    (g ? g->clips : event.clips) = std::move(clips);
    (g ? g->weights : event.weights) = std::move(weights);
    std::erase_if(event.nodes, [parent = std::string(group)](const NodeDef& n) { return n.in == parent && n.kind == NodeKind::Clip; });
    return true;
}

void renameActionTargets(EventFile& file, ActionKind kind, std::string_view from, std::string_view to) {
    const auto group = [](ActionKind k) { return k == ActionKind::Stop ? ActionKind::Play : k; };
    for (std::vector<EventDef>* list : {&file.events, &file.presets})
        for (EventDef& e : *list)
            for (ActionDef& a : e.actions)
                if (group(a.kind) == group(kind) && a.target == from) a.target = to;
    if (kind != ActionKind::Play) return;
    const std::string was = std::string(kEventClip) + std::string(from), now = std::string(kEventClip) + std::string(to);
    const auto rename = [&](ClipRef& c) {
        if (c.name == was) c.name = now;
    };
    for (std::vector<EventDef>* list : {&file.events, &file.presets})
        for (EventDef& e : *list) {
            for (ClipRef& c : e.clips) rename(c);
            for (NodeDef& n : e.nodes) {
                rename(n.clip);
                for (ClipRef& c : n.clips) rename(c);
            }
        }
}

// ---------------------------------------------------------------- Reading
int ItemReader::kindOf(std::string_view header) {
    if (header == "parameter") return static_cast<int>(Kind::Param);
    if (header == "modulator") return static_cast<int>(Kind::Modulator);
    if (header == "curve") return static_cast<int>(Kind::Curve);
    if (header == "marker") return static_cast<int>(Kind::Marker);
    if (header == "effect") return static_cast<int>(Kind::Effect);
    if (header == "send") return static_cast<int>(Kind::Send);
    if (header == "if") return static_cast<int>(Kind::Condition);
    if (header == "cue") return static_cast<int>(Kind::Cue);
    if (header == "do") return static_cast<int>(Kind::Action);
    NodeKind node = NodeKind::Clip;
    return parseName(kNodes, header, node) ? static_cast<int>(Kind::Node) : -1;
}

int ItemReader::kindNamed(std::string_view plural) {
    Kind kind = Kind::Param;
    return parseName(kPlurals, plural, kind) ? static_cast<int>(kind) : -1;
}

// Headers first, so a line that sets a part may stand before the one that declares it
ItemReader::ItemReader(EventDef& event, const std::vector<EventLine>& lines, const EventNote& note) : m_event(event), m_note(note) {
    EventDef own; // only its parts
    bool dropped[kKinds] = {}, any = false;
    for (const EventLine& l : lines) {
        if (l.key == "none") {
            const int kind = kindNamed(l.value);
            if (kind < 0) m_note(l.number, true, "bad value for none: '" + std::string(l.value) + "'");
            else dropped[kind] = any = true;
        } else if (const int kind = kindOf(l.key); kind >= 0) {
            declare(own, static_cast<Kind>(kind), l);
            any = true;
        }
    }
    if (!any) return;
    // What the event declares replaces that kind of the preset. A part of another kind that has the name of an own one goes too
    const auto merge = [&](Kind kind, auto& inherited, auto& mine) {
        if (dropped[static_cast<size_t>(kind)] || !mine.empty()) {
            inherited = std::move(mine);
            return;
        }
        std::erase_if(inherited, [&](const auto& item) {
            const std::string* id = nullptr;
            if constexpr (requires { item.id; }) id = &item.id;
            else if constexpr (requires { item.name; }) id = &item.name;
            const auto at = id ? m_ids.find(*id) : m_ids.end();
            if (at == m_ids.end()) return false;
            m_note(at->second.line, false, "'" + *id + "' of preset '" + m_event.base + "' dropped: this event has its own '" + *id + "'");
            return true;
        });
    };
    merge(Kind::Param, event.params, own.params);
    merge(Kind::Modulator, event.modulators, own.modulators);
    merge(Kind::Curve, event.curves, own.curves);
    merge(Kind::Node, event.nodes, own.nodes);
    merge(Kind::Marker, event.markers, own.markers);
    merge(Kind::Effect, event.effects, own.effects);
    merge(Kind::Send, event.sends, own.sends);
    merge(Kind::Condition, event.conditions, own.conditions);
    merge(Kind::Cue, event.cues, own.cues);
    merge(Kind::Action, event.actions, own.actions);
    m_ids.clear(); // now of all
}

void ItemReader::index() { // when the first line needs it
    if (std::exchange(m_indexed, true)) return;
    for (size_t i = 0; i < m_event.params.size(); ++i) m_ids[m_event.params[i].name] = {Kind::Param, i, 0};
    for (size_t i = 0; i < m_event.modulators.size(); ++i) m_ids[m_event.modulators[i].name] = {Kind::Modulator, i, 0};
    for (size_t i = 0; i < m_event.nodes.size(); ++i) m_ids[m_event.nodes[i].id] = {Kind::Node, i, 0};
    for (size_t i = 0; i < m_event.markers.size(); ++i) m_ids[m_event.markers[i].name] = {Kind::Marker, i, 0};
    for (size_t i = 0; i < m_event.effects.size(); ++i) m_ids[m_event.effects[i].id] = {Kind::Effect, i, 0};
}

bool ItemReader::read(const EventLine& l) {
    if (const size_t dot = l.key.find('.'); dot != std::string_view::npos) {
        index();
        set(l, dot);
        return true;
    }
    return l.key == "none" || kindOf(l.key) >= 0; // read already
}

void ItemReader::declare(EventDef& own, Kind kind, const EventLine& l) {
    const std::string value(l.value);
    const auto bad = [&] { m_note(l.number, true, "bad value for " + std::string(l.key) + ": '" + value + "'"); };
    const size_t counts[kKinds] = {own.params.size(), own.modulators.size(), own.curves.size(), own.nodes.size(), own.markers.size(), own.effects.size(), own.sends.size(), own.conditions.size(), own.cues.size(), own.actions.size()};
    const size_t k = static_cast<size_t>(kind);
    if (counts[k] >= kMaxItems) {
        if (!std::exchange(m_full[k], true)) m_note(l.number, true, "more than " + std::to_string(kMaxItems) + " " + kPlurals[k] + " in one event, the rest is skipped");
        return;
    }
    if (kind == Kind::Curve) {
        const std::vector<std::string> words = splitWords(value);
        CurveDef c;
        if (words.size() < 3 || words.size() - 2 > kMaxPoints) return bad();
        c.from = words[0];
        c.target = words[1];
        c.points.resize(words.size() - 2);
        for (size_t i = 2; i < words.size(); ++i)
            if (!parsePoint(words[i], c.points[i - 2])) return bad();
        for (const CurveDef& other : own.curves)
            if (other.from == c.from && other.target == c.target) {
                m_note(l.number, true, "duplicate curve " + c.from + " " + c.target + " skipped");
                return;
            }
        own.curves.push_back(std::move(c));
        return;
    }
    if (kind == Kind::Send) {
        if (!readSend(own.sends, value)) bad();
        return;
    }
    if (kind == Kind::Condition) { // all of the line or nothing: a line of dialogue with half its conditions would be said too often
        std::vector<ConditionDef> conditions;
        std::string error;
        if (!parseConditions(value, conditions, error)) return bad();
        own.conditions.insert(own.conditions.end(), std::make_move_iterator(conditions.begin()), std::make_move_iterator(conditions.end()));
        return;
    }
    if (kind == Kind::Cue) {
        const std::vector<std::string> words = splitWords(value);
        Cue c;
        if (words.size() < 2 || words.size() > 3 || !parseFinite(words[0], c.seconds) || !validName(words[1]) || (words.size() == 3 && !validName(words[2]))) return bad();
        c.key = words[1];
        if (words.size() == 3) c.language = words[2];
        own.cues.push_back(std::move(c));
        return;
    }
    if (kind == Kind::Action) {
        ActionDef a;
        if (!parseAction(value, a)) return bad();
        own.actions.push_back(std::move(a));
        return;
    }
    const size_t space = value.find_first_of(" \t");
    const std::string id = value.substr(0, space);
    const std::string rest(space == std::string::npos ? std::string_view() : trim(std::string_view(value).substr(space + 1)));
    if (!validId(id)) return bad();
    if (m_ids.count(id)) {
        m_note(l.number, true, "duplicate " + std::string(l.key) + " '" + id + "' skipped: the name is taken in this event");
        return;
    }
    switch (kind) {
    case Kind::Param: {
        if (!rest.empty()) return bad();
        own.params.emplace_back();
        own.params.back().name = id;
        m_ids[id] = {kind, own.params.size() - 1, l.number};
        return;
    }
    case Kind::Modulator: {
        ModulatorKind what = ModulatorKind::Lfo;
        if (!parseName(kModulators, rest, what)) return bad();
        own.modulators.push_back(defaultModulator(what));
        own.modulators.back().name = id;
        m_ids[id] = {kind, own.modulators.size() - 1, l.number};
        return;
    }
    case Kind::Marker: {
        MarkerDef m{id, 0.0f};
        if (!parseFinite(rest, m.at)) return bad();
        own.markers.push_back(std::move(m));
        m_ids[id] = {kind, own.markers.size() - 1, l.number};
        return;
    }
    case Kind::Node: {
        NodeDef n;
        n.id = id;
        parseName(kNodes, l.key, n.kind);
        if (n.kind == NodeKind::Clip) n.clip.name = rest;
        else if (n.kind == NodeKind::Group && !rest.empty() && !parseContainer(rest, n.container)) bad(); // stays random, so its children have a place
        else if (n.kind == NodeKind::Track && !rest.empty()) return bad();
        else if (n.kind == NodeKind::Synth && !readSynthKind(rest, n.synth)) return bad();
        own.nodes.push_back(std::move(n));
        m_ids[id] = {kind, own.nodes.size() - 1, l.number};
        return;
    }
    case Kind::Effect: {
        EffectKind what = EffectKind::Eq;
        if (!effectNamed(rest, what)) return bad();
        own.effects.push_back(defaultEffect(what));
        own.effects.back().id = id;
        m_ids[id] = {kind, own.effects.size() - 1, l.number};
        return;
    }
    case Kind::Curve:
    case Kind::Condition:
    case Kind::Cue:
    case Kind::Action:
    case Kind::Send: return;
    }
}

void ItemReader::set(const EventLine& l, size_t dot) {
    const std::string id(l.key.substr(0, dot)), value(l.value);
    const std::string_view key = l.key.substr(dot + 1);
    const auto at = m_ids.find(id);
    if (at == m_ids.end()) {
        m_note(l.number, false, "'" + std::string(l.key) + "' ignored: this event has no '" + id + "'");
        return;
    }
    int r = -1;
    switch (const size_t i = at->second.index; at->second.kind) {
    case Kind::Param: r = key == "state" ? setState(m_event.params[i], value) : setField(kParamFields, 0xFF, key, value, m_event.params[i]); break;
    case Kind::Modulator: r = setField(kModulatorFields, bit(m_event.modulators[i].kind), key, value, m_event.modulators[i]); break;
    case Kind::Node: {
        NodeDef& node = m_event.nodes[i];
        r = setField(kNodeFields, bit(node.kind), key, value, node);
        if (r < 0 && node.kind == NodeKind::Synth) r = setSynthValue(node.synth, key, value);
        break;
    }
    case Kind::Effect: r = setEffectValue(m_event.effects[i], key, value); break;
    case Kind::Curve:
    case Kind::Send:
    case Kind::Condition:
    case Kind::Cue:
    case Kind::Action:
    case Kind::Marker: break; // no keys
    }
    if (r < 0) m_note(l.number, false, "unknown key '" + std::string(l.key) + "' ignored");
    else if (r == 0) m_note(l.number, true, "bad value for " + std::string(l.key) + ": '" + value + "'");
}

bool hasItems(const EventDef& e) {
    return !e.params.empty() || !e.modulators.empty() || !e.curves.empty() || !e.nodes.empty() || !e.markers.empty() || !e.effects.empty() || !e.sends.empty() ||
           !e.conditions.empty() || !e.cues.empty() || !e.actions.empty();
}

void writeItems(std::string& out, const EventDef& e, const EventDef* base) {
    if (!hasItems(e) && (!base || !hasItems(*base))) return;
    writeKind(out, kPlurals[0], e.params, base ? &base->params : nullptr);
    writeKind(out, kPlurals[1], e.modulators, base ? &base->modulators : nullptr);
    writeKind(out, kPlurals[2], e.curves, base ? &base->curves : nullptr);
    writeKind(out, kPlurals[3], e.nodes, base ? &base->nodes : nullptr);
    writeKind(out, kPlurals[4], e.markers, base ? &base->markers : nullptr);
    writeKind(out, kPlurals[5], e.effects, base ? &base->effects : nullptr);
    writeKind(out, kPlurals[6], e.sends, base ? &base->sends : nullptr);
    static const std::vector<ConditionDef> always;
    if (!sameList(e.conditions, base ? base->conditions : always)) { // one line
        if (e.conditions.empty()) out += "none if\n";
        for (size_t i = 0; i < e.conditions.size(); ++i) {
            const ConditionDef& c = e.conditions[i];
            out += (i ? " and " : "if ") + c.param + ' ' + compareName(c.op) + ' ' + c.value;
        }
        if (!e.conditions.empty()) out += '\n';
    }
    writeKind(out, kPlurals[8], e.cues, base ? &base->cues : nullptr);
    writeKind(out, kPlurals[9], e.actions, base ? &base->actions : nullptr);
}

// ---------------------------------------------------------------- One edit for several events
namespace {

const std::string& idOf(const NodeDef& n) { return n.id; }
const std::string& idOf(const EffectDef& e) { return e.id; }
const std::string& idOf(const SendDef& s) { return s.bus; }
template <class T>
const std::string& idOf(const T& item) { return item.name; }

template <class T>
const T* withId(const std::vector<T>& items, const std::string& id) {
    for (const T& item : items)
        if (idOf(item) == id) return &item;
    return nullptr;
}
template <class T>
T* withId(std::vector<T>& items, const std::string& id) { return const_cast<T*>(withId(std::as_const(items), id)); }

bool idTaken(const EventDef& e, const std::string& id) { return withId(e.params, id) || withId(e.modulators, id) || withId(e.nodes, id) || withId(e.markers, id) || withId(e.effects, id); }

using Lost = std::function<void(const std::string& text)>;

// One kind of parts of the three versions of applyChange, and of their presets (null without one)
template <class T>
struct Change {
    const std::vector<T>&before, *beforeBase, &after, *afterBase;
    std::vector<T>& target;
    const std::vector<T>* targetBase;
    static const T* in(const std::vector<T>* items, const std::string& id) { return items ? withId(*items, id) : nullptr; }
};
template <class T>
Change<T> changeOf(std::vector<T> EventDef::*kind, const EventDef& before, const EventDef* beforeBase, const EventDef& after, const EventDef* afterBase, EventDef& target,
                   const EventDef* targetBase) {
    const auto of = [&](const EventDef* e) { return e ? &(e->*kind) : nullptr; };
    return {before.*kind, of(beforeBase), after.*kind, of(afterBase), target.*kind, of(targetBase)};
}

const uint8_t kAny = 0xFF;
uint8_t kindBit(const ParamDef&) { return kAny; }
uint8_t kindBit(const ModulatorDef& m) { return bit(m.kind); }
uint8_t kindBit(const NodeDef& n) { return bit(n.kind); }

template <class T, size_t N>
void applyFields(const Field<T> (&fields)[N], const Change<T>& c, const T& before, const T& after, EventDef& target, const Lost& lost) {
    const std::string& id = idOf(after);
    T* const to = withId(c.target, id);
    const auto from = [&](const std::vector<T>* base, const T& item) {
        const T* const at = c.in(base, id);
        return at && kindBit(*at) == kindBit(item) ? *at : fresh(item);
    };
    const T beforeBase = from(c.beforeBase, before), afterBase = from(c.afterBase, after), targetBase = from(c.targetBase, after);
    for (const Field<T>& f : fields) {
        if (!(f.kinds & kindBit(after)) || f.same(before, after)) continue;
        const bool own = !f.same(after, afterBase);
        if (!own && f.same(before, beforeBase)) continue;
        const std::string name = "'" + id + '.' + f.name + "' left out: this event has ";
        if (!to || kindBit(*to) != kindBit(after)) {
            lost(name + "no '" + id + "'");
            continue;
        }
        const T& value = own ? after : targetBase;
        if constexpr (std::is_same_v<T, NodeDef>) {
            const std::string_view key = f.name;
            if ((key == "clips" || key == "weights") && !sameValue(to->clips, before.clips) && !sameValue(to->clips, after.clips)) {
                lost(name + "other clips");
                continue;
            }
            if (key == "in" && !value.in.empty() && !withId(target.nodes, value.in)) {
                lost(name + "no '" + value.in + "'");
                continue;
            }
        }
        f.copy(value, *to);
    }
}

void applyStates(const Change<ParamDef>& c, const ParamDef& before, const ParamDef& after, const Lost& lost) {
    ParamDef* const to = withId(c.target, after.name);
    const auto stateOf = [](const ParamDef* p, const std::string& name) -> const ParamState* {
        if (p)
            for (const ParamState& s : p->states)
                if (s.name == name) return &s;
        return nullptr;
    };
    const auto same = [](const ParamState* a, const ParamState* b) { return a == b || (a && b && a->value == b->value); };
    const auto missing = [&](const ParamState& s) { lost("'" + after.name + ".state " + s.name + "' left out: this event has no '" + after.name + "'"); };
    for (const ParamState& s : after.states) {
        const ParamState* const old = stateOf(&before, s.name);
        const bool own = !same(&s, stateOf(c.in(c.afterBase, after.name), s.name));
        if (same(old, &s) || (!own && same(old, stateOf(c.in(c.beforeBase, after.name), s.name)))) continue;
        if (!to) {
            missing(s);
            continue;
        }
        const ParamState* const base = own ? nullptr : stateOf(c.in(c.targetBase, after.name), s.name);
        const float value = base ? base->value : s.value;
        if (ParamState* const at = const_cast<ParamState*>(stateOf(to, s.name))) at->value = value;
        else if (to->states.size() < kMaxItems) to->states.push_back({s.name, value});
    }
    for (const ParamState& s : before.states)
        if (to && !stateOf(&after, s.name)) std::erase_if(to->states, [&](const ParamState& t) { return t.name == s.name; });
}

void applyEffect(const Change<EffectDef>& c, const EffectDef& before, const EffectDef& after, const Lost& lost) {
    EffectDef* const to = withId(c.target, after.id);
    const auto from = [&](const std::vector<EffectDef>* base, const EffectDef& item) {
        const EffectDef* const at = c.in(base, after.id);
        return at && at->kind == item.kind ? *at : fresh(item);
    };
    const EffectDef beforeBase = from(c.beforeBase, before), afterBase = from(c.afterBase, after), targetBase = from(c.targetBase, after);
    std::vector<std::pair<bool, bool>> inherited; // by setting: `before` and `after` have it from their presets
    eachEffectSetting(before, beforeBase, [&](std::string_view, bool same, const auto&) { inherited.push_back({same, false}); });
    size_t i = 0;
    eachEffectSetting(after, afterBase, [&](std::string_view, bool same, const auto&) { inherited[i++].second = same; });
    i = 0;
    eachEffectSetting(before, after, [&](std::string_view name, bool same, const auto& copy) {
        const auto [was, is] = inherited[i++];
        if (same || (was && is)) return;
        if (to && to->kind == after.kind) copy(is ? targetBase : after, *to);
        else lost("'" + after.id + '.' + std::string(name) + "' left out: this event has no '" + after.id + "'");
    });
}

void applySynth(const Change<NodeDef>& c, const NodeDef& before, const NodeDef& after, const Lost& lost) { // of the same kind, as applyEffect
    NodeDef* const to = withId(c.target, after.id);
    const auto from = [&](const std::vector<NodeDef>* base, const NodeDef& item) {
        const NodeDef* const at = c.in(base, after.id);
        return at && at->kind == NodeKind::Synth && sameSynthKind(at->synth, item.synth) ? at->synth : fresh(item).synth;
    };
    const SynthDef beforeBase = from(c.beforeBase, before), afterBase = from(c.afterBase, after), targetBase = from(c.targetBase, after);
    std::vector<std::pair<bool, bool>> inherited; // by setting: `before` and `after` have it from their presets
    eachSynthSetting(before.synth, beforeBase, [&](std::string_view, bool same, const auto&) { inherited.push_back({same, false}); });
    size_t i = 0;
    eachSynthSetting(after.synth, afterBase, [&](std::string_view, bool same, const auto&) { inherited[i++].second = same; });
    i = 0;
    eachSynthSetting(before.synth, after.synth, [&](std::string_view name, bool same, const auto& copy) {
        const auto [was, is] = inherited[i++];
        if (same || (was && is)) return;
        if (to && to->kind == NodeKind::Synth && sameSynthKind(to->synth, after.synth)) copy(is ? targetBase : after.synth, to->synth);
        else lost("'" + after.id + (name.empty() ? "" : ".") + std::string(name) + "' left out: this event has no such '" + after.id + "'");
    });
}

// Effects that were put in another order: only where the target has the same ones
void applyOrder(const Change<EffectDef>& c, const Lost& lost) {
    const auto ids = [](const std::vector<EffectDef>& list, const std::vector<EffectDef>& other) { // of those both have
        std::vector<std::string> out;
        for (const EffectDef& e : list)
            if (withId(other, e.id)) out.push_back(e.id);
        return out;
    };
    const bool inherited = c.beforeBase != c.afterBase; // setBase put them there
    const bool added = !inherited && std::any_of(c.after.begin(), c.after.end(), [&](const EffectDef& e) { return !withId(c.before, e.id); });
    const bool moved = !inherited && ids(c.before, c.after) != ids(c.after, c.before);
    if (!added && !moved) return;
    if (ids(c.target, c.after).size() == c.after.size() && c.target.size() == c.after.size()) {
        std::vector<EffectDef> sorted;
        for (const EffectDef& e : c.after) sorted.push_back(std::move(*withId(c.target, e.id)));
        c.target = std::move(sorted);
    } else if (moved) {
        lost("the order of effects left out: this event has other effects");
    }
}

// Whole parts that came or went. One that came or went with the preset is there already
template <class T>
void applyWhole(const Change<T>& c, const char* what, EventDef& target, const Lost& lost) {
    constexpr bool nodes = std::is_same_v<T, NodeDef>; // their places in the event are its own: they stay
    for (const T& old : c.before) {
        const std::string& id = idOf(old);
        const T* const at = withId(c.target, id);
        if (withId(c.after, id) || !at || (c.beforeBase != c.afterBase && c.in(c.beforeBase, id))) continue;
        if (nodes) lost("'" + id + "' stays: only settings are taken over, not " + what);
        else c.target.erase(c.target.begin() + (at - c.target.data()));
    }
    for (const T& now : c.after) {
        const std::string& id = idOf(now);
        if (withId(c.before, id) || (c.beforeBase != c.afterBase && c.in(c.afterBase, id))) continue;
        if (nodes) lost("'" + id + "' left out: only settings are taken over, not " + what);
        else if ((std::is_same_v<T, SendDef> ? withId(c.target, id) != nullptr : idTaken(target, id)) || c.target.size() >= kMaxItems) lost("'" + id + "' left out: the name is taken in this event");
        else c.target.push_back(now);
    }
}

} // namespace

void applyItems(const EventDef& before, const EventDef* beforeBase, const EventDef& after, const EventDef* afterBase, EventDef& target, const EventDef* targetBase,
                const Lost& lost) {
    if (!hasItems(before) && !hasItems(after)) return;
    const auto change = [&](auto kind) { return changeOf(kind, before, beforeBase, after, afterBase, target, targetBase); };
    // Conditions are one setting, cues belong to a recording
    const auto whole = [&](auto kind, bool fits, const char* what) {
        const bool own = !afterBase ? !(after.*kind).empty() : !sameList(after.*kind, afterBase->*kind);
        const bool had = !beforeBase ? !(before.*kind).empty() : !sameList(before.*kind, beforeBase->*kind);
        if (sameList(before.*kind, after.*kind) || (!own && !had)) return; // or another preset did it
        if (!fits) return lost(std::string(what) + " left out: this event has others");
        if (own) target.*kind = after.*kind;
        else if (targetBase) target.*kind = targetBase->*kind;
        else (target.*kind).clear();
    };
    whole(&EventDef::conditions, true, "conditions");
    whole(&EventDef::cues, sameList(target.cues, before.cues), "later subtitles");
    whole(&EventDef::actions, sameList(target.actions, before.actions), "actions");
    const auto params = change(&EventDef::params);
    const auto modulators = change(&EventDef::modulators);
    const auto nodes = change(&EventDef::nodes);
    const auto markers = change(&EventDef::markers);
    const auto curves = change(&EventDef::curves);
    const auto effects = change(&EventDef::effects);
    const auto sends = change(&EventDef::sends);

    const auto both = [](const auto& c, auto&& visit) { // the parts that are in both versions
        for (const auto& now : c.after)
            if (const auto* old = withId(c.before, idOf(now))) visit(*old, now);
    };
    both(params, [&](const ParamDef& a, const ParamDef& b) {
        applyFields(kParamFields, params, a, b, target, lost);
        applyStates(params, a, b, lost);
    });
    both(modulators, [&](const ModulatorDef& a, const ModulatorDef& b) {
        if (a.kind == b.kind) return applyFields(kModulatorFields, modulators, a, b, target, lost);
        ModulatorDef* const to = withId(target.modulators, b.name);
        if (to && to->kind == a.kind) *to = b;
        else lost("'" + b.name + "' left out: this event has another or none");
    });
    both(nodes, [&](const NodeDef& a, const NodeDef& b) {
        if (a.kind != b.kind) return lost("'" + b.id + "' left out: it became something else");
        applyFields(kNodeFields, nodes, a, b, target, lost);
        if (a.kind == NodeKind::Synth && sameSynthKind(a.synth, b.synth)) applySynth(nodes, a, b, lost);
        if (sameHeader(a, b)) return;
        NodeDef* const to = withId(target.nodes, b.id);
        const NodeDef *const was = nodes.in(nodes.beforeBase, a.id), *const is = nodes.in(nodes.afterBase, b.id);
        if (was && is && sameHeader(*was, a) && sameHeader(*is, b)) return; // the preset did it
        if (!to || to->kind != b.kind || (b.kind == NodeKind::Clip && to->clip.name != a.clip.name) || (b.kind == NodeKind::Synth && !sameSynthKind(to->synth, a.synth))) return lost("'" + b.id + "' left out: this event has another or none");
        to->clip = b.clip;
        to->container = b.container;
        to->synth = b.synth;
    });
    both(effects, [&](const EffectDef& a, const EffectDef& b) {
        if (a.kind == b.kind) return applyEffect(effects, a, b, lost);
        EffectDef* const to = withId(target.effects, b.id);
        if (to && to->kind == a.kind) *to = b;
        else lost("'" + b.id + "' left out: this event has another or none");
    });
    both(sends, [&](const SendDef& a, const SendDef& b) {
        const SendDef *const was = sends.in(sends.beforeBase, a.bus), *const is = sends.in(sends.afterBase, b.bus);
        if (a.amount == b.amount || (sends.beforeBase != sends.afterBase && was && is && was->amount == a.amount && is->amount == b.amount)) return;
        if (SendDef* const to = withId(target.sends, b.bus)) to->amount = b.amount;
        else lost("the send to " + b.bus + " left out: this event has none");
    });
    applyWhole(params, "parameters", target, lost);
    applyWhole(modulators, "modulators", target, lost);
    applyWhole(nodes, "parts", target, lost);
    applyWhole(markers, "markers", target, lost);
    applyWhole(effects, "effects", target, lost);
    applyOrder(effects, lost);
    applyWhole(sends, "sends", target, lost);
    both(markers, [&](const MarkerDef& a, const MarkerDef& b) {
        if (a.at == b.at) return;
        if (MarkerDef* const to = withId(target.markers, b.name)) to->at = b.at;
        else lost("'" + b.name + "' left out: this event has no such marker");
    });

    // Curves are known by their two ends
    const auto find = [](const std::vector<CurveDef>* list, const CurveDef& c) -> const CurveDef* {
        if (list)
            for (const CurveDef& o : *list)
                if (o.from == c.from && o.target == c.target) return &o;
        return nullptr;
    };
    const auto same = [](const CurveDef* a, const CurveDef* b) { return a == b || (a && b && sameHeader(*a, *b)); };
    for (const CurveDef& old : curves.before)
        if (!find(&curves.after, old) && !(curves.beforeBase != curves.afterBase && find(curves.beforeBase, old)))
            std::erase_if(target.curves, [&](const CurveDef& c) { return c.from == old.from && c.target == old.target; });
    for (const CurveDef& now : curves.after) {
        const CurveDef* const old = find(&curves.before, now);
        if (same(old, &now) || (curves.beforeBase != curves.afterBase && same(find(curves.afterBase, now), &now) && same(find(curves.beforeBase, now), old))) continue;
        const std::string_view part = splitTarget(now.target).part;
        const bool ends = (withId(target.params, now.from) || withId(target.modulators, now.from)) && (part.empty() || withId(target.nodes, std::string(part)) || withId(target.effects, std::string(part)));
        if (CurveDef* const to = const_cast<CurveDef*>(find(&target.curves, now))) to->points = now.points;
        else if (ends && target.curves.size() < kMaxItems) target.curves.push_back(now);
        else lost("curve " + now.from + " -> " + now.target + " left out: this event doesn't have both ends");
    }
}

// ---------------------------------------------------------------- Presets
PresetGraph::PresetGraph(const std::vector<EventDef>& p) : presets(p), bases(p.size(), -1), loops(p.size(), false) {
    for (size_t i = 0; i < p.size(); ++i) names.try_emplace(p[i].name, static_cast<uint32_t>(i));
    for (size_t i = 0; i < p.size(); ++i)
        if (!p[i].base.empty()) bases[i] = find(p[i].base);
    order.reserve(p.size());
    std::vector<uint8_t> state(p.size(), 0); // 1 on the path, 2 done
    std::vector<uint32_t> path;
    for (size_t i = 0; i < p.size(); ++i) {
        path.clear();
        int at = static_cast<int>(i);
        for (; at >= 0 && state[static_cast<size_t>(at)] == 0; at = bases[static_cast<size_t>(at)]) {
            state[static_cast<size_t>(at)] = 1;
            path.push_back(static_cast<uint32_t>(at));
        }
        if (at >= 0 && state[static_cast<size_t>(at)] == 1) // came back onto this path: from there on it goes around
            for (size_t k = path.size(); k-- > 0;) {
                loops[path[k]] = true;
                if (path[k] == static_cast<uint32_t>(at)) break;
            }
        for (size_t k = path.size(); k-- > 0;) {
            state[path[k]] = 2;
            order.push_back(path[k]);
        }
    }
}

int PresetGraph::find(const std::string& name) const {
    const auto at = names.find(name);
    return at == names.end() ? -1 : static_cast<int>(at->second);
}

const EventDef* PresetGraph::baseOf(const EventDef& event) const {
    const int at = event.base.empty() ? -1 : find(event.base);
    return at < 0 ? nullptr : &presets[static_cast<size_t>(at)];
}

const EventDef* PresetGraph::baseOfPreset(size_t index) const {
    return loops[index] || bases[index] < 0 ? nullptr : &presets[static_cast<size_t>(bases[index])];
}

} // namespace mkaudio
