// Buses: their effects node (audio thread), definitions, routing, ducking, snapshot volumes and reverb
#include "MixerImpl.h"

#include "EffectDefs.h"

#include <cstring>

namespace mkaudio {

void publishLoudness(FxNode& fx, const LoudnessInfo& i) {
    const float values[6] = {i.momentary, i.shortTerm, i.integrated, i.maxMomentary, i.truePeak, i.seconds};
    for (int k = 0; k < 6; ++k) fx.loudness[k].store(values[k], std::memory_order_relaxed);
}

void CpuMeter::begin() {
    const bool now = on.load(std::memory_order_relaxed);
    if (now && !runs) {
        first = ++window;
        blocks = 0;
        busy = lasts = most = allBuses = 0.0;
    }
    runs = now;
    if (!runs) return;
    ++block;
    buses = 0.0;
    from = Clock::now();
}

void CpuMeter::end(uint64_t frames, uint32_t rate) {
    if (!runs || frames == 0) return;
    const double took = std::chrono::duration<double>(Clock::now() - from).count(), length = static_cast<double>(frames) / rate;
    ++blocks;
    busy += took;
    lasts += length;
    allBuses += buses;
    most = std::max(most, took / length);
    if (took > length) overruns.fetch_add(1, std::memory_order_relaxed);
    const bool whole = lasts >= 1.0;
    if (!whole && window != first) return;
    load.store(static_cast<float>(busy / lasts), std::memory_order_relaxed);
    loadMax.store(static_cast<float>(most), std::memory_order_relaxed);
    voices.store(static_cast<float>(std::max(busy - allBuses, 0.0) / blocks * 1e6), std::memory_order_relaxed);
    if (!whole) return;
    ++window;
    blocks = 0;
    busy = lasts = most = allBuses = 0.0;
}

void BusMeter::begin(const CpuMeter& m) {
    if (m.block == block) return;
    block = m.block;
    most = std::max(most, inBlock);
    inBlock = 0.0;
    if (m.window != window) {
        if (m.window != m.first && blocks > 0) show();
        window = m.window;
        blocks = 0;
        most = 0.0;
        std::fill(std::begin(took), std::end(took), 0.0);
    } else if (m.window == m.first && blocks > 0) {
        show();
    }
    ++blocks;
}

void BusMeter::show() {
    for (int i = 0; i < kParts; ++i) us[i].store(static_cast<float>(took[i] / blocks * 1e6), std::memory_order_relaxed);
    us[kParts].store(static_cast<float>(most * 1e6), std::memory_order_relaxed);
}

namespace {

void fxProcess(ma_node* node, const float** framesIn, ma_uint32* frameCountIn, float** framesOut, ma_uint32* frameCountOut) {
    FxNode* fx = reinterpret_cast<FxNode*>(node);
    const ma_uint32 channels = ma_node_get_output_channels(node, 0);
    const bool input = framesIn && framesIn[0];
    const ma_uint32 frames = input ? std::min(*frameCountIn, *frameCountOut) : *frameCountOut;
    float* out = framesOut[0];
    CpuMeter* const cpu = fx->cpu && fx->cpu->runs ? fx->cpu : nullptr;
    const CpuMeter::Clock::time_point begun = cpu ? CpuMeter::Clock::now() : CpuMeter::Clock::time_point();
    CpuMeter::Clock::time_point last = begun;
    if (cpu) fx->meters.begin(*cpu);
    const auto lap = [&](BusMeter::Part part, bool used) { // up to here it was this
        if (!cpu) return;
        const CpuMeter::Clock::time_point at = CpuMeter::Clock::now();
        if (used) fx->meters.took[part] += std::chrono::duration<double>(at - last).count();
        last = at;
    };
    if (input) std::copy(framesIn[0], framesIn[0] + frames * channels, out);
    else std::fill(out, out + frames * channels, 0.0f); // nothing connected (a reverb tail still rings)

    float eq[Equalizer::kValues];
    for (int i = 0; i < Equalizer::kValues; ++i) eq[i] = fx->eq[i].load(std::memory_order_relaxed);
    lap(BusMeter::Eq, false);
    fx->equalizer.process(out, frames, channels, eq, fx->rate);
    lap(BusMeter::Eq, eq[0] > 0.0f || eq[1] != 0.0f || eq[3] != 0.0f || eq[5] != 0.0f);

    // Lowpass (2-pole Butterworth, RBJ cookbook)
    const float cutoff = fx->cutoff.load(std::memory_order_relaxed);
    const bool lowpass = cutoff > 0.0f && cutoff < static_cast<float>(fx->rate) * 0.45f;
    if (lowpass && std::fabs(cutoff - fx->applied) > 0.5f) {
        if (fx->applied == 0.0f) std::memset(fx->z, 0, sizeof(fx->z));
        fx->applied = cutoff;
        const float w = 6.2831853f * cutoff / static_cast<float>(fx->rate);
        const float cosw = std::cos(w), alpha = std::sin(w) / (2.0f * 0.70710678f), a0 = 1.0f + alpha;
        fx->b0 = (1.0f - cosw) * 0.5f / a0;
        fx->b1 = (1.0f - cosw) / a0;
        fx->b2 = fx->b0;
        fx->a1 = -2.0f * cosw / a0;
        fx->a2 = (1.0f - alpha) / a0;
    } else if (!lowpass) {
        fx->applied = 0.0f;
    }
    if (lowpass)
        for (ma_uint32 f = 0; f < frames; ++f)
            for (ma_uint32 c = 0; c < channels; ++c) { // transposed direct form II
                float& x = out[f * channels + c];
                const float y = fx->b0 * x + fx->z[c][0];
                fx->z[c][0] = fx->b1 * x - fx->a1 * y + fx->z[c][1];
                fx->z[c][1] = fx->b2 * x - fx->a2 * y;
                x = y;
            }
    lap(BusMeter::Filter, lowpass);

    const bool compress = fx->compressorOn.load(std::memory_order_acquire);
    if (compress) {
        if (!fx->compressing) fx->compressor.clear();
        const FxNode* key = fx->sidechain.load(std::memory_order_acquire);
        float v[5];
        for (int i = 0; i < 5; ++i) v[i] = fx->comp[i].load(std::memory_order_relaxed);
        const float gain = fx->compressor.process(out, frames, channels, key ? key->level.load(std::memory_order_relaxed) : -1.0f, v[0], v[1], v[2], v[3],
                                                  v[4], fx->rate);
        fx->compressorGain.store(gain, std::memory_order_relaxed);
    } else if (fx->compressing) {
        fx->compressorGain.store(1.0f, std::memory_order_relaxed);
    }
    fx->compressing = compress;
    lap(BusMeter::Compressor, compress);

    const bool echo = fx->echoOn.load(std::memory_order_acquire);
    if (echo) {
        if (!fx->echoing) fx->repeats.clear();
        fx->repeats.process(out, frames, channels, fx->echo[0].load(std::memory_order_relaxed), fx->echo[1].load(std::memory_order_relaxed),
                            fx->echo[2].load(std::memory_order_relaxed), fx->rate);
    }
    fx->echoing = echo;
    lap(BusMeter::Echo, echo);

    // Reverb (dry passes as is, wet is added; wet eases across the chunk)
    const bool on = fx->reverbOn.load(std::memory_order_acquire);
    const float targetWet = on ? fx->wet.load(std::memory_order_relaxed) : 0.0f;
    const bool ringing = on && fx->verb.allocated && frames > 0 && (targetWet > 0.0f || fx->currentWet > 0.0f);
    if (ringing) {
        const float feedback = fx->room.load(std::memory_order_relaxed) * 0.28f + 0.7f;
        const float damp = fx->damp.load(std::memory_order_relaxed) * 0.4f;
        const float width = fx->width.load(std::memory_order_relaxed);
        const float startWet = fx->currentWet;
        for (ma_uint32 f = 0; f < frames; ++f) {
            const float w = startWet + (targetWet - startWet) * static_cast<float>(f + 1) / static_cast<float>(frames);
            const float wet1 = w * 3.0f * (width * 0.5f + 0.5f), wet2 = w * 3.0f * ((1.0f - width) * 0.5f);
            float* s = out + f * channels;
            const float in = (channels == 2 ? s[0] + s[1] : allButLfe(s, channels)) * 0.015f;
            float lr[2];
            fx->verb.process(in, feedback, damp, lr);
            s[0] += lr[0] * wet1 + lr[1] * wet2;
            s[1] += lr[1] * wet1 + lr[0] * wet2;
            addAround(s, channels, lr[0] * wet1 + lr[1] * wet2, lr[1] * wet1 + lr[0] * wet2);
        }
        fx->currentWet = targetWet;
        if (targetWet == 0.0f) fx->verb.clear(); // finished fading out: an old tail doesn't come back next time
    }

    lap(BusMeter::Reverb, ringing);

    Chain* const chain = fx->chain.load();
    if (chain) chain->process(out, frames);
    lap(BusMeter::Effects, chain != nullptr);

    if (const float sub = fx->sub.load(std::memory_order_relaxed); channels > kLfe && sub > 0.0f) { // the LFE of the buses in it went through all of the above
        if (!fx->subbing)
            for (Biquad& b : fx->lows) {
                b.clear();
                b.lowpass(120.0, fx->rate);
            }
        fx->subbing = true;
        for (ma_uint32 f = 0; f < frames; ++f) {
            float* s = out + f * channels;
            float low = allButLfe(s, channels) * 0.5f;
            for (Biquad& b : fx->lows) b.process(&low, 1, 1);
            s[kLfe] += low * sub;
        }
    } else {
        fx->subbing = false;
    }
    lap(BusMeter::Filter, fx->subbing);

    const bool limit = fx->limiterOn.load(std::memory_order_acquire);
    if (limit) {
        if (!fx->limiting) fx->limiter.clear();
        const float gain = fx->limiter.process(out, frames, channels, fx->ceiling.load(std::memory_order_relaxed));
        const float shown = fx->limiterGain.load(std::memory_order_relaxed);
        fx->limiterGain.store(std::min(gain, shown + (1.0f - shown) * 0.05f), std::memory_order_relaxed); // comes back slowly, to be readable
    } else if (fx->limiting) {
        fx->limiterGain.store(1.0f, std::memory_order_relaxed);
    }
    fx->limiting = limit;
    lap(BusMeter::Limiter, limit);

    if (fx->loudnessOn.load(std::memory_order_acquire)) {
        const bool reset = fx->loudnessReset.exchange(false, std::memory_order_acq_rel);
        if (reset) fx->meter.reset(fx->rate);
        if (fx->meter.process(out, frames, channels) || reset) publishLoudness(*fx, fx->meter.info());
    }

    if (SpectrumTap* const tap = fx->spectrum.load(std::memory_order_acquire)) tap->write(out, frames, channels);

    float level = 0.0f;
    for (ma_uint32 i = 0; i < frames * channels; ++i) level = std::max(level, std::fabs(out[i]));
    fx->level.store(level, std::memory_order_relaxed);
    if (fx->followed.load(std::memory_order_relaxed)) {
        float was = fx->loudest.load(std::memory_order_relaxed);
        while (level > was && !fx->loudest.compare_exchange_weak(was, level, std::memory_order_relaxed)) {} // the main thread takes it meanwhile
    }
    fx->peak.store(std::max(level, fx->peak.load(std::memory_order_relaxed) * 0.97f), std::memory_order_relaxed); // decays slowly
    if (input) *frameCountIn = frames;
    *frameCountOut = frames;
    if (!cpu) return;
    const double took = std::chrono::duration<double>(CpuMeter::Clock::now() - begun).count();
    fx->meters.inBlock += took;
    cpu->buses += took;
}

} // namespace

ma_node_vtable g_fxVtable = {fxProcess, nullptr, 1, 1, MA_NODE_FLAG_CONTINUOUS_PROCESSING | MA_NODE_FLAG_ALLOW_NULL_INPUT};

uint32_t Mixer::Impl::bus(std::string_view name) {
    for (uint32_t i = 0; i < buses.size(); ++i)
        if (buses[i]->name == name) return i;
    auto b = std::make_unique<Bus>();
    b->name = std::string(name);
    // bus → fx (lowpass, reverb, meter) → (master bus → master fx) → device
    ma_sound_group* parent = buses.empty() ? nullptr : &buses[0]->group;
    if (ma_sound_group_init(&engine, 0, parent, &b->group) != MA_SUCCESS) {
        log(LogLevel::Warn, "cannot create bus " + b->name);
        return 0;
    }
    const ma_uint32 channels = ma_engine_get_channels(&engine);
    ma_node_config config = ma_node_config_init();
    config.vtable = &g_fxVtable;
    config.pInputChannels = &channels;
    config.pOutputChannels = &channels;
    b->fx.rate = ma_engine_get_sample_rate(&engine);
    b->fx.cpu = &cpu;
    if (ma_node_init(ma_engine_get_node_graph(&engine), &config, nullptr, &b->fx.base) == MA_SUCCESS) {
        ma_node* next = parent ? static_cast<ma_node*>(parent) : ma_engine_get_endpoint(&engine);
        ma_node_detach_output_bus(&b->group, 0);
        ma_node_attach_output_bus(&b->group, 0, &b->fx, 0);
        ma_node_attach_output_bus(&b->fx, 0, next, 0);
        b->to = {next};
    }
    buses.push_back(std::move(b));
    const auto index = static_cast<uint32_t>(buses.size() - 1);
    if (silences()) findWays();
    return index;
}

void Mixer::Impl::applyNumbers(Bus& b) {
    const BusDef& d = b.now;
    b.duckVolume = std::clamp(d.duckVolume, 0.0f, 1.0f);
    b.duckAttack = std::max(d.duckAttack, 0.0f);
    b.duckRelease = std::max(d.duckRelease, 0.0f);
    b.fx.ceiling.store(std::pow(10.0f, std::clamp(d.ceiling, -60.0f, 0.0f) / 20.0f), std::memory_order_relaxed);
    const float eq[Equalizer::kValues] = {std::max(d.highpass, 0.0f), std::clamp(d.eqLow, -24.0f, 24.0f), d.eqLowHz, std::clamp(d.eqMid, -24.0f, 24.0f),
                                          d.eqMidHz, std::clamp(d.eqHigh, -24.0f, 24.0f), d.eqHighHz};
    for (int i = 0; i < Equalizer::kValues; ++i) b.fx.eq[i].store(eq[i], std::memory_order_relaxed);
    const float comp[5] = {std::clamp(d.compThreshold, -80.0f, 0.0f), std::max(d.compRatio, 1.0f), std::max(d.compAttack, 0.0f),
                           std::max(d.compRelease, 0.0f), std::clamp(d.compMakeup, -24.0f, 24.0f)};
    for (int i = 0; i < 5; ++i) b.fx.comp[i].store(comp[i], std::memory_order_relaxed);
    b.fx.echo[0].store(std::min(d.echoTime, Echo::kMaxSeconds), std::memory_order_relaxed);
    b.fx.echo[1].store(std::clamp(d.echoFeedback, 0.0f, 0.95f), std::memory_order_relaxed);
    b.fx.echo[2].store(std::clamp(d.echoMix, 0.0f, 1.0f), std::memory_order_relaxed);
    b.fx.sub.store(std::clamp(d.sub, 0.0f, 1.0f), std::memory_order_relaxed);
    b.fx.echoOn.store(b.def.echoTime > 0.0f && d.echoTime > 0.0f, std::memory_order_release); // a snapshot can't turn on one that the bus doesn't have
    const bool window = d.hdrWindow > 0.0f;
    hdrOn = window || (hdrOn && std::any_of(buses.begin(), buses.end(), [](const auto& o) { return o->now.hdrWindow > 0.0f; }));
    hdrMoved = hdrMoved || hdrOn; // dropHdr() follows, when the snapshots have written theirs
}

void Mixer::Impl::setEffects(Bus& b, const std::vector<EffectDef>& effects) {
    const auto missing = [&] { // one that had no recording may have it now
        return std::any_of(effects.begin(), effects.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(effects.size(), kMaxBusEffects)),
                           [&](const EffectDef& e) { return e.kind == EffectKind::Convolution && !(b.chain && b.chain->find(e.id)) && impulse(e.ir.file); });
    };
    if (sameChain(b.def.effects, effects) && !missing()) {
        if (b.chain) setValues(*b.chain, effects);
        return;
    }
    ChainNeeds n = needs(&b);
    n.frames = b.fx.base.cachedDataCapInFramesPerBus;
    std::unique_ptr<Chain> next = buildChain(effects, kMaxBusEffects, n);
    b.fx.chain.store(next.get()); // in one order for all threads with the count of rounds
    if (b.chain) retired.emplace_back(gate.rounds(), std::move(b.chain));
    b.chain = std::move(next);
}

void Mixer::Impl::setBuses(const std::vector<BusDef>& given) {
    std::vector<BusDef> defs; // buses without a definition (any more) first, at the defaults
    for (const auto& b : buses)
        if (std::none_of(given.begin(), given.end(), [&](const BusDef& d) { return d.name == b->name; })) {
            defs.emplace_back();
            defs.back().name = b->name;
        }
    defs.insert(defs.end(), given.begin(), given.end());
    std::vector<uint32_t> order; // of the file
    std::vector<uint32_t> parents(buses.size(), 0); // only what the definitions say counts for a loop, not how it was before
    for (const BusDef& d : defs) {
        if (d.name.empty()) continue;
        const uint32_t index = bus(d.name);
        Bus& b = *buses[index];
        if (std::find(order.begin(), order.end(), index) == order.end()) order.push_back(index);
        setEffects(b, d.effects);
        b.def = b.now = d;
        b.mix = std::max(d.volume, 0.0f);
        b.duckBy = d.duckBy == d.name ? std::string() : d.duckBy;
        if (d.reverb && !b.fx.verb.allocated) b.fx.verb.allocate(b.fx.rate); // before reverbOn (the audio thread reads it after)
        b.reverb = d.reverb;
        b.fx.reverbOn.store(d.reverb, std::memory_order_release);
        if (d.limiter && b.fx.limiter.size == 0) b.fx.limiter.allocate(b.fx.rate, ma_engine_get_channels(&engine)); // before limiterOn, like the reverb
        if (d.echoTime > 0.0f && b.fx.repeats.buffer.empty()) b.fx.repeats.allocate(b.fx.rate); // before echoOn
        applyNumbers(b);
        b.fx.limiterOn.store(d.limiter, std::memory_order_release);
        b.fx.sidechain.store(d.sidechain.empty() || d.sidechain == d.name ? nullptr : &buses[bus(d.sidechain)]->fx, std::memory_order_release);
        b.fx.compressorOn.store(d.compressor, std::memory_order_release);
        applyBusVolume(b);
        if (index == 0) continue; // master is at the top
        uint32_t parent = bus(d.parent.empty() ? "master" : d.parent);
        parents.resize(buses.size(), 0);
        for (uint32_t p = parent; p != 0; p = parents[p]) // following parents and reaching itself means a cycle
            if (p == index) {
                log(LogLevel::Warn, "bus " + d.name + ": parent " + d.parent + " makes a loop - using master");
                parent = 0;
                break;
            }
        parents[index] = parent;
    }
    route(parents, order);
    setsWritten = false; // Bus::now begins anew
    findTargets();
    drive(0.0f);
    for (const auto& b : buses) applyBusVolume(*b);
    writeSets();
    freeImpulses();
}

void Mixer::Impl::route(const std::vector<uint32_t>& parents, const std::vector<uint32_t>& order) {
    std::vector<std::pair<uint32_t, uint32_t>> sends; // in the order of the file: of two that lead in a circle the later one is left out
    for (const uint32_t i : order)
        for (size_t s = 0; s < buses[i]->def.sends.size() && s < kMaxBusSends; ++s) sends.emplace_back(i, bus(buses[i]->def.sends[s].bus)); // may make one
    std::vector<uint32_t> all = parents;
    all.resize(buses.size(), 0);
    const std::vector<bool> plays = sendsThatPlay(all, sends);
    std::vector<std::vector<ma_node*>> to(buses.size());
    for (uint32_t i = 0; i < buses.size(); ++i) {
        buses[i]->parent = all[i];
        buses[i]->sendOut.clear();
        buses[i]->sendTo.clear();
        if (i > 0) to[i].push_back(&buses[all[i]]->group);
    }
    for (size_t s = 0; s < sends.size(); ++s) {
        const auto [from, target] = sends[s];
        Bus& b = *buses[from];
        b.sendTo.push_back(target);
        b.sendOut.push_back(plays[s] ? static_cast<uint32_t>(to[from].size()) : 0);
        if (plays[s]) to[from].push_back(&buses[target]->group);
        else tell("bus " + b.name + ": " + (from == 0 ? std::string("master can't send") : "the send to " + buses[target]->name + " leads back to it") + " - left out");
    }
    // All that changes goes away before anything new comes: no loop is there in between
    std::vector<uint32_t> changed, each; // each: in the order of the file, which is the order miniaudio adds them up in
    for (const uint32_t i : order)
        if (i > 0) each.push_back(i);
    for (uint32_t i = 1; i < buses.size(); ++i)
        if (std::find(order.begin(), order.end(), i) == order.end()) each.push_back(i);
    for (const uint32_t i : each) {
        Bus& b = *buses[i];
        if (b.to == to[i]) continue;
        changed.push_back(i);
        ma_node_detach_output_bus(&b.fx, 0);
        if (b.tap) gate.stop(*b.tap);
        b.tap.reset();
    }
    for (const uint32_t i : changed) {
        Bus& b = *buses[i];
        b.to = std::move(to[i]);
        if (b.to.size() == 1) {
            ma_node_attach_output_bus(&b.fx, 0, b.to[0], 0);
            continue;
        }
        b.tap = std::make_unique<Tap>();
        if (openTap(*b.tap, engine, b.to)) continue;
        b.tap.reset();
        b.to.resize(1);
        std::fill(b.sendOut.begin(), b.sendOut.end(), 0u);
        ma_node_attach_output_bus(&b.fx, 0, b.to[0], 0);
    }
    for (const auto& b : buses) {
        b->sendAmount.clear();
        for (size_t s = 0; s < b->sendOut.size(); ++s) b->sendAmount.push_back(std::clamp(b->def.sends[s].amount, 0.0f, kMaxSend));
    }
    findWays(); // writes them
    for (const uint32_t i : changed)
        if (Bus& b = *buses[i]; b.tap) {
            ma_node_attach_output_bus(&b.fx, 0, &b.tap->base, 0);
            gate.start(*b.tap);
        }
}

void Mixer::Impl::writeSends(Bus& b) {
    if (!b.tap) return;
    const bool all = !soloing() || b.under || b.behind; // otherwise only what goes to a soloed bus
    b.tap->want[0].store(all || buses[b.parent]->leads ? 1.0f : 0.0f, std::memory_order_relaxed);
    for (size_t s = 0; s < b.sendOut.size() && s < b.sendAmount.size(); ++s)
        if (b.sendOut[s]) b.tap->want[b.sendOut[s]].store(all || buses[b.sendTo[s]]->leads ? b.sendAmount[s] : 0.0f, std::memory_order_relaxed);
}

void Mixer::Impl::updateMix(double dt) {
    const float fdt = static_cast<float>(dt);
    for (SnapshotState& s : snapshots) {
        if (s.driven) continue; // drive() has it
        const float step = s.def.fade > 0.0f ? fdt / s.def.fade : 1.0f;
        s.weight = std::clamp(s.weight + (s.on ? step : -step), 0.0f, 1.0f);
        s.amount += std::clamp(s.intensity - s.amount, -step, step);
    }
    // What snapshots of a higher priority leave of one on this bus, for the volume and for the low-pass: one that says nothing about it covers nothing.
    // An output preset covers nothing and isn't covered: it is for the ears, not the game
    const auto uncovered = [&](const SnapshotState& s, const std::string& name, bool volumes) {
        float left = 1.0f;
        for (const SnapshotState& o : snapshots)
            if (!s.def.output && !o.def.output && o.def.priority > s.def.priority && o.strength() > 0.0f &&
                std::any_of(o.def.buses.begin(), o.def.buses.end(), [&](const SnapshotBus& sb) { return sb.bus == name && (volumes ? sb.volume != 1.0f : sb.lowpass > 0.0f); }))
                left *= 1.0f - o.strength();
        return left;
    };
    drive(fdt);
    writeSets();
    // What sounds this frame (a voice or a track marks its bus and the parents)
    for (auto& b : buses) b->busy = false;
    const auto mark = [&](uint32_t index) {
        for (uint32_t p = index;; p = buses[p]->parent) {
            buses[p]->busy = true;
            if (p == 0) break;
        }
    };
    const uint64_t frame = engineFrame();
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        const Voice& v = voices[i];
        if (v.used && v.real && !v.paused && v.audibility >= kInaudible && v.startAt <= frame && v.heard > 0.0f) mark(events[v.event].bus);
    }
    for (const auto& t : tracks)
        if (t->start <= frame && frame < t->end && t->heard > 0.0f) mark(bus(t->bus));
    // Reverb eases toward its target
    reverbElapsed += fdt;
    const float k = reverbSeconds > 0.0f ? std::min(reverbElapsed / reverbSeconds, 1.0f) : 1.0f;
    reverbNow = {lerpf(reverbFrom.roomSize, reverbTarget.roomSize, k), lerpf(reverbFrom.damping, reverbTarget.damping, k),
                 lerpf(reverbFrom.wet, reverbTarget.wet, k), lerpf(reverbFrom.width, reverbTarget.width, k)};
    for (auto& bp : buses) {
        Bus& b = *bp;
        float volume = 1.0f, lowpass = 0.0f;
        for (const SnapshotState& s : snapshots) {
            if (s.strength() <= 0.0f) continue;
            for (const SnapshotBus& sb : s.def.buses) {
                if (sb.bus != b.name) continue;
                volume *= lerpf(1.0f, std::max(sb.volume, 0.0f), s.strength() * uncovered(s, b.name, true));
                if (sb.lowpass > 0.0f) {
                    const float weight = s.strength() * uncovered(s, b.name, false);
                    const float c = kOpenCutoff * std::pow(std::min(sb.lowpass, kOpenCutoff) / kOpenCutoff, weight);
                    lowpass = lowpass > 0.0f ? std::min(lowpass, c) : c;
                }
            }
        }
        b.snapshot = volume;
        if (b.drivenLowpass > 0.0f) lowpass = lowpass > 0.0f ? std::min(lowpass, b.drivenLowpass) : b.drivenLowpass;
        b.lowpass = lowpass >= kOpenCutoff * 0.99f ? 0.0f : lowpass;
        b.fx.cutoff.store(b.lowpass, std::memory_order_relaxed);
        bool ducked = false;
        if (!b.duckBy.empty())
            for (const auto& o : buses)
                if (o->name == b.duckBy) ducked = o->busy;
        const float depth = 1.0f - b.duckVolume;
        if (ducked) b.duck = b.duckAttack > 0.0f ? std::max(b.duckVolume, b.duck - depth * fdt / b.duckAttack) : b.duckVolume;
        else b.duck = b.duckRelease > 0.0f ? std::min(1.0f, b.duck + depth * fdt / b.duckRelease) : 1.0f;
        applyBusVolume(b);
        if (b.reverb) {
            b.fx.wet.store(std::clamp(reverbNow.wet, 0.0f, 1.0f), std::memory_order_relaxed);
            b.fx.room.store(std::clamp(reverbNow.roomSize, 0.0f, 1.0f), std::memory_order_relaxed);
            b.fx.damp.store(std::clamp(reverbNow.damping, 0.0f, 1.0f), std::memory_order_relaxed);
            b.fx.width.store(std::clamp(reverbNow.width, 0.0f, 1.0f), std::memory_order_relaxed);
        }
    }
}

} // namespace mkaudio
