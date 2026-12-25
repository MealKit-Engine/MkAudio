// What a sound of an event with effects or sends goes through (Wire), how it rings on after its end, and the recordings of convolution effects.
// The sends and effects of a bus are in MixerBuses.cpp
#include "MixerImpl.h"

#include "EffectDefs.h"
#include "mkaudio/Check.h"

namespace mkaudio {
namespace {

std::vector<EffectDef> thatPlay(const std::vector<EffectDef>& effects) {
    return {effects.begin(), effects.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(effects.size(), kMaxEventEffects))};
}

} // namespace

ChainNeeds Mixer::Impl::needs(const Bus* own) {
    ChainNeeds n;
    n.rate = ma_engine_get_sample_rate(&engine);
    n.channels = ma_engine_get_channels(&engine);
    n.level = [this, own](const std::string& name) -> const std::atomic<float>* {
        const Bus& b = *buses[bus(name)];
        return &b == own ? nullptr : &b.fx.level;
    };
    n.impulse = [this](const ClipRef& ir) { return impulse(ir.file); };
    return n;
}

std::shared_ptr<const Impulse> Mixer::Impl::impulse(const std::string& file) {
    if (file.empty()) return nullptr;
    if (const auto known = impulses.find(file); known != impulses.end()) return known->second;
    std::shared_ptr<const Impulse> made;
    if (!tooBig(file) && openable(file)) {
        const uint32_t rate = ma_engine_get_sample_rate(&engine);
        const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, rate);
        ma_decoder decoder;
        if (ma_decoder_init_vfs(&vfs, file.c_str(), &config, &decoder) == MA_SUCCESS) {
            const size_t channels = decoder.outputChannels, most = static_cast<size_t>(kMaxImpulse * static_cast<float>(rate));
            std::vector<float> samples;
            size_t count = 0;
            while (count < most) {
                const size_t part = std::min<size_t>(most - count, 16384);
                samples.resize((count + part) * channels);
                ma_uint64 got = 0;
                ma_decoder_read_pcm_frames(&decoder, samples.data() + count * channels, part, &got);
                count += static_cast<size_t>(got);
                if (got < part) break;
            }
            ma_decoder_uninit(&decoder);
            if (count > 0 && channels > 0) made = Impulse::make(samples.data(), count, static_cast<uint32_t>(channels), rate);
        }
    }
    vfs.kept = {};
    if (!made) tell("cannot read " + file + " for a convolution");
    return impulses[file] = made;
}

void Mixer::Impl::freeImpulses() {
    if (impulses.empty()) return;
    std::unordered_set<std::string> used;
    const auto keep = [&](const std::vector<EffectDef>& effects) {
        for (const EffectDef& e : effects)
            if (e.kind == EffectKind::Convolution) used.insert(e.ir.file);
    };
    for (const auto& b : buses) keep(b->def.effects);
    for (const EventInfo& e : events) keep(e.def.effects);
    std::erase_if(impulses, [&](const auto& i) { return !i.second || !used.contains(i.first); }); // one that failed is tried again next time
}

void Mixer::Impl::reloadImpulse(const std::string& file) {
    const auto uses = [&](const std::vector<EffectDef>& effects) {
        return std::any_of(effects.begin(), effects.end(), [&](const EffectDef& e) { return e.kind == EffectKind::Convolution && e.ir.file == file; });
    };
    impulses.erase(file);
    for (auto& b : buses) {
        if (!uses(b->def.effects)) continue;
        const std::vector<EffectDef> effects = std::move(b->def.effects);
        b->def.effects.clear();
        setEffects(*b, effects);
        b->def.effects = effects;
    }
    std::erase_if(resting, [&](const auto& w) { return uses(w->effects); });
    for (auto& w : tails)
        if (uses(w->effects)) w->to.clear(); // no sound gets it after this
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (Voice& v = voices[i]; v.used && v.real && v.wire && uses(v.wire->effects)) rewire(v, true);
    if (setsWritten) writeSets();
}

void Mixer::Impl::openWire(Voice& v) {
    const EventInfo& e = events[v.event];
    if (v.wire || (e.def.effects.empty() && e.def.sends.empty())) return;
    std::vector<ma_node*> to{&buses[e.bus]->group};
    for (size_t i = 0; i < e.sendTo.size() && i < kMaxEventSends; ++i) to.push_back(&buses[e.sendTo[i]]->group);
    const std::vector<EffectDef> effects = thatPlay(e.def.effects);
    std::unique_ptr<Wire> wire;
    for (auto& w : resting) {
        if (w->to != to || !sameChain(w->effects, effects) || !gate.passed(w->round)) continue;
        std::swap(w, resting.back());
        wire = std::move(resting.back());
        resting.pop_back();
        if (wire->chain) wire->chain->clear();
        break;
    }
    if (!wire) {
        wire = std::make_unique<Wire>();
        wire->to = std::move(to);
        if (!openTap(wire->tap, engine, wire->to)) return; // it plays dry
        ChainNeeds n = needs(nullptr);
        n.frames = wire->tap.base.cachedDataCapInFramesPerBus;
        wire->chain = buildChain(effects, kMaxEventEffects, n);
        wire->tap.chain.store(wire->chain.get(), std::memory_order_release);
    }
    wire->effects = effects;
    wire->cut = false;
    if (wire->chain) setValues(*wire->chain, effects);
    v.wire = std::move(wire);
    turnWire(v);
    gate.start(v.wire->tap);
}

void Mixer::Impl::turnWire(Voice& v) {
    const EventDef& d = events[v.event].def;
    Wire& w = *v.wire;
    const float gain = wideGain(v);
    const EventInfo& e = events[v.event];
    w.tap.want[0].store(v.onlySends && !buses[e.bus]->leads ? 0.0f : gain, std::memory_order_relaxed);
    const std::vector<float> none;
    const std::vector<float>& sends = v.live ? v.live->motion.sends : none;
    for (size_t i = 0; i + 1 < w.to.size() && i < d.sends.size(); ++i) // both lists differ only until rewire
        w.tap.want[i + 1].store(v.onlySends && !buses[e.sendTo[i]]->leads ? 0.0f : gain * std::clamp(d.sends[i].amount * (i < sends.size() ? sends[i] : 1.0f), 0.0f, kMaxSend),
                                std::memory_order_relaxed);
    if (!w.chain || !v.live) return;
    const std::vector<float>& turned = v.live->motion.effects;
    for (size_t i = 0; i < w.effects.size() && (i + 1) * kEffectSlots <= turned.size(); ++i) {
        Chain::Slot* const slot = w.chain->find(w.effects[i].id);
        if (!slot) continue;
        const float* const values = turned.data() + i * kEffectSlots;
        for (uint32_t k = 0; k < effectKeys(slot->kind).size(); ++k)
            if (!std::isnan(values[k])) setValue(*slot, k, values[k]);
        if (!std::isnan(values[kEffectValues])) slot->on.store(values[kEffectValues] >= 0.5f, std::memory_order_relaxed);
    }
}

void Mixer::Impl::dropWire(std::unique_ptr<Wire> wire) {
    if (!wire->chain) {
        rest(std::move(wire));
        return;
    }
    wire->until = time + kTailSeconds;
    tails.push_back(std::move(wire));
    size_t ringing = 0;
    for (const auto& w : tails) ringing += !w->cut;
    if (ringing <= kMaxTails) return;
    for (auto& w : tails)
        if (!w->cut) { // the oldest
            cutTail(*w);
            break;
        }
}

void Mixer::Impl::cutTail(Wire& w) {
    if (w.cut) return;
    w.cut = true;
    w.round = gate.rounds();
    w.until = time + 0.5; // when nothing is mixed at all
    for (std::atomic<float>& gain : w.tap.want) gain.store(0.0f, std::memory_order_relaxed); // over one chunk (10 ms)
}

void Mixer::Impl::rest(std::unique_ptr<Wire> wire) {
    gate.stop(wire->tap);
    wire->round = gate.rounds();
    if (wire->to.empty()) return;
    resting.push_back(std::move(wire));
    if (resting.size() > desc.maxVoices) resting.erase(resting.begin());
}

void Mixer::Impl::runTails() {
    const double rate = ma_engine_get_sample_rate(&engine);
    for (size_t i = 0; i < tails.size();) {
        Wire& w = *tails[i];
        bool over = false;
        if (w.cut) over = gate.passed(w.round + 1) || time >= w.until;
        else if (static_cast<double>(w.tap.quiet.load(std::memory_order_relaxed)) >= (0.1 + w.chain->ringing()) * rate) over = true;
        else if (time >= w.until) cutTail(w);
        if (!over) {
            ++i;
            continue;
        }
        std::unique_ptr<Wire> done = std::move(tails[i]);
        tails.erase(tails.begin() + static_cast<std::ptrdiff_t>(i));
        rest(std::move(done));
    }
}

void Mixer::Impl::rewire(Voice& v, bool anew) {
    const EventInfo& e = events[v.event];
    if (!v.real || (!v.wire && e.def.effects.empty() && e.def.sends.empty())) return;
    if (v.wire && !anew) {
        bool same = v.wire->to.front() == &buses[e.bus]->group && v.wire->to.size() == 1 + std::min<size_t>(e.sendTo.size(), kMaxEventSends) &&
                    !(e.def.effects.empty() && e.def.sends.empty());
        for (size_t i = 1; same && i < v.wire->to.size(); ++i) same = v.wire->to[i] == &buses[e.sendTo[i - 1]]->group;
        const std::vector<EffectDef> effects = thatPlay(e.def.effects);
        if (same && sameChain(v.wire->effects, effects)) {
            v.wire->effects = effects;
            if (v.wire->chain) setValues(*v.wire->chain, effects);
            turnWire(v);
            return;
        }
    }
    std::unique_ptr<Wire> old = std::move(v.wire);
    if (old && anew) old->to.clear(); // as above
    openWire(v);
    ma_node* const target = wayOut(v);
    eachLayer(v, [&](Layer& l) {
        ma_node* const last = l.lpf_ ? static_cast<ma_node*>(&l.lpf.base) : &l.sound;
        ma_node_detach_output_bus(last, 0);
        ma_node_attach_output_bus(last, 0, target, 0);
    });
    if (old) dropWire(std::move(old));
    apply(v);
}

} // namespace mkaudio
