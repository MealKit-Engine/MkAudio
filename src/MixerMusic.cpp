// Interactive music: tracks, transitions, playlists. Tracks with sections: MixerSections.cpp
#include "MixerImpl.h"

namespace mkaudio {

const MusicDef* Mixer::Impl::findMusic(std::string_view name) const {
    for (const MusicDef& d : music)
        if (d.name == name) return &d;
    return nullptr;
}

MusicTrack* Mixer::Impl::current() const {
    for (size_t i = tracks.size(); i-- > 0;)
        if (tracks[i]->end == UINT64_MAX) return tracks[i].get();
    return nullptr;
}

uint64_t Mixer::Impl::boundary(const MusicTrack& t, Quantize at) const {
    const uint64_t soon = engineFrame() + lookahead();
    const MusicDef* d = findMusic(t.name);
    if (at == Quantize::Immediate || !d || (t.start > soon && !t.filled && silentAt(soon))) return soon; // in the gap of a playlist
    if (t.graph) {
        const MusicRun& r = runAt(*t.graph, soon);
        if (soon < r.start) return r.start;
        const int64_t pos = posIn(r, soon), grid = t.graph->program.tempo.line(pos, at == Quantize::Bar);
        return std::max(soon, r.start + static_cast<uint64_t>(std::min(grid, t.graph->program.sections[r.section].to) - r.from)); // it doesn't pass a section's end
    }
    const int64_t after = static_cast<int64_t>(soon) - t.origin;
    if (after <= 0) return static_cast<uint64_t>(t.origin);
    const double unit = beatFrames(*d) * (at == Quantize::Bar ? std::max(d->beatsPerBar, 1u) : 1u);
    const double n = std::ceil(static_cast<double>(after) / unit);
    return static_cast<uint64_t>(t.origin + std::llround(n * unit));
}

bool Mixer::Impl::silentAt(uint64_t frame) const {
    return std::none_of(tracks.begin(), tracks.end(), [&](const auto& t) { return t->start <= frame && t->end > frame && (t->end != UINT64_MAX || trackEnd(*t) > frame); });
}

bool Mixer::Impl::fadeAway(ma_sound& s, uint64_t risen, uint64_t at, uint64_t fade) const {
    const uint64_t frame = engineFrame();
    if (fade == 0 || frame >= risen) {
        ma_sound_set_stop_time_with_fade_in_pcm_frames(&s, at + fade, fade);
        return true;
    }
    if (at > frame + frames(static_cast<float>(kMusicAhead))) return false;
    ma_sound_set_fade_in_pcm_frames(&s, -1.0f, 0.0f, at + fade - std::min(frame, at)); // from as loud as it is now: until `at` miniaudio would play it in full
    ma_sound_set_stop_time_in_pcm_frames(&s, at + fade);
    return true;
}

float Mixer::Impl::stemWeight(const MusicDef& d, uint32_t stem, uint32_t count) const {
    if (stem == 0 || d.stemParam.empty() || count < 2) return 1.0f;
    float p = d.paramMin;
    if (std::any_of(d.params.begin(), d.params.end(), [&](const ParamDef& def) { return def.name == d.stemParam; })) {
        p = musicValue(d, d.stemParam);
    } else {
        for (const GivenParam& g : globals)
            if (g.name == d.stemParam && g.state.empty()) p = g.value; // nobody here knows its states
    }
    const float range = d.paramMax - d.paramMin;
    const float t = range != 0.0f ? std::clamp((p - d.paramMin) / range, 0.0f, 1.0f) : 0.0f;
    return std::clamp(t * static_cast<float>(count - 1) - static_cast<float>(stem - 1), 0.0f, 1.0f);
}

void Mixer::Impl::stopTrack(MusicTrack& t, uint64_t at, uint64_t fade) {
    if (t.graph) {
        undecide(t, at);
        for (auto& s : t.graph->stems) stopStem(*s, at, fade);
        MusicRun& last = t.graph->runs.back();
        last.end = std::max(std::min(last.end, at), last.start);
    }
    t.held = false;
    for (uint32_t i = 0; i < t.stemCount; ++i) t.held = !fadeAway(t.stems[i], t.risen, at, fade) || t.held;
    t.end = at + fade;
    t.until = at;
}

void Mixer::Impl::freeTrack(MusicTrack& t) {
    for (uint32_t i = 0; i < t.stemCount; ++i) ma_sound_uninit(&t.stems[i]);
    t.stemCount = 0;
    if (t.graph) {
        for (auto& s : t.graph->stems) ma_sound_uninit(&s->sound);
        t.graph->stems.clear();
    }
    t.freed = true;
}

bool Mixer::Impl::openMusic(ma_sound& s, const std::string& track, const ClipRef& clip, uint32_t on, uint64_t from, bool loop, uint64_t loopFrom, uint64_t loopTo, bool exact) {
    ma_sound_config config = ma_sound_config_init_2(&engine);
    config.pFilePath = clip.file.c_str();
    config.flags = static_cast<ma_uint32>(desc.decodeMusic ? MA_SOUND_FLAG_DECODE : MA_SOUND_FLAG_STREAM) | static_cast<ma_uint32>(MA_SOUND_FLAG_NO_SPATIALIZATION);
    if (exact) config.flags |= MA_SOUND_FLAG_NO_PITCH; // the resampler holds a frame back: between a stem that stops and one that starts it would be silent
    config.initialSeekPointInPCMFrames = from; // before the first page is read, so the stems stay in step
    if (loop) { // from the start: the first pages of the stream are read right here
        config.flags |= MA_SOUND_FLAG_LOOPING;
        config.loopPointBegInPCMFrames = loopFrom;
        if (loopTo != UINT64_MAX) config.loopPointEndInPCMFrames = loopTo;
    }
    const bool open = !clip.file.empty() && !tooBig(clip.file) && openable(clip.file) && ma_sound_init_ex(&engine, &config, &s) == MA_SUCCESS;
    vfs.kept = {};
    if (!open) {
        log(LogLevel::Warn, "music " + track + ": cannot open stem " + clip.name);
        return false;
    }
    if (ma_uint64 length = 0; loop && desc.decodeMusic && loopTo == UINT64_MAX && ma_sound_get_length_in_pcm_frames(&s, &length) == MA_SUCCESS && length > loopFrom)
        ma_data_source_set_loop_point_in_pcm_frames(ma_sound_get_data_source(&s), loopFrom, length); // with an open end a decoded file goes back to its very start
    ma_node_attach_output_bus(&s, 0, &buses[on]->group, 0);
    ma_sound_set_looping(&s, loop);
    return true;
}

bool Mixer::Impl::startTrack(const MusicDef& d, uint64_t at, uint64_t from, uint64_t fade, const std::string& list, const MusicState* as) {
    auto t = std::make_unique<MusicTrack>();
    t->name = d.name;
    t->bus = d.bus.empty() ? "music" : d.bus;
    t->playlist = list;
    t->start = at;
    t->from = from;
    if (fade > 0) t->risen = at + fade;
    t->origin = static_cast<int64_t>(at + frames(d.offset)) - static_cast<int64_t>(from);
    const uint32_t on = bus(t->bus);
    if (auditioning && !heard(nullptr, on)) t->heard = 0.0f;
    if (needsGraph(d) || !list.empty()) {
        if (!startGraph(*t, d, at, static_cast<int64_t>(from), fade, as)) {
            freeTrack(*t);
            cull(d.name, "missing clip");
            return false;
        }
        tracks.push_back(std::move(t));
        return true;
    }
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(d.stems.size(), kMaxStems));
    const uint64_t loopTo = d.loopEnd > std::max(d.loopStart, 0.0f) ? frames(d.loopEnd) : UINT64_MAX;
    for (uint32_t i = 0; i < count; ++i) {
        ma_sound& s = t->stems[t->stemCount];
        if (!openMusic(s, d.name, d.stems[i], on, from, d.loop, frames(d.loopStart), loopTo)) continue;
        t->weights[t->stemCount] = stemWeight(d, i, count);
        ma_sound_set_volume(&s, d.volume * t->weights[t->stemCount] * t->heard);
        ma_sound_set_start_time_in_pcm_frames(&s, at);
        if (fade > 0) ma_sound_set_fade_start_in_pcm_frames(&s, 0.0f, 1.0f, fade, at);
        ma_sound_start(&s);
        ++t->stemCount;
    }
    if (t->stemCount == 0) {
        cull(d.name, "missing clip");
        return false;
    }
    tracks.push_back(std::move(t));
    return true;
}

// ---------------------------------------------------------------- From one track to another
int64_t Mixer::Impl::musicLength(const MusicDef& d) {
    int64_t longest = 0;
    for (const ClipRef& c : d.stems) longest = std::max(longest, clipFrames(clip(c.file, true)));
    for (const StemDef& s : d.stemItems) longest = std::max(longest, clipFrames(clip(s.clip.file, true)));
    return longest;
}

Mixer::Impl::Spot Mixer::Impl::spotOf(const MusicTrack& t, uint64_t frame) const {
    if (t.graph) {
        const MusicRun& r = runAt(*t.graph, frame);
        return {r.name, t.graph->program.tempo.place(posIn(r, frame))};
    }
    const MusicDef* d = findMusic(t.name);
    if (!d) return {};
    ma_uint64 length = 0;
    ma_sound_get_length_in_pcm_frames(&t.stems[0], &length);
    const uint64_t pos = musicFrame(*d, t.from + (std::max(frame, t.start) - t.start), length);
    return {{}, TempoMap(*d, ma_engine_get_sample_rate(&engine)).place(static_cast<int64_t>(pos))};
}

uint64_t Mixer::Impl::exitPoint(const MusicTrack& t, std::string_view at) const {
    if (at == "immediate") return boundary(t, Quantize::Immediate);
    if (at == "beat") return boundary(t, Quantize::Beat);
    const uint64_t bar = boundary(t, Quantize::Bar), soon = engineFrame() + lookahead();
    const MusicDef* d = findMusic(t.name);
    if (at == "bar" || !d) return bar;
    int64_t marker = -1; // in frames of the file
    for (const MarkerDef& m : d->markers)
        if (m.name == at) marker = std::llround(static_cast<double>(m.at) * ma_engine_get_sample_rate(&engine));
    if (at != "end" && marker < 0) return bar;
    if (t.graph) {
        const MusicRun& r = runAt(*t.graph, soon);
        const int64_t pos = posIn(r, soon), end = t.graph->program.sections[r.section].to;
        if (at == "end") return r.start + static_cast<uint64_t>(std::max(end, pos) - r.from);
        return marker >= pos && marker <= end ? r.start + static_cast<uint64_t>(marker - r.from) : bar;
    }
    ma_uint64 length = 0;
    ma_sound_get_length_in_pcm_frames(&t.stems[0], &length);
    if (length == 0) return bar;
    const auto begin = static_cast<int64_t>(d->loop ? std::min<uint64_t>(frames(d->loopStart), length - 1) : 0);
    const auto end = static_cast<int64_t>(d->loop && d->loopEnd > std::max(d->loopStart, 0.0f) ? std::min<uint64_t>(frames(d->loopEnd), length) : length);
    const auto from = std::max(soon, t.start);
    const auto pos = static_cast<int64_t>(musicFrame(*d, t.from + (from - t.start), length));
    if (at == "end") return from + static_cast<uint64_t>(std::max<int64_t>(end - pos, 0));
    if (marker >= pos && marker < end) return from + static_cast<uint64_t>(marker - pos);
    return d->loop && marker >= begin && marker < pos && end > pos ? from + static_cast<uint64_t>(end - pos + marker - begin) : bar;
}

uint64_t Mixer::Impl::landingOf(const MusicDef& d, const EnterDef& row, const Spot& left, bool list) {
    if (row.land == LandKind::Start) return 0;
    const int64_t length = musicLength(d);
    if (length <= 0) return 0;
    const MusicProgram p = compileMusic(d, ma_engine_get_sample_rate(&engine), length, d.loop && !list);
    if (row.land == LandKind::Same) return static_cast<uint64_t>(p.same(left.place));
    if (row.land == LandKind::Section) {
        const uint32_t section = p.find(row.landName);
        return section == kNoSection ? 0 : static_cast<uint64_t>(p.sections[section].from);
    }
    for (const MarkerDef& m : d.markers)
        if (m.name == row.landName) return std::min(frames(m.at), static_cast<uint64_t>(p.length - 1));
    return 0;
}

uint64_t Mixer::Impl::playFill(const FillDef& fill, uint64_t at, double beat, Handle& handle) {
    if (fill.event.empty()) return at;
    handle = request(fill.event, false, {}, nullptr, 0);
    if (Voice* v = voiceOf(handle)) v->startAt = at;
    else cull(fill.event, "missing fill"); // the music keeps its time
    return at + static_cast<uint64_t>(std::llround(static_cast<double>(std::max(fill.beats, 0.0f)) * beat));
}

uint64_t Mixer::Impl::switchMusic(const MusicDef& d, const Quantize* at, const std::string& list) {
    const uint64_t frame = engineFrame(), soon = frame + lookahead();
    MusicTrack* cur = current();
    const MusicTrack* left = cur;
    uint64_t out = soon, when = soon;
    const bool waits = cur && cur->start > frame;
    if (waits) { // the current one hasn't started yet: this one takes its place
        left = nullptr;
        if (cur->start <= soon || cur->filled || !silentAt(soon)) { // or it begins at once: a playlist is in its gap
            out = when = cur->start;
            for (const auto& t : tracks)
                if (t.get() != cur && t->start <= frame && t->end > frame) left = t.get();
            if (left) out = std::max(frame, std::min({when, left->until, trackEnd(*left)}));
        }
        freeTrack(*cur);
        std::erase_if(tracks, [](const auto& t) { return t->freed; });
    } else if (cur) {
        undecide(*cur, soon);
    }
    const EnterDef* row = d.enters.empty() ? nullptr : enterFor(music, d, left ? left->name : std::string(), left ? spotOf(*left, waits ? out : soon).section : std::string());
    if (cur && !waits) {
        out = at ? boundary(*cur, *at) : row && !row->at.empty() ? exitPoint(*cur, row->at) : boundary(*cur, d.transition);
        when = out;
        Handle fill;
        if (row) when = playFill(row->fill, out, spotOf(*cur, out).place.frames, fill);
        stopTrack(*cur, out, frames(row && row->out >= 0.0f ? row->out : d.crossfade));
    }
    if (lists.empty() || lists.back().name != list) endList(out, EndReason::Stopped);
    const uint64_t from = row && left ? landingOf(d, *row, spotOf(*left, out), !list.empty()) : row ? landingOf(d, *row, {}, !list.empty()) : 0;
    if (!startTrack(d, when, from, frames(row && row->in >= 0.0f ? row->in : d.crossfade), list)) return UINT64_MAX;
    tracks.back()->filled = row && when > out;
    return when;
}

bool Mixer::Impl::musicFetched(const MusicDef& d) {
    bool all = true;
    for (const ClipRef& c : d.stems) all = fetched(c.file) && all;
    for (const StemDef& s : d.stemItems) all = fetched(s.clip.file) && all;
    return all;
}

bool Mixer::Impl::musicKnown(const MusicDef& d) const {
    const auto read = [&](const ClipRef& c) {
        return c.file.empty() || std::any_of(ahead.begin(), ahead.end(), [&](const auto& a) { return a->path == c.file && a->state.load(std::memory_order_acquire) == ClipLoad::Done; });
    };
    return std::all_of(d.stems.begin(), d.stems.end(), read) && std::all_of(d.stemItems.begin(), d.stemItems.end(), [&](const StemDef& s) { return read(s.clip); });
}

void Mixer::Impl::runMusicWait(bool now) {
    if (!musicWait) return;
    const MusicDef* const d = findMusic(musicWait->name);
    if (!d) return musicWait.reset(); // it was taken away since
    const Quantize* const at = musicWait->at ? &*musicWait->at : nullptr;
    if (!musicWait->list) {
        if (!musicFetched(*d) && !now) return;
        const MusicWait w = std::move(*musicWait);
        musicWait.reset();
        if (w.from >= 0.0) beginMusicFrom(*d, w.from);
        else switchMusic(*d, w.at ? &*w.at : nullptr);
        return;
    }
    const MusicDef* first = findMusic(musicWait->first);
    if (first && !musicFetched(*first) && !now) return;
    if (!first || !opensAny(*first)) { // the next one then
        first = nextTrack(*musicWait->list, *d);
        if (!first) return musicWait.reset();
        musicWait->first = first->name;
        if (!musicFetched(*first) && !now) return;
    }
    MusicList l = std::move(*musicWait->list);
    const double from = musicWait->from;
    beginList(std::move(l), *first, at, from);
    musicWait.reset();
}

void Mixer::Impl::playMusic(std::string_view name, const Quantize* at) {
    const MusicDef* d = findMusic(name);
    if (!d) {
        cull(std::string(name), "missing music");
        return;
    }
    if (musicWait && musicWait->name == name && musicWait->from < 0.0) return;
    musicWait.reset();
    if (!d->tracks.empty()) {
        if (lists.empty() || lists.back().until != UINT64_MAX || lists.back().name != name) playList(*d, at, -1.0);
        return;
    }
    const MusicTrack* cur = current();
    if (cur && cur->name == name && cur->playlist.empty()) return;
    if (musicFetched(*d)) switchMusic(*d, at);
    else musicWait = MusicWait{std::string(name), at ? std::optional(*at) : std::nullopt, -1.0, {}, {}};
}

void Mixer::Impl::playMusicFrom(std::string_view name, double seconds) {
    const MusicDef* d = findMusic(name);
    if (!d) {
        cull(std::string(name), "missing music");
        return;
    }
    musicWait.reset();
    if (!d->tracks.empty()) playList(*d, nullptr, std::max(seconds, 0.0));
    else if (musicFetched(*d)) beginMusicFrom(*d, std::max(seconds, 0.0));
    else musicWait = MusicWait{std::string(name), {}, std::max(seconds, 0.0), {}, {}};
}

void Mixer::Impl::beginMusicFrom(const MusicDef& d, double seconds) {
    stopMusic(0.0f);
    startTrack(d, engineFrame() + lookahead(), static_cast<uint64_t>(seconds * ma_engine_get_sample_rate(&engine)), frames(d.crossfade));
}

// ---------------------------------------------------------------- Playlists
bool Mixer::Impl::opensAny(const MusicDef& d) {
    const auto opens = [&](const ClipRef& c) { return !c.file.empty() && !tooBig(c.file) && openable(c.file); };
    const bool any = std::any_of(d.stems.begin(), d.stems.end(), opens) || std::any_of(d.stemItems.begin(), d.stemItems.end(), [&](const StemDef& s) { return opens(s.clip); });
    vfs.kept = {};
    return any;
}

const MusicDef* Mixer::Impl::nextTrack(MusicList& l, const MusicDef& d) {
    for (size_t tries = 0; tries < d.tracks.size() * 2; ++tries) {
        uint32_t i = 0;
        if (!nextOfList(d, l.order, musicRng, i)) return nullptr;
        const MusicDef* track = findMusic(d.tracks[i]);
        if (!track) {
            cull(d.tracks[i], "missing music");
            continue;
        }
        if (!track->tracks.empty()) {
            tell("music " + d.name + ": a playlist can't play a playlist, " + track->name + " is skipped");
            continue;
        }
        // One whose files aren't read yet counts as good: runList and runMusicWait take the next when it turns out that it isn't
        if ((readsAhead() && !musicKnown(*track)) || opensAny(*track)) return track;
        cull(track->name, "missing clip");
    }
    return nullptr;
}

void Mixer::Impl::playList(const MusicDef& d, const Quantize* at, double seconds) { // seconds below 0: from the beginning, in the place of what plays
    MusicList l;
    l.name = d.name;
    const MusicDef* first = nextTrack(l, d);
    if (!first) return seconds < 0.0 ? void() : stopMusic(0.0f);
    if (musicFetched(*first)) beginList(std::move(l), *first, at, seconds);
    else musicWait = MusicWait{d.name, at ? std::optional(*at) : std::nullopt, seconds, std::move(l), first->name};
}

void Mixer::Impl::beginList(MusicList l, const MusicDef& first, const Quantize* at, double seconds) {
    if (seconds >= 0.0) stopMusic(0.0f);
    l.start = engineFrame() + lookahead();
    if (seconds < 0.0) l.start = switchMusic(first, at, l.name);
    else if (!startTrack(first, l.start, static_cast<uint64_t>(seconds * ma_engine_get_sample_rate(&engine)), frames(first.crossfade), l.name)) return;
    if (l.start != UINT64_MAX) lists.push_back(std::move(l));
}

void Mixer::Impl::endList(uint64_t at, EndReason why) {
    if (lists.empty() || lists.back().until != UINT64_MAX) return;
    lists.back().until = at;
    lists.back().reason = why;
}

// Goes on to the next track when this one is about to end
void Mixer::Impl::runList() {
    if (lists.empty() || lists.back().until != UINT64_MAX) return;
    MusicList& l = lists.back();
    const uint64_t frame = engineFrame(), soon = frame + lookahead();
    const MusicDef* d = findMusic(l.name);
    if (!d || d->tracks.empty()) return endList(frame, EndReason::Stopped); // its track plays to the end
    MusicTrack* cur = current();
    if (cur && cur->playlist != l.name) cur = nullptr;
    if (cur && cur->start > frame) return;
    if (!l.chosen) {
        const MusicDef* next = nextTrack(l, *d);
        l.next = next ? next->name : std::string();
        l.chosen = true;
    }
    const MusicDef* next = l.next.empty() ? nullptr : findMusic(l.next);
    if (!next && !l.next.empty()) { // it was taken away since
        l.chosen = false;
        return;
    }
    const uint64_t gap = frames(d->gap);
    const EnterDef* row = next && gap == 0 && cur ? enterFor(music, *next, cur->name, spotOf(*cur, soon).section) : nullptr;
    const uint64_t lead = row && row->out > 0.0f ? frames(row->out) : 0; // they overlap
    uint64_t end = cur ? cur->finish : soon;
    if (const MusicDef* own = cur ? findMusic(cur->name) : nullptr; own && lead > 0 && end == UINT64_MAX) end = foreseen(*cur, *own);
    if (end == UINT64_MAX) return;
    uint64_t at = end > lead ? end - lead : 0;
    if (next && at < frame + frames(kReadMusicAhead)) musicFetched(*next);
    if (at > frame + frames(static_cast<float>(kMusicAhead))) return;
    if (!next) return endList(end, EndReason::Finished);
    if (at < frame + frames(0.01f)) at = soon;
    l.chosen = false;
    uint64_t when = at + gap, from = 0;
    Handle fill;
    if (row) {
        const Spot left = spotOf(*cur, at);
        when = playFill(row->fill, at, left.place.frames, fill);
        from = landingOf(*next, *row, left, true);
        if (lead > 0) {
            stopTrack(*cur, at, lead);
            cur->finish = at;
        }
    }
    if (!startTrack(*next, when, from, row && row->in > 0.0f ? frames(row->in) : 0, l.name)) return;
    tracks.back()->filled = row && when > at;
    tracks.back()->queued = true;
}

void Mixer::Impl::musicNext(Quantize at) {
    if (lists.empty() || lists.back().until != UINT64_MAX) return;
    MusicList& l = lists.back();
    const MusicDef* d = findMusic(l.name);
    if (!d) return;
    const MusicTrack* const waiting = current();
    const bool queued = waiting && waiting->queued && waiting->playlist == l.name && waiting->start > engineFrame(); // the one that comes next is there already, in the gap
    const MusicDef* next = queued ? findMusic(waiting->name) : l.chosen ? findMusic(l.next) : nextTrack(l, *d);
    if (!queued) l.chosen = false;
    if (next) {
        switchMusic(*next, &at, l.name);
        return;
    }
    uint64_t out = engineFrame() + lookahead();
    if (MusicTrack* cur = current()) {
        undecide(*cur, out);
        out = boundary(*cur, at); // before the start of one that waits in the gap: it never begins
        const MusicDef* own = findMusic(cur->name);
        stopTrack(*cur, out, frames(own ? own->crossfade : 0.0f));
    }
    endList(out, EndReason::Stopped);
}

// ---------------------------------------------------------------- Another file or definition
bool Mixer::Impl::reopenMusic(MusicTrack& t, const MusicDef& d, const MusicDef& was, uint64_t length) {
    const uint64_t frame = engineFrame();
    const bool begun = t.start <= frame; // the old one plays until the new one takes over
    const uint64_t soon = begun ? frame + lookahead() : t.start;
    uint64_t at = soon, from = t.from;
    uint32_t bars = 0;
    bool filled = t.filled;
    if (t.graph) {
        undecide(t, at);
        const MusicRun& r = t.graph->runs.back().start > at ? t.graph->runs.back() : runAt(*t.graph, at); // during a fill: the new one begins after it
        filled = filled || r.start > at;
        at = std::max(at, r.start);
        const int64_t pos = posIn(r, at);
        from = static_cast<uint64_t>(std::max<int64_t>(pos, 0));
        bars = barsAt(*t.graph, r, pos);
    } else if (begun) {
        ma_uint64 before = 0;
        ma_sound_get_length_in_pcm_frames(&t.stems[0], &before);
        const uint64_t played = t.from + (at - t.start);
        from = musicFrame(was, played, before);
        bars = static_cast<uint32_t>(std::max(static_cast<double>(static_cast<int64_t>(at) - t.origin) / (beatFrames(was) * std::max(was.beatsPerBar, 1u)), 0.0));
    }
    if (length > 0) from = d.loop && !t.graph ? musicFrame(d, from, length) : std::min(from, length - 1);
    if (!startTrack(d, at, from, begun ? 0 : frames(d.crossfade), t.playlist, t.graph.get())) return false;
    MusicTrack& now = *tracks.back();
    if (!now.graph && !t.graph) now.origin = t.origin;
    now.heard = t.heard;
    now.duck = t.duck;
    now.told = begun; // for the listeners it is still the same one
    now.over = t.over;
    now.filled = filled;
    now.queued = t.queued;
    t.goesOn = true;
    if (now.graph) {
        if (begun) now.graph->runs[0].bars = bars;
        now.graph->runs[0].told = begun && at == soon;
        if (t.graph) {
            now.graph->fill = t.graph->fill;
            now.graph->fillAt = t.graph->fillAt;
        }
        for (auto& s : now.graph->stems) {
            if (t.graph)
                for (const auto& old : t.graph->stems)
                    if (old->index == s->index) s->gain = old->gain;
            ma_sound_set_volume(&s->sound, d.volume * s->gain * now.heard * now.duck);
        }
    }
    if (now.stemCount == t.stemCount) std::copy(t.weights, t.weights + t.stemCount, now.weights);
    for (uint32_t i = 0; i < now.stemCount; ++i) ma_sound_set_volume(&now.stems[i], d.volume * now.weights[i] * now.heard * now.duck);
    if (begun) stopTrack(t, soon, 0);
    else freeTrack(t);
    // It stands where the old one did: the last track that doesn't stop is the current one
    const auto place = std::find_if(tracks.begin(), tracks.end(), [&](const auto& other) { return other.get() == &t; });
    std::rotate(place + 1, tracks.end() - 1, tracks.end());
    return true;
}

void Mixer::Impl::changeMusic(const std::vector<MusicDef>& was) {
    const uint64_t soon = engineFrame() + lookahead();
    std::vector<MusicTrack*> live;
    for (const auto& t : tracks)
        if (t->end == UINT64_MAX) live.push_back(t.get());
    for (MusicTrack* t : live) {
        const MusicDef* d = findMusic(t->name);
        const auto old = std::find_if(was.begin(), was.end(), [&](const MusicDef& m) { return m.name == t->name; });
        const bool wants = d && (needsGraph(*d) || !t->playlist.empty());
        if (!d || (!t->graph && !wants)) continue; // updateMusic does the rest
        const MusicDef& before = old == was.end() ? *d : *old;
        const auto length = static_cast<uint64_t>(musicLength(*d));
        const auto reopen = [&] { // jumps are looked up by number: it can't go on with the ones of another definition
            if (!reopenMusic(*t, *d, before, length)) stopTrack(*t, soon, lookahead());
        };
        if (!t->graph || !wants || length == 0) {
            reopen();
            continue;
        }
        MusicState& g = *t->graph;
        undecide(*t, soon);
        MusicProgram program = compileMusic(*d, ma_engine_get_sample_rate(&engine), static_cast<int64_t>(length), d->loop && t->playlist.empty());
        MusicRun& r = g.runs.back();
        const int64_t pos = posIn(r, soon);
        uint32_t section = program.find(r.name);
        if (section == kNoSection || pos >= program.sections[section].to) section = program.at(pos);
        int64_t from[2] = {}, to[2] = {};
        const bool loops = g.program.region(r.section, from[0], to[0]), loop = program.region(section, from[1], to[1]);
        bool same = old != was.end() && loops == loop && from[0] == from[1] && to[0] == to[1] && pos < program.sections[section].to && d->stems.size() == before.stems.size() &&
                    d->stemItems.size() == before.stemItems.size() && d->groups.size() == before.groups.size() && d->bus == before.bus;
        for (size_t i = 0; same && i < d->stems.size(); ++i) same = d->stems[i].file == before.stems[i].file;
        for (size_t i = 0; same && i < d->stemItems.size(); ++i) same = d->stemItems[i].clip.file == before.stemItems[i].clip.file && d->stemItems[i].in == before.stemItems[i].in;
        if (!same) {
            reopen();
            continue;
        }
        for (MusicRun& run : g.runs)
            if (run.section = program.find(run.name); run.section == kNoSection) run.section = program.at(run.from);
        r.section = section;
        r.name = program.sections[section].name;
        r.missed.clear();
        g.program = std::move(program);
    }
    std::erase_if(tracks, [](const auto& t) { return t->freed; });
}

// ---------------------------------------------------------------- While it plays
double Mixer::Impl::musicSeconds(const MusicTrack& t, const MusicDef& d, uint64_t length) const {
    return static_cast<double>(musicFrame(d, t.from + (engineFrame() - t.start), length)) / ma_engine_get_sample_rate(&engine);
}

uint64_t Mixer::Impl::musicFrame(const MusicDef& d, uint64_t at, uint64_t length) const {
    if (d.loop && length > 0) {
        const uint64_t begin = std::min(frames(d.loopStart), length - 1);
        const uint64_t end = d.loopEnd > std::max(d.loopStart, 0.0f) ? std::min(frames(d.loopEnd), length) : length;
        if (at >= end && end > begin) at = begin + (at - end) % (end - begin);
    } else if (length > 0) {
        at = std::min(at, length);
    }
    return at;
}

void Mixer::Impl::stopMusic(float fadeSeconds) {
    musicWait.reset();
    const uint64_t frame = engineFrame();
    for (auto& t : tracks) {
        if (t->end != UINT64_MAX) continue;
        if (t->start > frame) freeTrack(*t); // not started yet
        else stopTrack(*t, frame + lookahead(), frames(fadeSeconds));
    }
    std::erase_if(tracks, [](const auto& t) { return t->freed; });
    endList(frame + lookahead(), EndReason::Stopped);
}

void Mixer::Impl::duckMusic(double dt) {
    int stinger = -1; // not looked yet
    for (auto& t : tracks) {
        const MusicDef* d = findMusic(t->name);
        if (!d || (d->stingerDuck == 1.0f && t->duck == 1.0f)) continue;
        if (stinger < 0) {
            stinger = 0;
            for (uint32_t i = 0; i < kVoiceSlots; ++i)
                if (voices[i].used && voices[i].stinger && !voices[i].paused && voices[i].startAt <= engineFrame()) stinger = 1;
        }
        const float goal = stinger ? std::clamp(d->stingerDuck, 0.0f, 1.0f) : 1.0f;
        const float seconds = stinger ? d->stingerAttack : d->stingerRelease;
        const float depth = d->stingerDuck < 1.0f ? 1.0f - std::max(d->stingerDuck, 0.0f) : 1.0f;
        const float step = seconds > 0.0f ? static_cast<float>(dt) / seconds * depth : 1.0f;
        t->duck += std::clamp(goal - t->duck, -step, step);
    }
}

void Mixer::Impl::updateMusic(double dt) {
    runMusicWait(false);
    const uint64_t frame = engineFrame();
    for (size_t i = 0; i < tracks.size(); ++i) { // what one of them does may add another
        MusicTrack& t = *tracks[i];
        const MusicDef* d = findMusic(t.name);
        if (d && t.graph && t.end == UINT64_MAX) runGraph(t, *d);
    }
    runList();
    // One that is over isn't the current track any more. `until` stays: it ended by itself
    for (auto& t : tracks) {
        if (t->end != UINT64_MAX) continue;
        const uint64_t over = trackEnd(*t);
        if (over > frame) continue;
        t->end = over;
        if (t->graph)
            for (const auto& s : t->graph->stems)
                if (s->end != UINT64_MAX) t->end = std::max(t->end, s->end); // its fade out
    }
    if (!tracks.empty()) duckMusic(dt);
    for (auto& t : tracks) { // fades that wait for another
        if (t->held) {
            t->held = false;
            for (uint32_t i = 0; i < t->stemCount; ++i) t->held = !fadeAway(t->stems[i], t->risen, t->until, t->end - t->until) || t->held;
        }
        if (t->graph)
            for (const auto& s : t->graph->stems)
                if (s->held) s->held = !fadeAway(s->sound, s->risen, s->stop, s->end - s->stop);
    }
    for (auto& t : tracks) {
        const MusicDef* d = findMusic(t->name);
        if (!d) { // the definition vanished
            if (t->end == UINT64_MAX) stopTrack(*t, frame, lookahead());
            continue;
        }
        const float step = d->stemFade > 0.0f ? static_cast<float>(dt) / d->stemFade : 1.0f;
        for (uint32_t i = 0; i < t->stemCount; ++i) {
            t->weights[i] += std::clamp(stemWeight(*d, i, t->stemCount) - t->weights[i], -step, step);
            ma_sound_set_volume(&t->stems[i], d->volume * t->weights[i] * t->heard * t->duck);
        }
        if (!t->graph) continue;
        for (auto& s : t->graph->stems) {
            const size_t item = s->index - std::min<size_t>(s->index, d->stems.size());
            const float own = s->index >= d->stems.size() && item < d->stemItems.size() ? d->stemItems[item].fade : -1.0f;
            const float most = own < 0.0f ? step : own > 0.0f ? static_cast<float>(dt) / own : 1e6f;
            s->gain += std::clamp(stemGain(*d, s->index) - s->gain, -most, most);
            ma_sound_set_volume(&s->sound, d->volume * s->gain * t->heard * t->duck);
        }
    }
    watchMusic();
    for (auto& t : tracks) { // what has stopped is freed a little after its end (the audio thread may still be mixing the last chunk)
        if (t->end != UINT64_MAX && frame > t->end + lookahead()) freeTrack(*t);
        else if (t->graph) freeStems(*t->graph, frame);
    }
    std::erase_if(tracks, [](const auto& t) { return t->freed; });
    if (!lists.empty()) std::erase_if(lists, [&](const MusicList& l) { return l.until <= frame; });
}

} // namespace mkaudio
