// Snapshots: fades, intensity and priority, the values they set on buses, and output presets
#include "MixerImpl.h"

#include "EffectDefs.h"

namespace mkaudio {
namespace {

SnapshotState named(std::string_view name) { // not defined (yet): kept by name
    SnapshotState s;
    s.def.name = std::string(name);
    return s;
}

// How far v goes to `to`. Even in ratios where the key is
float blend(float v, float to, float weight, bool log) {
    if (weight >= 1.0f) return to;
    if (log && v > 0.0f && to > 0.0f) return v * std::pow(to / v, weight);
    return lerpf(v, to, weight);
}

} // namespace

void Mixer::Impl::setSnapshots(std::vector<SnapshotDef> defs) {
    std::vector<SnapshotState> next;
    for (SnapshotDef& d : defs) {
        next.emplace_back();
        next.back().def = std::move(d);
    }
    for (const SnapshotState& old : snapshots) { // on/fade carry over by name (also ones turned on before they were defined)
        bool found = false;
        for (SnapshotState& s : next)
            if (s.def.name == old.def.name) {
                s.on = old.on && !old.def.output;
                s.weight = old.weight;
                s.intensity = old.intensity;
                s.amount = old.amount;
                s.values = old.values;
                s.driven = old.driven;
                found = true;
            }
        if (found || ((!old.on || old.def.output) && old.intensity == 1.0f)) continue;
        next.push_back(named(old.def.name));
        SnapshotState& s = next.back();
        s.def.fade = old.def.fade;
        s.on = old.on && !old.def.output;
        s.weight = old.weight;
        s.intensity = old.intensity;
        s.amount = old.amount;
    }
    snapshots = std::move(next);
    snapshotsGiven = true;
    chooseOutput();
    findTargets();
    if (ready) {
        drive(0.0f);
        writeSets();
    }
}

void Mixer::Impl::chooseOutput() {
    bool found = output.empty();
    for (SnapshotState& s : snapshots) {
        if (!s.def.output) continue;
        s.on = s.def.name == output;
        found = found || s.on;
    }
    if (!found && snapshotsGiven) tell("there is no output preset " + output);
}

void Mixer::Impl::findTargets() {
    // What was set goes back first: the old targets may not be among the new ones
    if (setsWritten && ready) {
        for (const auto& b : buses) {
            b->now = b->def;
            applyNumbers(*b);
            if (b->chain) setValues(*b->chain, b->def.effects);
            for (size_t i = 0; i < b->sendAmount.size(); ++i) b->sendAmount[i] = std::clamp(b->def.sends[i].amount, 0.0f, kMaxSend);
            writeSends(*b);
        }
    }
    setsWritten = false;
    setTargets.clear();
    for (SnapshotState& s : snapshots) {
        s.targets.assign(s.def.sets.size(), kMissing);
        for (size_t i = 0; i < s.def.sets.size(); ++i) {
            const SnapshotSet& set = s.def.sets[i];
            SetTarget t;
            while (t.bus < buses.size() && buses[t.bus]->name != set.bus) ++t.bus;
            if (t.bus == buses.size() || !std::isfinite(set.value)) continue;
            const BusDef& d = buses[t.bus]->def;
            if (!resolveTarget(d, set.what, t)) continue;
            s.targets[i] = targetIndex(t);
        }
    }
    drivesSets = false;
    for (uint32_t i = 0; i < buses.size(); ++i) {
        Bus& b = *buses[i];
        b.drivenTargets.assign(b.def.curves.size(), kMissing);
        for (size_t c = 0; c < b.def.curves.size(); ++c) {
            const std::string& what = b.def.curves[c].target;
            if (what == "volume" || what == "lowpass" || b.def.curves[c].points.empty()) continue;
            SetTarget t;
            t.bus = i;
            if (!resolveTarget(b.def, what, t)) continue;
            b.drivenTargets[c] = targetIndex(t);
            drivesSets = true;
        }
    }
}

uint32_t Mixer::Impl::targetIndex(const SetTarget& t) {
    const auto known = std::find(setTargets.begin(), setTargets.end(), t);
    const auto index = static_cast<uint32_t>(known - setTargets.begin());
    if (known == setTargets.end()) setTargets.push_back(t);
    return index;
}

bool Mixer::Impl::resolveTarget(const BusDef& d, std::string_view what, SetTarget& t) const {
    if (what.starts_with("send.")) {
        while (t.index < d.sends.size() && d.sends[t.index].bus != what.substr(5)) ++t.index;
        if (t.index == d.sends.size()) return false;
        t.kind = SetTarget::Kind::Send;
    } else if (const size_t dot = what.find('.'); dot != std::string_view::npos) {
        while (t.index < d.effects.size() && d.effects[t.index].id != what.substr(0, dot)) ++t.index;
        if (t.index == d.effects.size()) return false;
        t.kind = SetTarget::Kind::On;
        if (const std::string_view key = what.substr(dot + 1); key != "on") {
            t.kind = SetTarget::Kind::Effect;
            t.key = effectKeyNamed(d.effects[t.index].kind, key);
            if (t.key == kNoKey) return false;
        }
    } else if (t.number = busKeyNamed(what); !t.number) {
        return false;
    }
    return true;
}

// Where the parameters of a bus or snapshot are now: the game's values, at their speed
void Mixer::Impl::moveValues(const std::vector<ParamDef>& params, std::vector<std::pair<std::string, float>>& values, float dt) const {
    std::vector<std::pair<std::string, float>> next;
    next.reserve(params.size());
    for (const ParamDef& p : params) {
        const float target = gameValue(params, p.name);
        const auto at = std::find_if(values.begin(), values.end(), [&](const auto& v) { return v.first == p.name; });
        float now = at == values.end() ? target : at->second;
        if (p.speed > 0.0f) now += std::clamp(target - now, -p.speed * dt, p.speed * dt);
        else now = target;
        next.emplace_back(p.name, now);
    }
    values = std::move(next);
}

float Mixer::Impl::curveOf(const CurveDef& c, const std::vector<std::pair<std::string, float>>& values) const {
    for (const auto& v : values)
        if (v.first == c.from) return curveValue(c.points, v.second);
    return curveValue(c.points, gameValue({}, c.from)); // not declared: the value as it is
}

void Mixer::Impl::drive(float dt) {
    for (auto& bp : buses) {
        Bus& b = *bp;
        if (b.def.curves.empty()) {
            if (b.driven != 1.0f || b.drivenLowpass != 0.0f) {
                b.driven = 1.0f;
                b.drivenLowpass = 0.0f;
                applyBusVolume(b);
            }
            continue;
        }
        moveValues(b.def.params, b.values, dt);
        b.driven = 1.0f;
        b.drivenLowpass = 0.0f;
        for (const CurveDef& c : b.def.curves) {
            if (c.points.empty()) continue;
            if (c.target == "volume") b.driven *= std::max(curveOf(c, b.values), 0.0f);
            else if (c.target == "lowpass") {
                const float hz = curveOf(c, b.values);
                if (hz > 0.0f) b.drivenLowpass = b.drivenLowpass > 0.0f ? std::min(b.drivenLowpass, hz) : hz;
            }
        }
    }
    for (SnapshotState& s : snapshots) {
        float value = 1.0f;
        bool has = false;
        if (!s.def.output && !s.def.curves.empty())
            for (const CurveDef& c : s.def.curves)
                if (c.target == "intensity" && !c.points.empty()) has = true;
        if (!has) {
            s.driven = false;
            continue;
        }
        moveValues(s.def.params, s.values, dt);
        for (const CurveDef& c : s.def.curves)
            if (c.target == "intensity" && !c.points.empty()) value *= std::clamp(curveOf(c, s.values), 0.0f, 1.0f);
        const float target = value * s.intensity, step = s.def.fade > 0.0f ? dt / s.def.fade : 1.0f;
        if (!s.driven && s.weight == 0.0f) s.amount = target; // nothing is heard of it yet: it begins there
        else if (!s.driven) s.amount *= s.weight;               // it was on already: from as much as is heard of it
        s.amount += std::clamp(target - s.amount, -step, step);
        s.weight = 1.0f;
        s.driven = true;
    }
}

void Mixer::Impl::resetMixParams() {
    std::unordered_set<std::string_view> used;
    for (const auto& b : buses)
        for (const CurveDef& c : b->def.curves) used.insert(c.from);
    for (const SnapshotState& s : snapshots)
        for (const CurveDef& c : s.def.curves) used.insert(c.from);
    std::erase_if(globals, [&](const GivenParam& g) { return used.contains(g.name); });
    for (auto& b : buses) b->values.clear();
    for (SnapshotState& s : snapshots) {
        s.values.clear();
        if (s.driven) s.weight = 0.0f; // begins anew
        s.driven = false;
    }
}

void Mixer::Impl::setTarget(const SetTarget& t, float value) {
    Bus& b = *buses[t.bus];
    switch (t.kind) {
    case SetTarget::Kind::Number: b.now.*(t.number->value) = value; return; // applyNumbers follows
    case SetTarget::Kind::Send:
        if (t.index >= b.sendAmount.size()) return;
        b.sendAmount[t.index] = value;
        writeSends(b);
        return;
    case SetTarget::Kind::Effect:
    case SetTarget::Kind::On: break;
    }
    Chain::Slot* const slot = b.chain ? b.chain->find(b.def.effects[t.index].id) : nullptr;
    if (!slot) return;
    if (t.kind == SetTarget::Kind::On) slot->on.store(value >= 0.5f, std::memory_order_relaxed);
    else setValue(*slot, t.key, value);
}

void Mixer::Impl::writeSets() {
    std::vector<const SnapshotState*> order;
    if (!setTargets.empty())
        for (const SnapshotState& s : snapshots)
            if (s.strength() > 0.0f && !s.targets.empty()) order.push_back(&s);
    if (order.empty() && !setsWritten && !drivesSets) {
        dropHdr();
        return;
    }
    setsWritten = !order.empty() || drivesSets;
    std::stable_sort(order.begin(), order.end(), [](const SnapshotState* a, const SnapshotState* b) {
        return a->def.output != b->def.output ? b->def.output : a->def.priority < b->def.priority;
    });
    std::vector<bool> numbers(buses.size(), false);
    for (uint32_t i = 0; i < setTargets.size(); ++i) {
        const SetTarget& t = setTargets[i];
        const BusDef& d = buses[t.bus]->def;
        const auto [value, low, high, ratios] = [&]() -> std::tuple<float, float, float, bool> {
            switch (t.kind) {
            case SetTarget::Kind::Number: return {d.*(t.number->value), t.number->key.min, t.number->key.max, t.number->key.log};
            case SetTarget::Kind::Send: return {d.sends[t.index].amount, 0.0f, kMaxSend, false};
            case SetTarget::Kind::On: return {d.effects[t.index].on ? 1.0f : 0.0f, 0.0f, 1.0f, false};
            case SetTarget::Kind::Effect: break;
            }
            const EffectKey& key = effectKeys(d.effects[t.index].kind)[t.key];
            return {d.effects[t.index].values[t.key], key.min, key.max, key.log};
        }();
        float now = std::clamp(value, low, high);
        if (drivesSets) { // a game value has it: snapshots go from there
            const Bus& b = *buses[t.bus];
            for (size_t c = 0; c < b.drivenTargets.size(); ++c) {
                if (b.drivenTargets[c] != i) continue;
                const float moved = curveOf(b.def.curves[c], b.values);
                now = std::clamp(t.kind == SetTarget::Kind::Send ? now * moved : moved, low, high);
            }
        }
        for (const SnapshotState* s : order)
            for (size_t k = 0; k < s->targets.size(); ++k)
                if (s->targets[k] == i) now = blend(now, std::clamp(s->def.sets[k].value, low, high), std::min(s->strength(), 1.0f), ratios);
        setTarget(t, now);
        if (t.kind == SetTarget::Kind::Number) numbers[t.bus] = true;
    }
    for (size_t i = 0; i < buses.size(); ++i)
        if (numbers[i]) applyNumbers(*buses[i]);
    dropHdr();
}

void Mixer::Impl::setEffect(std::string_view busName, std::string_view effect, std::string_view key, float value) {
    if (!std::isfinite(value)) return;
    for (const auto& b : buses) {
        if (b->name != busName) continue;
        for (EffectDef& e : b->def.effects) {
            if (e.id != effect) continue;
            const uint32_t k = effectKeyNamed(e.kind, key);
            if (key == "on") e.on = value >= 0.5f;
            else if (k != kNoKey) e.values[k] = value;
            else break;
            if (Chain::Slot* const slot = b->chain ? b->chain->find(e.id) : nullptr) {
                if (k == kNoKey) slot->on.store(e.on, std::memory_order_relaxed);
                else setValue(*slot, k, value);
            }
            writeSets(); // a snapshot may have the last word
            return;
        }
    }
    tell("there is no " + std::string(effect) + "." + std::string(key) + " on bus " + std::string(busName));
}

void Mixer::setSnapshots(std::vector<SnapshotDef> snapshots) { m->setSnapshots(std::move(snapshots)); }

void Mixer::setSnapshot(std::string_view name, bool on) {
    for (SnapshotState& s : m->snapshots)
        if (s.def.name == name) {
            if (s.def.output) m->tell("snapshot " + s.def.name + " is an output preset: only setOutput turns it on");
            else s.on = on;
            return;
        }
    if (!on) return;
    m->snapshots.push_back(named(name));
    m->snapshots.back().on = true;
}

bool Mixer::snapshot(std::string_view name) const {
    for (const SnapshotState& s : m->snapshots)
        if (s.def.name == name) return s.on;
    return false;
}

void Mixer::setSnapshotIntensity(std::string_view name, float amount) {
    if (!std::isfinite(amount)) return;
    amount = std::clamp(amount, 0.0f, 1.0f);
    for (SnapshotState& s : m->snapshots)
        if (s.def.name == name) {
            s.intensity = amount;
            if (s.weight == 0.0f) s.amount = amount; // nothing is heard of it yet
            return;
        }
    if (amount == 1.0f) return;
    m->snapshots.push_back(named(name));
    m->snapshots.back().intensity = m->snapshots.back().amount = amount;
}

void Mixer::resetMixParams() {
    if (m->ready) m->resetMixParams();
}

void Mixer::setOutput(std::string_view name) {
    if (m->output == name) return;
    m->output = std::string(name);
    m->chooseOutput();
}

const std::string& Mixer::output() const { return m->output; }

void Mixer::setEffect(std::string_view bus, std::string_view effect, std::string_view key, float value) {
    if (m->ready) m->setEffect(bus, effect, key, value);
}

void Mixer::snapshots(std::vector<SnapshotInfo>& out) const {
    out.clear();
    for (const SnapshotState& s : m->snapshots) out.push_back({s.def.name, s.on, s.driven ? s.strength() : s.weight, s.intensity, s.def.priority, s.def.output});
}

} // namespace mkaudio
