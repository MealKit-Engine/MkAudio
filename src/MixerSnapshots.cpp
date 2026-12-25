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
    if (ready) writeSets();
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
            for (size_t i = 0; i < b->sendOut.size(); ++i)
                if (b->sendOut[i]) b->tap->want[b->sendOut[i]].store(std::clamp(b->def.sends[i].amount, 0.0f, kMaxSend), std::memory_order_relaxed);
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
            const std::string_view what = set.what;
            if (what.starts_with("send.")) {
                while (t.index < d.sends.size() && d.sends[t.index].bus != what.substr(5)) ++t.index;
                if (t.index == d.sends.size()) continue;
                t.kind = SetTarget::Kind::Send;
            } else if (const size_t dot = what.find('.'); dot != std::string_view::npos) {
                while (t.index < d.effects.size() && d.effects[t.index].id != what.substr(0, dot)) ++t.index;
                if (t.index == d.effects.size()) continue;
                t.kind = SetTarget::Kind::On;
                if (const std::string_view key = what.substr(dot + 1); key != "on") {
                    t.kind = SetTarget::Kind::Effect;
                    t.key = effectKeyNamed(d.effects[t.index].kind, key);
                    if (t.key == kNoKey) continue;
                }
            } else if (t.number = busKeyNamed(what); !t.number) {
                continue;
            }
            const auto known = std::find(setTargets.begin(), setTargets.end(), t);
            s.targets[i] = static_cast<uint32_t>(known - setTargets.begin());
            if (known == setTargets.end()) setTargets.push_back(t);
        }
    }
}

void Mixer::Impl::setTarget(const SetTarget& t, float value) {
    Bus& b = *buses[t.bus];
    switch (t.kind) {
    case SetTarget::Kind::Number: b.now.*(t.number->value) = value; return; // applyNumbers follows
    case SetTarget::Kind::Send:
        if (t.index < b.sendOut.size() && b.sendOut[t.index]) b.tap->want[b.sendOut[t.index]].store(value, std::memory_order_relaxed);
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
    if (order.empty() && !setsWritten) return;
    setsWritten = !order.empty();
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
        for (const SnapshotState* s : order)
            for (size_t k = 0; k < s->targets.size(); ++k)
                if (s->targets[k] == i) now = blend(now, std::clamp(s->def.sets[k].value, low, high), std::min(s->strength(), 1.0f), ratios);
        setTarget(t, now);
        if (t.kind == SetTarget::Kind::Number) numbers[t.bus] = true;
    }
    for (size_t i = 0; i < buses.size(); ++i)
        if (numbers[i]) applyNumbers(*buses[i]);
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
    for (const SnapshotState& s : m->snapshots) out.push_back({s.def.name, s.on, s.weight, s.intensity, s.def.priority, s.def.output});
}

} // namespace mkaudio
