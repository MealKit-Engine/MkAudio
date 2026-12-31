#include "Program.h"

#include "EffectDefs.h"
#include "EventItems.h"
#include "EventText.h"
#include "SynthDefs.h"
#include "mkaudio/Check.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <string_view>
#include <unordered_map>

namespace mkaudio {
namespace {

std::atomic<uint32_t> g_compiled{0};

// The parameter a switch or blend goes by, and its range
void setParam(Program::Holder& h, const EventDef& d, const NodeDef* group) {
    h.param = paramOf(d, group);
    if (const uint32_t i = paramNamed(d, h.param); i != kMissing) {
        h.min = d.params[i].min;
        h.max = d.params[i].max;
    } else if (h.param == d.param) {
        h.min = d.paramMin;
        h.max = d.paramMax;
    }
}

// Where a child is full: its `when`, or evenly spaced for those without one
void placeBlend(Program::Holder& h) {
    std::vector<float> at;
    for (size_t i = 0; i < h.children.size(); ++i) {
        Program::Child& c = h.children[i];
        if (!c.hasWhen) c.when = h.children.size() > 1 ? h.min + (h.max - h.min) * static_cast<float>(i) / static_cast<float>(h.children.size() - 1) : h.min;
        if (std::isfinite(c.when)) at.push_back(c.when);
    }
    std::sort(at.begin(), at.end());
    for (Program::Child& c : h.children) {
        c.below = c.above = c.when;
        if (!std::isfinite(c.when)) continue;
        const auto first = std::lower_bound(at.begin(), at.end(), c.when);
        if (first != at.begin()) c.below = *(first - 1);
        if (const auto next = std::upper_bound(at.begin(), at.end(), c.when); next != at.end()) c.above = *next;
    }
}

} // namespace

float lfoValue(LfoShape shape, double cycles, uint32_t seed) {
    const double cycle = std::floor(cycles);
    const float at = static_cast<float>(cycles - cycle); // 0..1
    switch (shape) {
    case LfoShape::Sine: return 0.5f + 0.5f * std::sin(6.2831853f * at);
    case LfoShape::Triangle: return 1.0f - std::fabs(2.0f * at - 1.0f);
    case LfoShape::Square: return at < 0.5f ? 1.0f : 0.0f;
    case LfoShape::Saw: return at;
    case LfoShape::Noise: {
        const float a = lfoValue(LfoShape::Random, cycle, seed), b = lfoValue(LfoShape::Random, cycle + 1.0, seed), t = at * at * (3.0f - 2.0f * at);
        return a + (b - a) * t;
    }
    case LfoShape::Random: { // the cycle's number, mixed (splitmix64)
        uint64_t x = (static_cast<uint64_t>(seed) << 32) + static_cast<uint64_t>(static_cast<int64_t>(cycle)) + 0x9e3779b97f4a7c15ull;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
        return static_cast<float>((x ^ (x >> 31)) >> 40) / 16777216.0f;
    }
    }
    return 0.0f;
}

bool needsProgram(const EventDef& d) {
    return !d.params.empty() || !d.modulators.empty() || !d.curves.empty() || !d.nodes.empty() || d.length > 0.0f || std::any_of(d.clips.begin(), d.clips.end(), isEventClip);
}

uint32_t programsCompiled() { return g_compiled.load(std::memory_order_relaxed); }

uint32_t partNamed(const EventDef& d, const std::string& id) {
    for (size_t i = 0; i < d.nodes.size(); ++i)
        if (d.nodes[i].id == id) return static_cast<uint32_t>(i + 1);
    return kMissing;
}

uint32_t paramNamed(const EventDef& d, const std::string& name) {
    for (size_t i = 0; i < d.params.size(); ++i)
        if (d.params[i].name == name) return static_cast<uint32_t>(i);
    return kMissing;
}

bool stateValue(const ParamDef& p, std::string_view state, float& out) {
    for (const ParamState& s : p.states)
        if (s.name == state) {
            out = s.value;
            return true;
        }
    return false;
}

std::unique_ptr<Program> compile(const EventDef& d, const std::vector<uint32_t>& own, const std::function<uint32_t(const ClipRef&)>& clip,
                                 const std::function<uint32_t(const std::string&)>& bus) {
    g_compiled.fetch_add(1, std::memory_order_relaxed);
    auto program = std::make_unique<Program>();
    Program& p = *program;
    std::unordered_map<std::string, uint32_t> ids; // the first of a name, as the reader keeps it
    for (size_t i = 0; i < d.nodes.size(); ++i) ids.emplace(d.nodes[i].id, static_cast<uint32_t>(i + 1));
    p.holders.resize(d.nodes.size() + 4);
    p.tracks = static_cast<uint32_t>(d.nodes.size() + 1);
    p.starts = p.tracks + 1;
    p.ends = p.tracks + 2;
    for (const uint32_t h : {p.tracks, p.starts, p.ends}) {
        p.holders[h].container = Container::Layer;
        p.holders[h].placed = true;
    }
    p.timeline = hasTimeline(d);
    p.rounds = comesRound(d);
    p.holders[0].container = d.container;
    p.holders[0].avoid = d.avoid;
    setParam(p.holders[0], d, nullptr);
    // A blend and a layer leave missing clips out (what is left is spaced evenly); the others may pick one, which is dropped as a missing clip
    const auto together = [](Container c) { return c == Container::Blend || c == Container::Layer; };
    const auto plain = [&](Program::Holder& h, const std::vector<uint32_t>& clips, const std::vector<float>& weights, const std::vector<ClipRef>& refs) {
        for (size_t i = 0; i < clips.size(); ++i) {
            const ClipRef* const event = i < refs.size() && isEventClip(refs[i]) ? &refs[i] : nullptr;
            if (clips[i] == kMissing && !event && together(h.container)) continue;
            Program::Child c;
            c.event = event;
            c.clip = clips[i];
            c.ref = static_cast<uint32_t>(i);
            h.children.push_back(c);
        }
        if (!weights.empty() && !together(h.container)) {
            h.weights = weights;
            h.weights.resize(clips.size(), 1.0f);
        }
    };
    plain(p.holders[0], own, d.weights, d.clips);
    std::vector<uint32_t> clips(d.nodes.size(), kMissing); // of clip parts
    for (size_t i = 0; i < d.nodes.size(); ++i) {
        const NodeDef& n = d.nodes[i];
        Program::Holder& h = p.holders[i + 1];
        h.loop = n.kind == NodeKind::Clip && n.loop;
        h.at = usesAt(d, n) ? static_cast<double>(std::max(n.at, 0.0f)) : 0.0;
        h.avoid = n.avoid;
        if (n.kind == NodeKind::Track) h.container = Container::Layer;
        if (n.kind == NodeKind::Clip) {
            clips[i] = clip(n.clip);
            if (clips[i] != kMissing) p.clips.push_back(clips[i]);
        } else if (n.kind == NodeKind::Group) {
            h.container = n.container;
            setParam(h, d, &n);
            std::vector<uint32_t> list;
            for (const ClipRef& c : n.clips) {
                list.push_back(clip(c));
                if (list.back() != kMissing) p.clips.push_back(list.back());
            }
            plain(h, list, n.weights, n.clips);
        }
    }
    const auto leaf = [](const NodeDef& n) { return n.kind == NodeKind::Clip || n.kind == NodeKind::Synth; };
    const auto parentOf = [&](const NodeDef& n) { // kMissing: it isn't in the event
        if (n.in.empty()) return 0u;
        const auto at = ids.find(n.in);
        return at == ids.end() || leaf(d.nodes[at->second - 1]) ? kMissing : at->second;
    };
    for (size_t i = 0; i < d.nodes.size(); ++i) {
        const NodeDef& n = d.nodes[i];
        uint32_t parent = parentOf(n);
        if (parent == kMissing) continue;
        uint32_t depth = 1; // of the groups it is in. One inside itself goes on forever
        for (uint32_t at = parent; at != 0 && at != kMissing && depth <= kMaxNesting + 1; ++depth) at = parentOf(d.nodes[at - 1]);
        if (depth > kMaxNesting + 1) continue;
        if (parent == 0) parent = n.part == Part::Start ? p.starts : n.part == Part::End ? p.ends : n.kind == NodeKind::Track ? p.tracks : 0u;
        Program::Holder& h = p.holders[parent];
        const SynthDef* const synth = n.kind == NodeKind::Synth && n.synth.other.empty() ? &n.synth : nullptr;
        const ClipRef* const event = n.kind == NodeKind::Clip && isEventClip(n.clip) ? &n.clip : nullptr;
        if (leaf(n) && clips[i] == kMissing && !synth && !event && together(h.container)) continue;
        Program::Child c;
        c.holder = static_cast<uint32_t>(i + 1);
        c.group = !leaf(n);
        c.synth = synth;
        c.event = event;
        c.clip = clips[i];
        c.hasWhen = !n.when.empty();
        if (c.hasWhen && !parseFinite(n.when, c.when)) {
            c.when = std::numeric_limits<float>::quiet_NaN();
            if (const uint32_t param = paramNamed(d, h.param); param != kMissing) stateValue(d.params[param], n.when, c.when);
        }
        h.whens = h.whens || c.hasWhen;
        if (n.weight != 1.0f && h.weights.empty()) h.weights.assign(h.children.size(), 1.0f);
        if (!h.weights.empty()) h.weights.push_back(std::max(n.weight, 0.0f));
        p.holders[i + 1].placed = true;
        p.holders[i + 1].parent = parent;
        p.holders[i + 1].slot = static_cast<uint32_t>(h.children.size());
        h.children.push_back(c);
    }
    for (Program::Holder& h : p.holders)
        if (h.container == Container::Blend) placeBlend(h);

    for (const ModulatorDef& m : d.modulators) p.buses.push_back(m.kind == ModulatorKind::Follower ? bus(m.bus.empty() ? "master" : m.bus) : kMissing);
    for (const CurveDef& def : d.curves) {
        if (def.points.empty()) continue;
        Program::Curve c;
        c.def = &def;
        c.from = paramNamed(d, def.from);
        for (size_t i = 0; c.from == kMissing && i < d.modulators.size(); ++i)
            if (d.modulators[i].name == def.from) {
                c.from = static_cast<uint32_t>(i);
                c.modulator = true;
            }
        if (c.from == kMissing) continue;
        constexpr std::string_view kSend = "send.";
        if (std::string_view(def.target).starts_with(kSend)) { // before anything else: a bus may have dots in its name
            const std::string_view to = std::string_view(def.target).substr(kSend.size());
            const auto send = std::find_if(d.sends.begin(), d.sends.end(), [&](const SendDef& s) { return s.bus == to; });
            if (send == d.sends.end()) continue;
            c.target = Program::Target::Send;
            c.index = static_cast<uint32_t>(send - d.sends.begin());
            p.sends = static_cast<uint32_t>(d.sends.size());
            p.curves.push_back(c);
            continue;
        }
        const auto [part, value] = splitTarget(def.target);
        if (part.data()) {
            const auto effect = std::find_if(d.effects.begin(), d.effects.end(), [name = part](const EffectDef& e) { return e.id == name; });
            if (effect != d.effects.end()) {
                const uint32_t key = value == "on" ? kEffectValues : effectKeyNamed(effect->kind, value);
                if (key == kNoKey) continue;
                c.target = Program::Target::Effect;
                c.index = static_cast<uint32_t>(effect - d.effects.begin()) * kEffectSlots + key;
                p.effects = static_cast<uint32_t>(d.effects.size()) * kEffectSlots;
                p.curves.push_back(c);
                continue;
            }
            const auto at = ids.find(std::string(part));
            if (at == ids.end()) continue;
            c.holder = at->second;
            if (const NodeDef& node = d.nodes[c.holder - 1]; node.kind == NodeKind::Synth && value != "volume" && value != "pitch" && value != "lowpass" && synthCurves(node.synth, value)) {
                c.target = Program::Target::Synth;
                c.index = (c.holder - 1) * kSynthValues + synthKeyNamed(node.synth.kind, value);
                p.synths = static_cast<uint32_t>(d.nodes.size()) * kSynthValues;
                p.curves.push_back(c);
                continue;
            }
        }
        if (value == "volume") c.target = Program::Target::Volume;
        else if (value == "pitch") c.target = Program::Target::Pitch;
        else if (value == "lowpass") c.target = Program::Target::Lowpass;
        else if (value == "flat" && c.holder == 0) c.target = Program::Target::Flat;
        else if (value == "spread" && c.holder == 0) c.target = Program::Target::Spread;
        else continue;
        p.space = p.space || c.target == Program::Target::Flat || c.target == Program::Target::Spread;
        for (const CurvePoint& point : def.points) c.peak = std::max(c.peak, point.y);
        if (c.target == Program::Target::Lowpass) p.holders[c.holder].lowpass = true;
        if (c.modulator && c.target == Program::Target::Volume && c.holder == 0 && d.modulators[c.from].kind == ModulatorKind::Adsr) {
            c.life = true;
            p.release = std::max(p.release, d.modulators[c.from].release);
        }
        p.curves.push_back(c);
    }
    return program;
}

float blendWeight(const Program::Holder& h, uint32_t child, float value) {
    const Program::Child& c = h.children[child];
    if (value < c.when) return c.below < c.when ? std::max((value - c.below) / (c.when - c.below), 0.0f) : 1.0f;
    if (value > c.when) return c.above > c.when ? std::max((c.above - value) / (c.above - c.when), 0.0f) : 1.0f;
    return value == c.when ? 1.0f : 0.0f;
}

uint32_t switchChild(const Program::Holder& h, float value) {
    const auto count = static_cast<uint32_t>(h.children.size());
    if (count == 0) return kMissing;
    if (!h.whens) return static_cast<uint32_t>(std::lround(std::clamp(std::isfinite(value) ? value : 0.0f, 0.0f, static_cast<float>(count - 1))));
    uint32_t best = kMissing, other = kMissing;
    float nearest = 0.5f;
    for (uint32_t i = 0; i < count; ++i) {
        const Program::Child& c = h.children[i];
        if (!c.hasWhen) {
            if (other == kMissing) other = i;
            continue;
        }
        const float away = std::fabs(value - c.when);
        if (away < nearest || (best == kMissing && away <= nearest)) {
            best = i;
            nearest = away;
        }
    }
    return best != kMissing ? best : other;
}

void releaseModulators(Motion& m) {
    if (m.released) return;
    m.released = true;
    // Only adsr look at these two again
    for (Motion::Modulator& s : m.modulators) s.from = s.value;
}

void moveModulators(Motion& m, const EventDef& d, const Program& p, const std::function<float(uint32_t)>& heard, double dt) {
    for (size_t i = 0; i < d.modulators.size(); ++i) {
        const ModulatorDef& def = d.modulators[i];
        Motion::Modulator& s = m.modulators[i];
        switch (def.kind) {
        case ModulatorKind::Lfo:
            if (!m.fresh) s.age += static_cast<double>(std::max(def.rate, 0.0f)) * dt;
            s.value = lfoValue(def.shape, s.age + static_cast<double>(def.phase), s.seed);
            break;
        case ModulatorKind::Adsr: {
            const float step = static_cast<float>(dt);
            if (m.released) {
                s.value = def.release > 0.0f ? std::max(s.value - s.from * step / def.release, 0.0f) : 0.0f;
                break;
            }
            if (!m.fresh) s.age += dt;
            const float at = static_cast<float>(s.age), sustain = std::clamp(def.sustain, 0.0f, 1.0f);
            if (at < def.attack) s.value = at / def.attack;
            else if (at < def.attack + def.decay) s.value = 1.0f + (sustain - 1.0f) * (at - def.attack) / def.decay;
            else s.value = sustain;
            break;
        }
        case ModulatorKind::Follower: {
            const float level = heard(p.buses[i]);
            const float db = level > 0.0f ? 20.0f * std::log10(level) : -200.0f;
            const float to = def.max > def.min ? std::clamp((db - def.min) / (def.max - def.min), 0.0f, 1.0f) : (db >= def.max ? 1.0f : 0.0f);
            const float seconds = to > s.value ? def.attack : def.release;
            if (m.fresh || seconds <= 0.0f) s.value = to;
            else s.value += (to - s.value) * (1.0f - std::exp(-static_cast<float>(dt) / seconds));
            break;
        }
        }
    }
}

void applyCurves(Motion& m, const Program& p) {
    std::fill(m.gains.begin(), m.gains.end(), Motion::Gain{});
    m.life = 1.0f;
    m.flat = m.spread = 0.0f;
    if (p.sends) m.sends.assign(p.sends, 1.0f);
    if (p.effects) m.effects.assign(p.effects, std::numeric_limits<float>::quiet_NaN());
    if (p.synths) m.synths.assign(p.synths, std::numeric_limits<float>::quiet_NaN());
    for (const Program::Curve& c : p.curves) {
        const float y = curveValue(c.def->points, c.modulator ? m.modulators[c.from].value : m.params[c.from]);
        Motion::Gain& g = m.gains[c.holder];
        switch (c.target) {
        case Program::Target::Volume:
            (c.life ? m.life : g.volume) *= std::max(y, 0.0f);
            g.reach *= std::max(c.modulator ? c.peak : y, 0.0f);
            break;
        case Program::Target::Pitch: g.pitch *= std::max(y, 0.0f); break;
        case Program::Target::Lowpass:
            if (y > 0.0f) g.lowpass = g.lowpass > 0.0f ? std::min(g.lowpass, y) : y;
            break;
        case Program::Target::Send: m.sends[c.index] *= std::max(y, 0.0f); break;
        case Program::Target::Effect: m.effects[c.index] = y; break;
        case Program::Target::Synth: m.synths[c.index] = y; break;
        case Program::Target::Flat: m.flat = std::max(m.flat, y); break;
        case Program::Target::Spread: m.spread = std::max(m.spread, y); break;
        }
    }
}

} // namespace mkaudio
