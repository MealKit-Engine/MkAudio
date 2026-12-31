// What events do beside sounding (ActionDef, "do" lines). A sound only notes what is to be done; it is done in update(), so that no voice starts or
// ends while the mixer goes through them.
#include "MixerImpl.h"
#include "mkaudio/Check.h"

#include <algorithm>

namespace mkaudio {
namespace {

constexpr size_t kMaxWaiting = 256; // more: events that start each other

} // namespace

void Mixer::Impl::queueActions(const Voice& v, ActionWhen when) {
    const EventDef& d = events[v.event].def;
    const Handle source = handleOf(static_cast<uint32_t>(&v - voices.get()));
    // Seconds are counted from where the sound begins, after its delay
    double delay = 0.0;
    if (when == ActionWhen::Start && v.startAt > engineFrame())
        delay = static_cast<double>(v.startAt - engineFrame()) / static_cast<double>(ma_engine_get_sample_rate(&engine));
    for (const ActionDef& a : d.actions) {
        if (a.when != when) continue;
        if (waiting.size() >= kMaxWaiting) {
            tell("too many actions wait: do the events " + d.name + " starts start each other?");
            return;
        }
        waiting.push_back({a, time + delay + static_cast<double>(a.after), source, v.position, v.spatial, v.params});
    }
}

void Mixer::Impl::queueNested(Voice& v) {
    if (!v.live || v.live->nested.empty()) return;
    const Handle source = handleOf(static_cast<uint32_t>(&v - voices.get()));
    const double delay = v.startAt > engineFrame() ? static_cast<double>(v.startAt - engineFrame()) / static_cast<double>(ma_engine_get_sample_rate(&engine)) : 0.0;
    for (const Instance::Nested& n : v.live->nested) {
        if (v.depth >= kMaxNesting || waiting.size() >= kMaxWaiting) {
            tell("events inside events go too deep or are too many: does " + events[v.event].def.name + " contain itself?");
            break;
        }
        ActionDef a;
        a.kind = ActionKind::Play;
        a.target = n.name;
        a.with = true;
        waiting.push_back({a, time + delay + n.at, source, v.position, v.spatial, v.params, true, n.volume, n.pitch});
        v.live->nests = true;
    }
    v.live->nested.clear();
}

bool Mixer::Impl::holds(const Voice& v) const {
    const auto index = static_cast<uint32_t>(&v - voices.get());
    const auto mine = [&](Handle h) { return h.valid() && h.index == index && h.generation == v.generation; };
    if (std::any_of(waiting.begin(), waiting.end(), [&](const DueAction& d) { return d.nested && mine(d.source); })) return true;
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (voices[i].used && voices[i].depth > 0 && mine(voices[i].leader)) return true;
    return false;
}

void Mixer::Impl::dropActions(Handle source) {
    std::erase_if(waiting, [&](const DueAction& d) { return d.action.when == ActionWhen::Start && d.source.index == source.index && d.source.generation == source.generation; });
}

void Mixer::Impl::runActions(Mixer& mixer) {
    if (waiting.empty()) return;
    std::vector<DueAction> due;
    std::erase_if(waiting, [&](DueAction& d) {
        if (d.due > time) return false;
        due.push_back(std::move(d));
        return true;
    });
    for (const DueAction& d : due) {
        const ActionDef& a = d.action;
        switch (a.kind) {
        case ActionKind::Play: {
            if (a.with && !voiceOf(d.source)) break; // there is nothing to stay with
            std::vector<Param> params;
            for (const GivenParam& p : d.params) params.push_back({p.name.c_str(), p.value, p.state.empty() ? nullptr : p.state.c_str()});
            const Handle h = request(a.target, d.spatial, d.position, params.data(), params.size());
            if (Voice* v = a.with ? voiceOf(h) : nullptr) {
                v->leader = d.source;
                if (const Voice* outer = voiceOf(d.source); outer && d.nested) {
                    v->depth = static_cast<uint8_t>(outer->depth + 1);
                    v->outerVolume = d.volume;
                    v->outerPitch = d.pitch;
                }
            }
            break;
        }
        case ActionKind::Stop: // the sound that says so goes on: "stop" of its own name is for the others
            for (uint32_t i = 0; i < kVoiceSlots; ++i) {
                const Voice& v = voices[i];
                const Handle h = handleOf(i);
                if (v.used && v.eventName == a.target && !(i == d.source.index && v.generation == d.source.generation)) stop(h, a.fade);
            }
            break;
        case ActionKind::Snapshot: mixer.setSnapshot(a.target, a.value == "on"); break;
        case ActionKind::Set: {
            float number = 0.0f;
            if (parseFinite(a.value, number)) mixer.setGlobalParam(a.target, number);
            else mixer.setGlobalParam(a.target, std::string_view(a.value));
            break;
        }
        case ActionKind::Music:
            if (a.target == "none") mixer.stopMusic(a.fade > 0.0f ? a.fade : 1.0f);
            else mixer.playMusic(a.target);
            break;
        }
    }
}

void Mixer::Impl::followLeaders() {
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (!v.used || !v.leader.valid()) continue;
        const Voice* const leader = voiceOf(v.leader);
        if (!leader || leader->fading) {
            v.leader = {};
            stop(handleOf(i), 0.0f);
            continue;
        }
        v.position = leader->position;
        if (v.paused != leader->paused && !v.pending) pause(v, leader->paused);
    }
}

} // namespace mkaudio
