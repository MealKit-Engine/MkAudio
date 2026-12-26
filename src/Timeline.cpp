// Sounds of events with a timeline: tracks, start and end parts, loops of the whole. Which clips and groups play is in MixerParts.cpp.
// Times are engine frames. A clip is opened shortly before its time and miniaudio starts it at that very frame, so nothing depends on when updates come
#include "MixerImpl.h"
#include "mkaudio/Events.h"

namespace mkaudio {
namespace {

constexpr double kCutFade = 0.005; // seconds: a looping clip that is cut in its middle

double wrapped(const Timeline& t, double seconds) {
    const double span = t.length - t.loopStart;
    return seconds < t.length || span <= 0.0 ? seconds : t.loopStart + std::fmod(seconds - t.loopStart, span);
}

int64_t moved(int64_t frame, int64_t by) { return frame == kForever ? kForever : frame + by; }

} // namespace

double headSeconds(const Timeline& t, bool loop, int64_t frame) {
    const double seconds = static_cast<double>(std::max<int64_t>(frame - t.origin, 0)) / t.rate;
    return loop ? wrapped(t, seconds) : std::min(seconds, t.length);
}

// Sounds that begin together must be in the same chunk of the audio thread, which mixes while they are being opened
int64_t Mixer::Impl::margin() {
    const ma_device* device = ma_engine_get_device(&engine);
    if (!device || device->playback.internalSampleRate == 0) return 0;
    return 2ll * device->playback.internalPeriodSizeInFrames * ma_engine_get_sample_rate(&engine) / device->playback.internalSampleRate;
}

double Mixer::Impl::timelineSeconds(EventInfo& e) {
    if (e.length < 0.0) {
        const double rate = ma_engine_get_sample_rate(&engine);
        e.length = lengthOf(e.def, [&](const ClipRef& c) {
            const auto it = clipOf.find(c.file);
            return c.file.empty() || it == clipOf.end() ? 0.0 : static_cast<double>(clipFrames(it->second)) / rate;
        });
    }
    return e.length;
}

double Mixer::Impl::playedOf(const EventInfo& e, const Instance::Pick& p) {
    if (const SynthDef* const synth = e.program->holders[p.holder].children[p.child].synth) return p.loop && synthEndless(synth->kind) ? 0.0 : synthSeconds(*synth);
    const ClipCut cut = cutOf(e.def, *e.program, p);
    const double whole = static_cast<double>(clipFrames(e.program->holders[p.holder].children[p.child].clip)) / ma_engine_get_sample_rate(&engine);
    return std::max((cut.to > 0.0 ? std::min(cut.to, whole) : whole) - cut.from, 0.0);
}

void Mixer::Impl::pickRound(Voice& v, int64_t round, bool keep) {
    EventInfo& e = events[v.event];
    const Program& program = *e.program;
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    if (round == 0) {
        t.rate = ma_engine_get_sample_rate(&engine);
        t.length = timelineSeconds(e);
        t.loopStart = e.def.loopStart > 0.0f && static_cast<double>(e.def.loopStart) < t.length ? static_cast<double>(e.def.loopStart) : 0.0;
    }
    const size_t before = live.picks.size();
    Path path;
    path.round = round;
    if (round == 0) {
        path.part = Part::Start;
        choose(v, program.starts, path);
        t.bodyLater = live.picks.size() > before && !keep && v.from <= 0.0;
        for (size_t i = before; i < live.picks.size(); ++i) live.picks[i].length = playedOf(e, live.picks[i]);
        t.picked = 0;
        if (!t.bodyLater) pickBody(v, 0, keep);
        return;
    }
    pickBody(v, round, false);
}

void Mixer::Impl::pickBody(Voice& v, int64_t round, bool keep) {
    EventInfo& e = events[v.event];
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    const size_t before = live.picks.size();
    Path path;
    path.round = round;
    path.from = round > 0 ? t.loopStart : 0.0;
    path.until = static_cast<double>(e.def.length);
    path.keep = keep;
    choose(v, 0, path);
    path.keep = false;
    choose(v, e.program->tracks, path);
    for (size_t i = before; i < live.picks.size(); ++i) {
        Instance::Pick& p = live.picks[i];
        p.length = playedOf(e, p);
    }
    t.picked = round;
    if (round == 0) t.bodyLater = false;
}

void Mixer::Impl::placePick(const Timeline& t, Instance::Pick& p) const {
    const int64_t from = p.part == Part::Start ? t.begin : p.part == Part::End ? t.endAt : t.origin + (p.round - t.round) * t.span();
    p.start = from + t.frame(p.at);
    p.counted = p.start;
}

void Mixer::Impl::setCuts(const Voice& v) {
    const EventInfo& e = events[v.event];
    const Timeline& t = *v.live->timeline;
    for (Instance::Pick& p : v.live->picks) {
        if (p.part != Part::Body || p.done) continue;
        const bool cut = p.loop && (e.program->rounds || e.def.length > 0.0f); // others play to their own end
        p.end = cut ? t.origin + (p.round - t.round) * t.span() + t.frame(t.length) : kForever;
    }
}

// Where everything begins, from the first update on
void Mixer::Impl::placeTimeline(Voice& v) {
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    const auto now = static_cast<int64_t>(engineFrame());
    t.placed = true;
    if (t.bodyLater && v.from > 0.0) pickBody(v, 0, false); // seek() came before the first update
    t.begin = std::max(static_cast<int64_t>(v.startAt), now);
    if (t.begin == now) {
        const auto first = std::count_if(live.picks.begin(), live.picks.end(), [](const Instance::Pick& p) { return p.at < 0.01; });
        if (first + (t.bodyLater ? 1 : 0) > 1 && margin() > 0) v.startAt = static_cast<uint64_t>(t.begin += margin());
    }
    t.origin = t.begin;
    if (v.from > 0.0) { // from a point of the body
        const double at = loops(v) ? wrapped(t, v.from) : v.from;
        t.origin -= t.frame(at);
        for (Instance::Pick& p : live.picks) p.done = p.part == Part::Start; // kept for a seek to 0
    }
    const float pitch = pitchOf(v, events[v.event].def);
    for (Instance::Pick& p : live.picks) {
        p.speed = static_cast<double>(std::max(pitch * p.pitch, 0.01f));
        if (p.part != Part::Start || p.done) continue;
        placePick(t, p);
        t.origin = std::max(t.origin, p.start + t.frame(p.length / p.speed));
    }
    for (Instance::Pick& p : live.picks)
        if (p.part == Part::Body) placePick(t, p);
    setCuts(v);
}

void Mixer::Impl::count(Voice& v, int64_t frame) {
    for (Instance::Pick& p : v.live->picks) {
        if (!v.live->timeline->placed || p.done || frame <= p.counted) continue;
        p.cursor += static_cast<double>(std::max<int64_t>(std::min(frame, p.end) - p.counted, 0)) / v.live->timeline->rate * p.speed;
        p.counted = frame;
    }
}

void Mixer::Impl::runTimeline(Voice& v) {
    const EventInfo& e = events[v.event];
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    const auto now = static_cast<int64_t>(engineFrame());
    if (!t.placed) {
        placeTimeline(v);
        count(v, now); // from a point of it
    }
    const auto turn = [&] { // to the speeds of this update
        const float pitch = pitchOf(v, e.def);
        for (Instance::Pick& p : live.picks) p.speed = static_cast<double>(std::max(pitch * p.pitch, 0.01f));
    };
    turn();

    // What is over
    for (size_t i = 0; i < live.mixed; ++i) {
        Instance::Pick& p = live.picks[live.parts[i]->pick];
        p.done = p.done || (!p.loop && playedOut(live.parts[i]->layer));
    }
    for (Instance::Pick& p : live.picks) p.done = p.done || (p.end != kForever && now > p.end + (p.open ? behind(v) : 0)) || (!p.open && !p.loop && now > p.start && p.cursor >= p.length);
    if (t.ending && time >= v.fadeEnd + static_cast<double>(behind(v)) / t.rate)
        for (Instance::Pick& p : live.picks) p.done = p.done || p.part != Part::End;

    // The body comes right after the start part, wherever its pitch puts that end
    if (now < t.origin && !t.ending) {
        int64_t origin = t.begin;
        bool starts = false;
        for (const Instance::Pick& p : live.picks) {
            if (p.part != Part::Start) continue;
            starts = true;
            if (!p.done) origin = std::max(origin, p.counted + t.frame((p.length - p.cursor) / p.speed));
        }
        origin = std::max(origin, now);
        if (starts && std::abs(origin - t.origin) > 1) { // otherwise only rounding
            t.origin = origin;
            for (Instance::Pick& p : live.picks)
                if (p.part == Part::Body && p.start > now) placePick(t, p);
            setCuts(v);
            for (size_t i = 0; i < live.mixed; ++i) schedule(v, *live.parts[i]);
        }
    }

    const auto place = [&](size_t first) { // the new picks
        for (size_t i = first; i < live.picks.size(); ++i) placePick(t, live.picks[i]);
        setCuts(v);
        weigh(v);
        turn();
        count(v, now);
    };
    if (t.bodyLater && t.origin <= now + t.frame(kOpenAhead)) {
        const size_t first = live.picks.size();
        pickBody(v, 0, false);
        place(first);
    }

    // A sound that fades out goes on coming round until it is silent
    const bool coming = e.program->rounds && !t.noBody && !(v.fading && time >= v.fadeEnd);
    if (coming && !t.bodyLater) {
        while (now >= t.origin + t.frame(t.length)) {
            const int64_t passed = std::max<int64_t>((now - t.origin - t.frame(t.length)) / t.span(), 1);
            t.origin += passed * t.span();
            t.round += passed;
        }
        if (t.picked < t.round - 1) t.picked = t.round - 1; // nobody heard those
        const size_t before = live.picks.size();
        const int64_t until = now + t.frame(v.fading ? std::min(kOpenAhead, v.fadeEnd - time) : kOpenAhead);
        while (t.origin + (t.picked + 1 - t.round) * t.span() + t.frame(t.loopStart) <= until) pickRound(v, t.picked + 1);
        if (live.picks.size() > before) place(before);
    }
    dropDone(v);

    const bool idle = std::all_of(live.picks.begin(), live.picks.end(), [](const Instance::Pick& p) { return p.done; });
    const int64_t end = t.ending ? now : t.origin + (e.def.length > 0.0f ? t.frame(t.length) : 0);
    t.over = idle && !t.bodyLater && now >= end && (!coming || (t.failed && !t.heard));
}

// Closes what has played. Picks stay for a seek until their round is over
void Mixer::Impl::dropDone(Voice& v) {
    Instance& live = *v.live;
    const Timeline& t = *live.timeline;
    for (size_t i = 0; i < live.mixed;) {
        PartVoice& part = *live.parts[i];
        if (!live.picks[part.pick].done) {
            ++i;
            continue;
        }
        live.picks[part.pick].open = false;
        closeLayer(part.layer);
        closeSlice(part.slice);
        std::swap(live.parts[i], live.parts[--live.mixed]);
    }
    std::vector<uint32_t> to(live.picks.size());
    uint32_t n = 0;
    for (size_t i = 0; i < live.picks.size(); ++i) {
        const Instance::Pick& p = live.picks[i];
        to[i] = n;
        if (p.done && (t.ending || p.round < t.round)) continue;
        if (n != i) live.picks[n] = p;
        ++n;
    }
    live.picks.resize(n);
    for (size_t i = 0; i < live.mixed; ++i) live.parts[i]->pick = to[live.parts[i]->pick];
}

void Mixer::Impl::openDue(Voice& v) {
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    const auto now = static_cast<int64_t>(engineFrame());
    const size_t before = live.mixed;
    for (uint32_t i = 0; i < live.picks.size() && live.mixed < kMaxParts; ++i) {
        Instance::Pick& p = live.picks[i];
        if (p.open || p.done || p.start > now + t.frame(kOpenAhead)) continue;
        if (live.parts.size() == live.mixed) live.parts.push_back(std::make_unique<PartVoice>());
        PartVoice& part = *live.parts[live.mixed];
        part.pick = i;
        part.cutFades = false;
        if (openPart(v, part)) {
            p.open = t.heard = true;
            ++live.mixed;
        } else {
            p.done = t.failed = true;
        }
    }
    if (live.mixed > before) apply(v);
    for (size_t i = before; i < live.mixed; ++i) {
        schedule(v, *live.parts[i]);
        ma_sound_start(&live.parts[i]->layer.sound);
    }
    fadeCuts(v);
}

// miniaudio has one fader per sound. Its times count from the chunk a sound begins in, not from its start, so before the start only a fade that begins
// at once is right
void Mixer::Impl::schedule(Voice& v, PartVoice& part) {
    const Instance::Pick& p = v.live->picks[part.pick];
    const Timeline& t = *v.live->timeline;
    ma_sound* sound = &part.layer.sound;
    const auto now = static_cast<int64_t>(engineFrame());
    if (p.start > now) ma_sound_set_start_time_in_pcm_frames(sound, static_cast<ma_uint64>(p.start));
    if (std::exchange(part.cutFades, false)) ma_sound_set_fade_in_pcm_frames(sound, 1.0f, 1.0f, 1); // takes the old one away
    const int64_t fade = static_cast<int64_t>(frames(events[v.event].def.fadeIn)), into = std::max(p.start, now) - t.begin;
    if (p.part != Part::End && into < fade)
        ma_sound_set_fade_in_pcm_frames(sound, static_cast<float>(into) / static_cast<float>(fade), 1.0f, static_cast<ma_uint64>(fade - into));
    // A loop that comes out whole meets the next round without a gap (Slice::joins: a frame later). Another one is cut in the middle of its wave
    const int64_t lasts = p.end == kForever ? 0 : events[v.event].program->rounds && p.at <= t.loopStart ? t.span() : p.end - p.start;
    const LoopRegion& loop = part.slice.loop;
    const double turn = loop.to < part.slice.length ? static_cast<double>(loop.to) / t.rate : p.length;
    const double turns = turn > 0.0 ? static_cast<double>(lasts) / t.rate * p.speed / turn : 0.0;
    part.whole = turn > 0.0 && loop.from == 0 && std::fabs(turns - std::round(turns)) * turn * t.rate <= 1.0;
    ma_sound_set_stop_time_in_pcm_frames(sound, p.end == kForever ? UINT64_MAX : static_cast<ma_uint64>(part.whole ? p.end + 1 : p.end));
}

// Loops that are cut soon fade out over their last few ms
void Mixer::Impl::fadeCuts(Voice& v) {
    if (v.earsAt > 0) return; // it is silent, or soon
    const Timeline& t = *v.live->timeline;
    const auto now = static_cast<int64_t>(engineFrame()), fade = t.frame(kCutFade);
    for (size_t i = 0; i < v.live->mixed; ++i) {
        PartVoice& part = *v.live->parts[i];
        const Instance::Pick& p = v.live->picks[part.pick];
        if (part.cutFades || part.whole || p.end == kForever || p.start > now || p.end <= now || p.end > now + t.frame(kOpenAhead)) continue;
        if (p.end - fade < t.begin + static_cast<int64_t>(frames(events[v.event].def.fadeIn))) continue; // it still fades in
        part.cutFades = true;
        ma_sound_set_stop_time_with_fade_in_pcm_frames(&part.layer.sound, static_cast<ma_uint64>(p.end), static_cast<ma_uint64>(std::min(fade, p.end - now)));
    }
}

void Mixer::Impl::seekTimeline(Voice& v, double seconds) {
    const EventInfo& e = events[v.event];
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    if (t.ending || !t.placed) return; // Voice::from has it for the first update
    const bool real = v.real;
    unrealize(v);
    v.real = real; // openDue does the rest
    const bool first = seconds <= 0.0;
    const double at = first ? 0.0 : loops(v) ? wrapped(t, seconds) : std::min(seconds, t.length);
    // The clips of the round that plays, once more. What they don't have is picked anew
    const bool again = t.round > 0 && at < t.loopStart;
    if (again) t.round = t.picked = 0;
    if (again || (first && t.round > 0)) {
        live.picks.clear();
        pickRound(v, 0);
        weigh(v);
        t.round = 0;
    } else {
        if (t.bodyLater && !first) pickBody(v, 0, false);
        std::erase_if(live.picks, [&](const Instance::Pick& p) { return p.part == Part::Body ? p.round != t.round : false; });
        t.picked = t.round;
    }
    const auto now = std::max(static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame()), static_cast<int64_t>(v.startAt));
    t.begin = first ? now : now - t.frame(at);
    t.origin = t.begin;
    t.over = false;
    const float pitch = pitchOf(v, e.def);
    for (Instance::Pick& p : live.picks) {
        p.cursor = p.into;
        p.again = p.into > 0.0;
        p.done = p.part == Part::Start && !first;
        p.speed = static_cast<double>(std::max(pitch * p.pitch, 0.01f));
        if (p.part != Part::Start || !first) continue;
        placePick(t, p);
        t.origin = std::max(t.origin, p.start + t.frame(p.length / p.speed));
    }
    for (Instance::Pick& p : live.picks)
        if (p.part == Part::Body) placePick(t, p);
    setCuts(v);
}

void Mixer::Impl::resumeTimeline(Voice& v, int64_t frames) {
    Timeline& t = *v.live->timeline;
    t.begin += frames;
    t.origin += frames;
    t.endAt += frames;
    for (Instance::Pick& p : v.live->picks) {
        p.start += frames;
        p.counted += frames;
        p.end = moved(p.end, frames);
    }
    for (size_t i = 0; i < v.live->mixed; ++i) schedule(v, *v.live->parts[i]);
}

bool Mixer::Impl::endTimeline(Voice& v) {
    const EventInfo& e = events[v.event];
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    const auto now = static_cast<int64_t>(engineFrame());
    if (!t.placed || v.fading) return false;
    if (now < t.origin || !e.program->rounds) { // what hasn't begun never does. Only a loop goes on coming round while it fades
        t.noBody = true;
        t.unborn = now < t.origin;
        t.bodyLater = false;
        for (Instance::Pick& p : live.picks) p.done = p.done || p.start > now;
    }
    const double at = timelineHead(v).seconds;
    const size_t before = live.picks.size();
    Path path;
    path.part = Part::End;
    path.round = t.round;
    if (!e.program->holders[e.program->ends].children.empty()) choose(v, e.program->ends, path);
    t.ending = live.picks.size() > before;
    if (t.ending) {
        t.stoppedAt = at;
        t.endAt = now + (live.picks.size() > before + 1 ? margin() : 0);
        weigh(v);
        const float pitch = pitchOf(v, e.def);
        for (size_t i = before; i < live.picks.size(); ++i) {
            Instance::Pick& p = live.picks[i];
            p.length = playedOf(e, p);
            p.speed = static_cast<double>(std::max(pitch * p.pitch, 0.01f));
            placePick(t, p);
        }
    }
    dropDone(v);
    return t.ending;
}

void Mixer::Impl::keepTimeline(Voice& v) {
    EventInfo& e = events[v.event];
    Instance& live = *v.live;
    Timeline& t = *live.timeline;
    const auto now = static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame());
    t.length = timelineSeconds(e);
    t.loopStart = e.def.loopStart > 0.0f && static_cast<double>(e.def.loopStart) < t.length ? static_cast<double>(e.def.loopStart) : 0.0;
    for (Instance::Pick& p : live.picks) {
        p.at = 0.0; // as choose() adds it up
        const Program::Holder& h = e.program->holders[p.holder];
        if (const uint32_t own = h.children[p.child].holder) p.at = e.program->holders[own].at;
        for (uint32_t at = p.holder; at != 0; at = e.program->holders[at].parent) p.at += e.program->holders[at].at;
        p.length = playedOf(e, p);
        if (p.round > 0 && p.loop) p.at = std::max(p.at, t.loopStart);
        if (!e.program->rounds && p.round > t.round) p.done = true;
        if (t.placed && !p.done && p.start > now) placePick(t, p);
    }
    if (t.placed) setCuts(v);
}

Playhead Mixer::Impl::timelineHead(const Voice& v) const {
    const Timeline& t = *v.live->timeline;
    const auto now = static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame());
    Playhead p;
    p.valid = p.timeline = true;
    p.clip = together(events[v.event].def.container) ? 0 : v.clip;
    p.paused = v.paused;
    p.waiting = static_cast<int64_t>(v.startAt) > now;
    p.length = t.length;
    if (t.ending) {
        p.seconds = t.stoppedAt;
        p.part = Part::End;
        return p;
    }
    if (!t.placed) {
        p.seconds = v.from;
        return p;
    }
    if (now < t.origin && std::any_of(v.live->picks.begin(), v.live->picks.end(), [](const Instance::Pick& pick) { return pick.part == Part::Start && !pick.done; }))
        p.part = Part::Start;
    p.seconds = headSeconds(t, loops(v), now);
    return p;
}

} // namespace mkaudio
