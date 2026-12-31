// Listeners: noticing what starts, ends and is passed, and telling it at the end of update().
// Everything is worked out on the main thread from engine frames. A stretch of time is [from, to), so nothing is told twice or left out
#include "MixerImpl.h"

#include <iterator>

namespace mkaudio {
namespace {

std::atomic<uint64_t> g_queued{0};

// What comes first at the same frame, by NoticeKind. A new kind gets its place here, wherever it is in the enum
constexpr uint8_t kOrder[] = {
    0, // MusicEnded
    1, // MusicStarted
    3, // MusicBar
    4, // MusicBeat
    5, // MusicMarker
    6, // Started
    7, // Marker
    8, // Ended
    2, // MusicSection
};
static_assert(std::size(kOrder) == static_cast<size_t>(NoticeKind::MusicSection) + 1);

constexpr double kLoose = 0.02, kAstray = 0.1; // seconds a MarkClock may be off before it is pulled to where the sound is, or put there

// What plays from 0 on and goes back from `to` to `from` again and again. Positions count on past `to`
struct Lap {
    double from = 0.0, to = 0.0;
    bool loop = false;
    double span() const { return to - from; }
    bool turns() const { return loop && to > from; }
    double wrapped(double at) const { return turns() && at >= to ? from + std::fmod(at - from, span()) : at; }
};

// Every time `mark` is passed in [begin, end)
template <class Each>
void passes(const Lap& lap, double mark, double begin, double end, Each&& each) {
    if (mark < 0.0 || mark >= lap.to) return;
    if (!lap.turns() || mark < lap.from) { // once
        if (mark >= begin && mark < end) each(mark);
        return;
    }
    double round = begin > mark ? std::floor((begin - mark) / lap.span()) : 0.0;
    while (mark + round * lap.span() < begin) round += 1.0;
    for (double at = mark + round * lap.span(); at < end; at = mark + round * lap.span()) {
        each(at);
        round += 1.0;
    }
}

} // namespace

uint64_t noticesQueued() { return g_queued.load(std::memory_order_relaxed); }

// ---------------------------------------------------------------- Listeners
void Mixer::Impl::notify(Notice notice) {
    if (!wants(notice.kind)) return;
    g_queued.fetch_add(1, std::memory_order_relaxed);
    noticed.push_back({std::move(notice), noticeCount++});
}

// The kinds anybody listens to
void Mixer::Impl::hear() {
    const uint32_t was = noticeMask;
    noticeMask = 0;
    for (const auto& e : ears)
        if (!e->gone) noticeMask |= e->kinds | (e->one ? noticeBit(NoticeKind::Ended) : 0u); // that is when it goes
    const uint32_t added = noticeMask & ~was;
    if (!ready || added == 0) return;
    // What began before anybody listened is no news
    const uint64_t frame = engineFrame();
    for (uint32_t i = 0; (added & kVoiceNotices) != 0 && i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (!v.used || v.pending || v.waiting || v.startAt > frame || (v.paused && !v.real)) continue;
        if ((was & kVoiceNotices) == 0) v.begun = true;
        if ((added & noticeBit(NoticeKind::Marker)) != 0) v.marks = {MarkClock::State::Lost};
    }
    if ((was & kMusicNotices) != 0 || (added & kMusicNotices) == 0) return;
    for (auto& t : tracks) {
        t->told = t->told || t->start <= frame;
        t->over = t->over || std::min(t->until, trackEnd(*t)) <= frame;
        t->noticed = frame;
    }
    for (MusicList& l : lists) {
        l.told = l.told || l.start <= frame;
        l.over = l.over || l.until <= frame;
    }
}

uint32_t Mixer::Impl::listen(Ear ear) {
    if ((ear.kinds & (kMusicNotices | kVoiceNotices)) == 0 || !ear.hears) return 0;
    ear.id = nextEar++;
    ear.since = noticeCount;
    const uint32_t id = ear.id;
    ears.push_back(std::make_unique<Ear>(std::move(ear))); // each stays where it is: one may be running right now
    hear();
    return id;
}

void Mixer::Impl::dropEars() {
    std::vector<std::unique_ptr<Ear>> gone;
    if (!telling) {
        const auto first = std::stable_partition(ears.begin(), ears.end(), [](const auto& e) { return !e->gone; });
        std::move(first, ears.end(), std::back_inserter(gone));
        ears.erase(first, ears.end());
    }
    hear();
    // `gone` goes last and with it what the listeners held. That may call unlisten, and finds everything in order
}

void Mixer::Impl::tellListeners() {
    if (noticed.empty()) return;
    std::sort(noticed.begin(), noticed.end(), [](const Noticed& a, const Noticed& b) {
        if (a.notice.frame != b.notice.frame) return a.notice.frame < b.notice.frame;
        const uint8_t first = kOrder[static_cast<size_t>(a.notice.kind)], second = kOrder[static_cast<size_t>(b.notice.kind)];
        return first != second ? first < second : a.number < b.number;
    });
    std::vector<Noticed> now;
    now.swap(noticed); // what the listeners cause waits for the next update
    const uint64_t frame = engineFrame();
    const double rate = ma_engine_get_sample_rate(&engine);
    telling = true;
    for (Noticed& w : now) {
        Notice& n = w.notice;
        n.late = frame > n.frame ? static_cast<double>(frame - n.frame) / rate : 0.0;
        const bool ofMusic = (noticeBit(n.kind) & kMusicNotices) != 0;
        for (size_t i = 0; i < ears.size(); ++i) { // a listener may add others. Their `since` is later
            Ear& e = *ears[i];
            if (e.gone || w.number < e.since) continue;
            if (e.one ? ofMusic || e.handle.index != n.handle.index || e.handle.generation != n.handle.generation : !e.name.empty() && e.name != n.name) continue;
            if ((e.kinds & noticeBit(n.kind)) != 0) e.hears(n);
            if (e.one && n.kind == NoticeKind::Ended) e.gone = true;
        }
    }
    telling = false;
    dropEars();
}

uint32_t Mixer::listen(uint32_t kinds, std::string_view name, Listener f) {
    Ear e;
    e.kinds = kinds;
    e.name = std::string(name);
    e.hears = std::move(f);
    return m->listen(std::move(e));
}

uint32_t Mixer::listen(Handle h, uint32_t kinds, Listener f) {
    if (!m->voiceOf(h)) return 0;
    Ear e;
    e.kinds = kinds;
    e.one = true;
    e.handle = h;
    e.hears = std::move(f);
    return m->listen(std::move(e));
}

void Mixer::unlisten(uint32_t id) {
    for (auto& e : m->ears) {
        if (e->id != id || e->gone) continue;
        e->gone = true;
        m->dropEars();
        return;
    }
}

void Mixer::unlistenAll() {
    for (auto& e : m->ears) e->gone = true;
    m->noticed.clear();
    m->dropEars();
}

// ---------------------------------------------------------------- Sounds
Notice Mixer::Impl::noticeOf(const Voice& v, NoticeKind kind, uint64_t frame) const {
    Notice n;
    n.kind = kind;
    n.handle = handleOf(static_cast<uint32_t>(&v - voices.get()));
    if (v.eventName != kAuditionEvent) n.name = v.eventName;
    n.frame = frame;
    return n;
}

void Mixer::Impl::endVoice(Voice& v, EndReason why, bool look) {
    if (look && !v.pending && why != EndReason::Dropped) { // !look: its definition is gone
        if (why != EndReason::Finished && !waiting.empty()) dropActions(handleOf(static_cast<uint32_t>(&v - voices.get())));
        if (!events[v.event].def.actions.empty()) queueActions(v, ActionWhen::End);
    }
    if ((noticeMask & kVoiceNotices) != 0) {
        const uint64_t now = engineFrame();
        if (look && why != EndReason::Dropped) watch(v, now); // what came before its end
        Notice n = noticeOf(v, NoticeKind::Ended, now);
        n.reason = v.begun || why == EndReason::Stopped ? why : EndReason::Dropped;
        notify(std::move(n));
    }
    release(v);
}

void Mixer::Impl::watchVoices() {
    if (!ready || (noticeMask & kVoiceNotices) == 0) return;
    const uint64_t now = engineFrame();
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (voices[i].used) watch(voices[i], now);
}

void Mixer::Impl::watch(Voice& v, uint64_t now) {
    if (v.pending) return;
    MarkClock& c = v.marks;
    if (v.paused || v.waiting) { // nothing is passed, and it goes on from here
        if (c.seen + 1 >= updates) c.seen = updates;
        return;
    }
    const EventInfo& e = events[v.event];
    if (!wants(NoticeKind::Marker) || e.def.markers.empty()) {
        begun(v, now);
        if (v.begun) c.state = MarkClock::State::Lost;
        return;
    }
    const bool recent = c.seen > 0 && c.seen + 1 >= updates; // lost since then, by a redefinition or another file: what came in between is told
    if (c.state == MarkClock::State::Runs && c.seen + 1 < updates) c.state = MarkClock::State::Lost;
    c.seen = updates;
    if (v.live && v.live->timeline) watchTimeline(v, now, recent);
    else watchClip(v, now, recent);
}

void Mixer::Impl::begun(Voice& v, uint64_t now) {
    if (v.begun || v.startAt > now) return;
    v.begun = true;
    if (wants(NoticeKind::Started)) notify(noticeOf(v, NoticeKind::Started, v.startAt > 0 ? v.startAt : now));
}

void Mixer::Impl::tellMarker(const Voice& v, const MarkerDef& marker, uint64_t frame) {
    Notice n = noticeOf(v, NoticeKind::Marker, frame);
    n.marker = marker.name;
    notify(std::move(n));
}

// By its clock: exact
void Mixer::Impl::watchTimeline(Voice& v, uint64_t now, bool recent) {
    begun(v, now);
    const Timeline& t = *v.live->timeline;
    MarkClock& c = v.marks;
    if (!t.placed) return;
    if (c.state == MarkClock::State::Lost && recent) c.state = MarkClock::State::Runs;
    if (c.state != MarkClock::State::Runs) c.frame = c.state == MarkClock::State::Fresh ? static_cast<uint64_t>(std::max<int64_t>(t.begin, 0)) : now;
    c.state = MarkClock::State::Runs;
    const uint64_t to = t.ending ? std::min(now, static_cast<uint64_t>(std::max<int64_t>(t.endAt, 0))) : now; // beside the end part nothing counts on
    if (to <= c.frame) return;
    const int64_t first = t.origin - t.round * t.span(); // where its first round began
    const double loopStart = static_cast<double>(t.frame(t.loopStart));
    const bool loop = loops(v);
    const Lap lap{loopStart, loop ? loopStart + static_cast<double>(t.span()) : static_cast<double>(t.frame(t.length)), loop};
    double from = static_cast<double>(static_cast<int64_t>(c.frame) - first);
    const double until = static_cast<double>(static_cast<int64_t>(to) - first);
    c.frame = now;
    if (t.unborn) return;
    if (loop && until > lap.to && until - from > lap.span()) {
        from = until - lap.span();
        tellSkipped("event ", v.eventName);
    }
    for (const MarkerDef& marker : events[v.event].def.markers)
        passes(lap, marker.at < 0.0f ? -1.0 : static_cast<double>(t.frame(static_cast<double>(marker.at))), from, until,
               [&](double at) { tellMarker(v, marker, static_cast<uint64_t>(std::max<int64_t>(first + std::llround(at), 0))); });
}

// By the first clip that plays: exact while its pitch stays
void Mixer::Impl::watchClip(Voice& v, uint64_t now, bool recent) {
    const EventInfo& e = events[v.event];
    MarkClock& c = v.marks;
    const double rate = ma_engine_get_sample_rate(&engine);
    Lap lap;
    double truth = 0.0, speed = 1.0;
    const ma_sound* sound = nullptr; // while it is mixed
    uint32_t clip = kMissing;
    bool known = false;
    if (v.live) {
        const Instance& live = *v.live;
        if (!live.picks.empty()) {
            const Instance::Pick& p = live.picks.front();
            clip = pickClip(e, p);
            const SynthDef* const synth = e.program->holders[p.holder].children[p.child].synth;
            if (clip != kMissing || synth) {
                known = true;
                const auto length = static_cast<uint64_t>(std::llround(playedOf(e, p) * rate));
                ClipCut cut = cutOf(e.def, *e.program, p);
                if (clip == kMissing || !clips[clip]->decoded) cut.loopFrom = cut.loopTo = 0.0; // as turn() does it
                const LoopRegion region = p.loop ? loopRegion(cut, length, rate) : LoopRegion{0, length};
                lap = {static_cast<double>(region.from) / rate, static_cast<double>(region.to) / rate, p.loop};
                if (length == 0 && synth) lap = {0.0, 1e12, false}; // it has no end
                truth = p.cursor;
                speed = static_cast<double>(pitchOf(v, e.def) * p.pitch);
                for (size_t i = 0; i < live.mixed; ++i)
                    if (live.parts[i]->pick == 0) sound = &live.parts[i]->layer.sound;
            }
        }
    } else {
        if (v.given != kMissing) {
            clip = v.given;
        } else if (together(e.def.container)) {
            for (size_t i = 0; i < e.clips.size() && i < kMaxLayers && clip == kMissing; ++i) clip = e.clips[i];
        } else if (!e.clips.empty()) {
            clip = e.clips[v.clip % e.clips.size()];
        }
        known = clip != kMissing;
        if (known) {
            lap = {0.0, static_cast<double>(clipFrames(clip)) / rate, e.def.loop};
            truth = v.virtualCursor;
            speed = static_cast<double>(v.real ? pitchOf(v, e.def) : e.def.pitch); // as manageVoices moves a virtual one on
            if (v.real && v.layerCount > 0) sound = &v.layers[0].sound;
        }
    }
    if (!known) return begun(v, now);
    speed = std::max(speed, 0.01);
    if (ma_uint64 cursor = 0; sound && ma_sound_get_cursor_in_pcm_frames(sound, &cursor) == MA_SUCCESS) truth = static_cast<double>(cursor) / rate;
    truth = lap.wrapped(truth);

    if (c.state == MarkClock::State::Lost && recent) { // it goes on from there, unless something else plays now
        const double was = lap.wrapped(c.at);
        const double due = lap.wrapped(was + (now > c.frame ? static_cast<double>(now - c.frame) / rate * c.speed : 0.0));
        double away = std::fabs(truth - due);
        if (lap.turns()) away = std::min(away, std::fabs(lap.span() - away));
        if (away <= kAstray) {
            c.at = c.early = was;
            c.state = MarkClock::State::Runs;
        }
    }
    if (c.state != MarkClock::State::Runs) {
        c.frame = std::max(now, v.startAt);
        c.at = c.early = truth;
        if (c.state == MarkClock::State::Fresh) c.early = std::min(lap.wrapped(v.from), truth); // the first update moves a loop on
        c.speed = speed;
        c.state = MarkClock::State::Runs;
    }
    begun(v, now);
    if (now < c.frame) { // in its delay
        c.speed = speed;
        return;
    }
    if (c.early < c.at)
        for (const MarkerDef& marker : e.def.markers) passes(lap, static_cast<double>(marker.at), c.early, c.at, [&](double) { tellMarker(v, marker, c.frame); });
    double to = c.at + static_cast<double>(now - c.frame) / rate * c.speed;
    // Where it really is: a stream may come late, and Doppler bends the pitch
    double off = truth - (lap.turns() ? lap.wrapped(to) : std::min(to, lap.to));
    if (lap.turns() && std::fabs(off) > lap.span() * 0.5) off -= std::copysign(lap.span(), off);
    if (std::fabs(off) > kAstray) to += off;
    else if (std::fabs(off) > kLoose) to += off * 0.2;
    to = std::max(to, c.at);
    double from = c.at;
    if (lap.turns() && to - from > lap.span()) {
        from = to - lap.span();
        tellSkipped("event ", v.eventName);
    }
    for (const MarkerDef& marker : e.def.markers)
        passes(lap, static_cast<double>(marker.at), from, to,
               [&](double at) { tellMarker(v, marker, std::min(now, c.frame + static_cast<uint64_t>(std::llround((at - c.at) / c.speed * rate)))); });
    c.at = c.early = to;
    c.frame = now;
    c.speed = speed;
}

// After seek(): what was jumped over isn't told, what is right there is
void Mixer::Impl::moveMarks(Voice& v) {
    MarkClock& c = v.marks;
    if (v.pending || v.waiting || c.state == MarkClock::State::Fresh) return; // one that hasn't begun begins there
    c.frame = std::max(v.paused ? v.pausedAt : engineFrame(), v.startAt);
    c.at = c.early = v.from;
}

void Mixer::Impl::tellSkipped(const char* kind, const std::string& name) {
    tell(kind + name + ": a long time between two updates, only the markers of the last round of its loop are told");
}

// ---------------------------------------------------------------- Music
uint64_t Mixer::Impl::trackEnd(const MusicTrack& t) const {
    if (t.graph) return t.finish;
    const MusicDef* d = findMusic(t.name);
    if (!d || d->loop) return UINT64_MAX;
    ma_uint64 longest = 0;
    for (uint32_t i = 0; i < t.stemCount; ++i) {
        ma_uint64 length = 0;
        ma_sound_get_length_in_pcm_frames(&t.stems[i], &length);
        longest = std::max(longest, length);
    }
    return longest == 0 ? UINT64_MAX : t.start + (longest - std::min<uint64_t>(t.from, longest));
}

void Mixer::Impl::watchMusic() {
    if ((noticeMask & kMusicNotices) == 0) return;
    const uint64_t now = engineFrame();
    const auto ofList = [&](const MusicList& l, NoticeKind kind, uint64_t frame) {
        Notice n;
        n.kind = kind;
        n.name = l.name;
        n.frame = frame;
        n.reason = l.reason;
        notify(std::move(n));
    };
    for (MusicList& l : lists) {
        if (!l.told && l.until <= l.start) l.over = true; // it never began
        if (!l.over && l.start <= now && !std::exchange(l.told, true)) ofList(l, NoticeKind::MusicStarted, l.start);
    }
    for (const auto& track : tracks) {
        MusicTrack& t = *track;
        if (t.over || t.start > now) continue;
        const uint64_t finish = trackEnd(t), last = std::min(t.until, finish);
        const uint64_t from = std::max(t.noticed, t.start), to = std::min(now, last);
        t.noticed = now;
        if (!t.told && last <= t.start) { // its definition went before it began
            t.over = true;
            continue;
        }
        const auto notice = [&](NoticeKind kind, uint64_t frame) {
            Notice n;
            n.kind = kind;
            n.name = t.name;
            n.frame = frame;
            return n;
        };
        if (!std::exchange(t.told, true)) notify(notice(NoticeKind::MusicStarted, t.start));
        if (const MusicDef* d = findMusic(t.name); d && from < to && t.graph) {
            tellRuns(t, *d, from, to);
        } else if (d && from < to) {
            if (wants(NoticeKind::MusicBar) || wants(NoticeKind::MusicBeat)) tellBeats(t, *d, from, to);
            if (wants(NoticeKind::MusicMarker) && !d->markers.empty()) tellMusicMarkers(t, *d, from, to);
        }
        if (last > now) continue;
        t.over = true;
        if (t.goesOn) continue;
        Notice n = notice(NoticeKind::MusicEnded, last);
        n.reason = finish <= t.until ? EndReason::Finished : EndReason::Stopped;
        notify(std::move(n));
    }
    for (MusicList& l : lists)
        if (l.until <= now && !std::exchange(l.over, true)) ofList(l, NoticeKind::MusicEnded, l.until);
}

void Mixer::Impl::tellRuns(MusicTrack& t, const MusicDef& d, uint64_t from, uint64_t to) {
    const TempoMap& tempo = t.graph->program.tempo;
    const double rate = ma_engine_get_sample_rate(&engine);
    for (MusicRun& r : t.graph->runs) {
        if (r.start >= to) break;
        const auto notice = [&](NoticeKind kind, int64_t pos) {
            Notice n;
            n.kind = kind;
            n.name = t.name;
            n.frame = r.start + static_cast<uint64_t>(pos - r.from);
            return n;
        };
        if (!std::exchange(r.told, true) && !r.name.empty() && r.start >= from) {
            Notice n = notice(NoticeKind::MusicSection, r.from);
            n.marker = r.name;
            notify(std::move(n));
        }
        const uint64_t begin = std::max(from, r.start), end = std::min(to, r.end);
        if (begin >= end) continue;
        const int64_t first = posIn(r, begin), last = posIn(r, end);
        if (wants(NoticeKind::MusicBar) || wants(NoticeKind::MusicBeat)) {
            int64_t at = first;
            if (const auto most = static_cast<int64_t>(tempo.partAt(last).beat * static_cast<double>(kMostBeats)); last - at > most) {
                at = last - most;
                tell("music " + t.name + ": a long time between two updates, only its last " + std::to_string(kMostBeats) + " beats are told");
            }
            for (at = tempo.line(at, false); at < last; at = tempo.line(at + 1, false)) {
                Notice b = notice(NoticeKind::MusicBeat, at);
                b.bar = barsAt(*t.graph, r, at);
                b.beat = static_cast<uint32_t>(tempo.place(at).beat);
                if (b.beat == 0 && wants(NoticeKind::MusicBar)) {
                    Notice bar = b;
                    bar.kind = NoticeKind::MusicBar;
                    notify(std::move(bar));
                }
                notify(std::move(b));
            }
        }
        if (!wants(NoticeKind::MusicMarker)) continue;
        for (const MarkerDef& marker : d.markers) {
            const int64_t at = std::llround(static_cast<double>(marker.at) * rate);
            if (at < first || at >= last) continue;
            Notice n = notice(NoticeKind::MusicMarker, at);
            n.marker = marker.name;
            notify(std::move(n));
        }
    }
}

void Mixer::Impl::tellBeats(const MusicTrack& t, const MusicDef& d, uint64_t from, uint64_t to) {
    const double beat = beatFrames(d);
    const auto at = [&](int64_t n) { return t.origin + std::llround(static_cast<double>(n) * beat); };
    const auto next = [&](uint64_t frame) { // the first beat from this frame on
        const auto wanted = static_cast<int64_t>(frame);
        int64_t n = std::max<int64_t>(static_cast<int64_t>(std::floor(static_cast<double>(wanted - t.origin) / beat)) - 1, 0);
        while (at(n) < wanted) ++n;
        return n;
    };
    int64_t n = next(from);
    const int64_t end = next(to), bar = std::max(d.beatsPerBar, 1u);
    if (end - n > kMostBeats) {
        n = end - kMostBeats;
        tell("music " + t.name + ": a long time between two updates, only its last " + std::to_string(kMostBeats) + " beats are told");
    }
    for (; n < end; ++n) {
        Notice b;
        b.kind = NoticeKind::MusicBeat;
        b.name = t.name;
        b.frame = static_cast<uint64_t>(at(n));
        b.bar = static_cast<uint32_t>(n / bar);
        b.beat = static_cast<uint32_t>(n % bar);
        if (b.beat == 0 && wants(NoticeKind::MusicBar)) {
            Notice first = b;
            first.kind = NoticeKind::MusicBar;
            notify(std::move(first));
        }
        notify(std::move(b));
    }
}

void Mixer::Impl::tellMusicMarkers(const MusicTrack& t, const MusicDef& d, uint64_t from, uint64_t to) {
    ma_uint64 length = 0;
    ma_sound_get_length_in_pcm_frames(&t.stems[0], &length);
    Lap lap{0.0, 1e15, false}; // a track that plays once is over at `to`
    if (d.loop && length > 0) { // as musicFrame has it
        const uint64_t begin = std::min<uint64_t>(frames(d.loopStart), length - 1);
        const uint64_t end = d.loopEnd > std::max(d.loopStart, 0.0f) ? std::min<uint64_t>(frames(d.loopEnd), length) : length;
        if (end > begin) lap = {static_cast<double>(begin), static_cast<double>(end), true};
    }
    const double base = static_cast<double>(t.from) - static_cast<double>(t.start); // of the stems at engine frame 0
    double first = base + static_cast<double>(from);
    const double last = base + static_cast<double>(to);
    if (lap.turns() && last - first > lap.span()) {
        first = last - lap.span();
        tellSkipped("music ", t.name);
    }
    const double rate = ma_engine_get_sample_rate(&engine);
    for (const MarkerDef& marker : d.markers)
        passes(lap, std::round(static_cast<double>(marker.at) * rate), first, last, [&](double at) {
            Notice n;
            n.kind = NoticeKind::MusicMarker;
            n.name = t.name;
            n.marker = marker.name;
            n.frame = static_cast<uint64_t>(at - base);
            notify(std::move(n));
        });
}

} // namespace mkaudio
