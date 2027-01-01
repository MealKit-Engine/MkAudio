// Tracks with a MusicProgram: which section plays when, the stems that are open for it, jumps. MusicGraph.cpp has the rules, without any sound.
// What comes next is decided kMusicAhead before its time, on the main thread. The audio thread only sees sounds that start and stop at an exact frame
#include "MixerImpl.h"

namespace mkaudio {
namespace {

constexpr float kPickFade = 0.01f; // seconds a stem takes to come or go when a group picks anew
constexpr float kLate = 0.01f;     // seconds a sound has to be ready before its time

} // namespace

// ---------------------------------------------------------------- Values
float Mixer::Impl::gameValue(const std::vector<ParamDef>& params, const std::string& param) const {
    const auto def = std::find_if(params.begin(), params.end(), [&](const ParamDef& p) { return p.name == param; });
    const bool declared = def != params.end();
    float value = declared ? startValue(*def) : 0.0f;
    for (const GivenParam& g : globals) {
        if (g.name != param) continue;
        float given = g.value;
        if ((g.state.empty() || (declared && stateValue(*def, g.state, given))) && std::isfinite(given)) value = given;
        break;
    }
    return declared ? std::clamp(value, std::min(def->min, def->max), std::max(def->min, def->max)) : value;
}

float Mixer::Impl::stemGain(const MusicDef& d, uint32_t index) const {
    if (index < d.stems.size()) return stemWeight(d, index, static_cast<uint32_t>(std::min<size_t>(d.stems.size(), kMusicStems)));
    const size_t item = index - d.stems.size();
    if (item >= d.stemItems.size()) return 0.0f;
    const StemDef& s = d.stemItems[item];
    float gain = s.volume;
    for (const CurveDef& c : d.curves)
        if (!c.points.empty() && c.target == s.name + ".volume") gain *= curveValue(c.points, musicValue(d, c.from));
    return std::max(gain, 0.0f);
}

// ---------------------------------------------------------------- Runs
const MusicRun& Mixer::Impl::runAt(const MusicState& g, uint64_t frame) {
    size_t i = g.runs.size() - 1;
    while (i > 0 && g.runs[i].start > frame) --i;
    return g.runs[i];
}

uint32_t Mixer::Impl::barsAt(const MusicState& g, const MusicRun& r, int64_t pos) {
    const TempoMap& tempo = g.program.tempo;
    return r.bars + (tempo.place(pos).bar - tempo.place(r.from).bar);
}

void Mixer::Impl::addRun(MusicState& g, uint64_t start, uint64_t left, uint32_t section, int64_t from) {
    MusicRun& last = g.runs.back();
    const int64_t pos = posIn(last, left);
    MusicRun next;
    next.start = start;
    next.from = next.looked = from;
    next.section = section;
    next.name = g.program.sections[section].name;
    // Bars go on counting. One that isn't full counts, unless the next section goes on inside of it
    next.bars = barsAt(g, last, pos) + (g.program.tempo.place(pos).beat > 0.0 && g.program.tempo.place(from).beat <= 0.0 ? 1u : 0u);
    last.end = left;
    g.runs.push_back(std::move(next));
}

// ---------------------------------------------------------------- Stems
bool Mixer::Impl::openStem(MusicTrack& t, const MusicDef& d, uint32_t index, uint64_t at, uint32_t section, int64_t from, uint64_t fade) {
    MusicState& g = *t.graph;
    while (g.stems.size() >= kMusicSounds) { // the oldest that goes anyway
        const auto oldest = std::find_if(g.stems.begin(), g.stems.end(), [](const auto& s) { return s->stop != UINT64_MAX; });
        if (oldest == g.stems.end()) return false;
        ma_sound_uninit(&(*oldest)->sound);
        g.stems.erase(oldest);
    }
    const ClipRef& clip = index < d.stems.size() ? d.stems[index] : d.stemItems[index - d.stems.size()].clip;
    auto s = std::make_unique<MusicStem>();
    uint64_t ahead = lookahead();
    for (int tries = 0;; ++tries) {
        const uint64_t frame = engineFrame();
        if (at < frame + frames(kLate)) { // too late: it joins in where it would be by then, in step with the others
            const uint64_t soon = frame + ahead;
            from += static_cast<int64_t>(soon - at);
            at = soon;
            tell("music " + d.name + ": a jump came late, there was a long time between two updates or a file took long to open");
            if (!g.program.follow(section, from)) return true; // this section is over by then
        }
        int64_t loopFrom = 0, loopTo = 0;
        const bool loop = g.program.region(section, loopFrom, loopTo);
        if (!openMusic(s->sound, d.name, clip, bus(t.bus), static_cast<uint64_t>(from), loop, static_cast<uint64_t>(loopFrom), static_cast<uint64_t>(loopTo), true)) return false;
        const uint64_t after = engineFrame(); // a device goes on while the file is opened
        if (at >= after + frames(kLate) || tries == 3) break;
        ma_sound_uninit(&s->sound); // once more, further on: a stream that seeks now wouldn't be in step
        ahead = lookahead() + (after - frame) * 2;
    }
    s->index = index;
    s->start = at;
    s->gain = stemGain(d, index);
    ma_sound_set_volume(&s->sound, d.volume * s->gain * t.heard * t.duck);
    ma_sound_set_start_time_in_pcm_frames(&s->sound, at);
    if (fade > 0) ma_sound_set_fade_start_in_pcm_frames(&s->sound, 0.0f, 1.0f, fade, at);
    if (fade > 0) s->risen = at + fade;
    ma_sound_start(&s->sound);
    g.stems.push_back(std::move(s));
    return true;
}

void Mixer::Impl::stopStem(MusicStem& s, uint64_t at, uint64_t fade) {
    if (at >= s.stop) return;
    s.stop = at;
    s.end = at + fade;
    s.held = false;
    if (at <= s.start) { // it never begins
        s.end = at;
        ma_sound_stop(&s.sound);
    } else {
        s.held = !fadeAway(s.sound, s.risen, at, fade);
    }
}

void Mixer::Impl::freeStems(MusicState& g, uint64_t frame) {
    std::erase_if(g.stems, [&](const auto& s) {
        if (s->end == UINT64_MAX || frame <= s->end + lookahead()) return false;
        ma_sound_uninit(&s->sound);
        return true;
    });
    while (g.runs.size() > 1 && g.runs[1].start <= frame) g.runs.erase(g.runs.begin()); // the listeners know about them
}

bool Mixer::Impl::startGraph(MusicTrack& t, const MusicDef& d, uint64_t at, int64_t from, uint64_t fade, const MusicState* as) {
    const int64_t length = musicLength(d);
    if (length <= 0) { // no file, or nothing in it: there is no time to put sections in
        for (const ClipRef& c : d.stems) log(LogLevel::Warn, "music " + d.name + ": cannot open stem " + c.name);
        for (const StemDef& s : d.stemItems) log(LogLevel::Warn, "music " + d.name + ": cannot open stem " + s.clip.name);
        return false;
    }
    auto graph = std::make_unique<MusicState>();
    MusicState& g = *graph;
    g.program = compileMusic(d, ma_engine_get_sample_rate(&engine), length, d.loop && t.playlist.empty());
    uint32_t section = g.program.at(from);
    if (!g.program.follow(section, from)) { // between two sections, or after the last one
        const MusicProgram::Section& s = g.program.sections[section];
        const bool on = s.way.kind == MusicWay::Kind::Jump;
        from = on ? s.way.land : s.to - 1;
        if (on) section = s.way.section;
    }
    MusicRun first;
    first.start = at;
    first.from = first.looked = from;
    first.section = section;
    first.name = g.program.sections[section].name;
    first.bars = g.program.tempo.place(from).bar;
    g.runs.push_back(std::move(first));
    if (as && as->picks.groups.size() == d.groups.size()) {
        g.picks = as->picks;
        g.picked = as->picked;
    } else {
        g.picked = pickStems(d, g.picks, musicRng, true);
    }
    t.graph = std::move(graph);
    t.finish = UINT64_MAX;
    const size_t count = std::min<size_t>(d.stems.size() + d.stemItems.size(), kMusicStems);
    uint32_t wanted = 0, open = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!(g.picked >> i & 1u)) continue;
        ++wanted;
        if (openStem(t, d, i, at, section, from, fade)) ++open;
    }
    return count > 0 && (open > 0 || wanted == 0); // a group may pick nothing
}

// ---------------------------------------------------------------- Where it goes
void Mixer::Impl::enterSection(MusicTrack& t, const MusicDef& d, uint64_t at, const MusicWay& way) {
    MusicState& g = *t.graph;
    addRun(g, at, at, way.section, way.land);
    if (std::none_of(d.groups.begin(), d.groups.end(), [](const StemGroupDef& s) { return !s.everyPlay; })) return;
    const uint32_t before = g.picked;
    g.picked = pickStems(d, g.picks, musicRng, false);
    const uint64_t fade = frames(kPickFade);
    for (const auto& s : g.stems)
        if (!(g.picked >> s->index & 1u)) stopStem(*s, at, fade);
    const size_t count = std::min<size_t>(d.stems.size() + d.stemItems.size(), kMusicStems);
    for (uint32_t i = 0; i < count; ++i)
        if ((g.picked & ~before) >> i & 1u) openStem(t, d, i, at, way.section, way.land, fade);
}

void Mixer::Impl::jumpMusic(MusicTrack& t, const MusicDef& d, uint64_t at, const MusicWay& way, const JumpDef* rule) {
    static const JumpDef usual;
    const JumpDef& j = rule ? *rule : usual;
    MusicState& g = *t.graph;
    const MusicRun& r = g.runs.back();
    const int64_t left = posIn(r, at);
    const int64_t land = j.keep ? g.program.keep(r.section, left, way.section) : way.land;
    g.fillAt = j.fill.event.empty() ? 0 : at;
    const uint64_t begin = playFill(j.fill, at, g.program.tempo.place(left).frames, g.fill), fade = frames(j.fade);
    for (const auto& s : g.stems) stopStem(*s, at, fade);
    addRun(g, begin, at, way.section, land);
    g.picked = pickStems(d, g.picks, musicRng, false);
    const size_t count = std::min<size_t>(d.stems.size() + d.stemItems.size(), kMusicStems);
    for (uint32_t i = 0; i < count; ++i)
        if (g.picked >> i & 1u) openStem(t, d, i, begin, way.section, land, fade);
}

void Mixer::Impl::finishGraph(MusicTrack& t, uint64_t at, uint64_t fade) {
    for (const auto& s : t.graph->stems) stopStem(*s, at, fade);
    t.graph->runs.back().end = at;
    t.finish = at;
}

void Mixer::Impl::runGraph(MusicTrack& t, const MusicDef& d) {
    MusicState& g = *t.graph;
    const uint64_t frame = engineFrame(), soon = frame + lookahead(), horizon = frame + frames(static_cast<float>(kMusicAhead));
    const MusicValue value = [&](const std::string& param) { return musicValue(d, param); };
    const auto lucky = [&](const JumpDef& j) { return j.chance >= 1.0f || musicRng.range(0.0f, 1.0f) < j.chance; };
    while (t.finish == UINT64_MAX) {
        MusicRun& r = g.runs.back();
        if (r.start > horizon) return;
        const MusicProgram::Section& s = g.program.sections[r.section];
        const MusicPoint point = nextPoint(g.program, d, r.section, r.looked);
        uint64_t at = r.start + static_cast<uint64_t>(std::max<int64_t>(point.at - r.from, 0));
        const JumpDef* rule = nullptr;
        for (const uint32_t k : s.jumps) {
            const JumpDef& j = d.jumps[k];
            if (j.at != "immediate" || r.start >= soon || at <= soon || rule) continue;
            if (std::find(r.missed.begin(), r.missed.end(), k) != r.missed.end() || !mkaudio::holds(d, j, value)) continue;
            if (lucky(j)) rule = &j;
            else r.missed.push_back(k); // once in each run
        }
        const bool now = rule != nullptr, ends = !now && point.at >= s.to;
        if (now) at = soon;
        if (at > horizon) return;
        const bool late = at < frame + frames(kLate);
        for (const uint32_t k : point.lines) {
            if (now) break;
            const JumpDef& j = d.jumps[k];
            if (ends && static_cast<int>(k) == s.line) break; // Section::way
            if (late && !ends && (j.at == "bar" || j.at == "beat")) continue; // the next one is as good
            if (!mkaudio::holds(d, j, value) || !lucky(j)) continue;
            rule = &j;
            break;
        }
        if (!rule && !ends) {
            r.looked = point.at;
            continue;
        }
        const MusicWay way = rule ? g.program.wayOf(s.way, rule->to) : s.way;
        if (!rule && s.line >= 0) rule = &d.jumps[static_cast<size_t>(s.line)];
        if (way.kind == MusicWay::Kind::Stop) {
            if (rule) {
                g.fillAt = rule->fill.event.empty() ? 0 : at;
                playFill(rule->fill, at, 0.0, g.fill);
            }
            finishGraph(t, at, rule ? frames(rule->fade) : 0);
        } else if (way.kind == MusicWay::Kind::Jump) {
            jumpMusic(t, d, at, way, rule);
        } else {
            enterSection(t, d, at, way);
        }
    }
}

void Mixer::Impl::undecide(MusicTrack& t, uint64_t from) {
    if (!t.graph) return;
    MusicState& g = *t.graph;
    if (g.fillAt > from) stop(g.fill, 0.0f);
    if (g.fillAt > from) g.fillAt = 0;
    bool undone = false;
    if (t.finish != UINT64_MAX && t.finish > from) {
        t.finish = UINT64_MAX;
        undone = true;
    }
    while (g.runs.size() > 1 && g.runs[g.runs.size() - 2].end > from) { // of a jump with a fill the end counts: that is when it is heard
        g.runs.pop_back();
        undone = true;
    }
    if (!undone) return;
    MusicRun& r = g.runs.back();
    r.end = UINT64_MAX;
    r.looked = posIn(r, from);
    std::erase_if(g.stems, [&](const auto& s) {
        if (s->start <= from || s->start <= r.start) return false;
        ma_sound_uninit(&s->sound);
        return true;
    });
    g.picked = 0;
    for (const auto& s : g.stems) {
        if (s->stop != UINT64_MAX && s->stop > from) {
            if (!std::exchange(s->held, false)) {
                ma_sound_reset_stop_time(&s->sound);
                ma_sound_reset_fade(&s->sound);
                s->risen = 0;
            }
            s->stop = s->end = UINT64_MAX;
        }
        if (s->stop == UINT64_MAX) g.picked |= 1u << s->index;
    }
}

uint64_t Mixer::Impl::foreseen(const MusicTrack& t, const MusicDef& d) const {
    const MusicRun& r = t.graph->runs.back();
    const MusicNext next = predict(t.graph->program, d, r.section, r.looked, [&](const std::string& param) { return musicValue(d, param); });
    return next.section == kNoSection ? r.start + static_cast<uint64_t>(std::max<int64_t>(next.at - r.from, 0)) : UINT64_MAX;
}

bool Mixer::Impl::musicGoTo(std::string_view section, Quantize at, bool keep) {
    MusicTrack* t = current();
    const MusicDef* d = t ? findMusic(t->name) : nullptr;
    if (!d || !t->graph) return false;
    const uint32_t target = t->graph->program.find(section);
    if (target == kNoSection) return false;
    const int64_t from = t->graph->program.sections[target].from;
    const uint64_t frame = engineFrame(), soon = frame + lookahead();
    if (t->start > frame) { // it hasn't begun: it begins there
        for (const auto& s : t->graph->stems) ma_sound_uninit(&s->sound);
        t->graph->stems.clear();
        return startGraph(*t, *d, t->start, from, frames(kPickFade), nullptr);
    }
    undecide(*t, soon);
    if (t->finish != UINT64_MAX) return false; // it is over
    JumpDef rule;
    rule.keep = keep;
    jumpMusic(*t, *d, std::max(boundary(*t, at), t->graph->runs.back().start), {MusicWay::Kind::Jump, target, from}, &rule);
    return true;
}

MusicInfo Mixer::Impl::sectionInfo(const MusicTrack& t, const MusicDef& d) const {
    const MusicState& g = *t.graph;
    const uint64_t frame = engineFrame();
    const double rate = ma_engine_get_sample_rate(&engine);
    const MusicRun& r = runAt(g, frame);
    const int64_t pos = posIn(r, frame);
    const TempoMap::Place place = g.program.tempo.place(pos);
    MusicInfo info;
    info.bpm = place.bpm;
    info.beatsPerBar = place.beats;
    info.bar = barsAt(g, r, pos);
    info.beat = static_cast<float>(place.beat);
    info.seconds = static_cast<double>(pos) / rate;
    info.length = static_cast<double>(g.program.length) / rate;
    info.section = r.name;
    if (d.sections.empty() || t.end != UINT64_MAX) return info;
    uint64_t next = t.finish;
    if (const auto after = static_cast<size_t>(&r - g.runs.data()) + 1; after < g.runs.size()) { // decided
        next = g.runs[after].start;
        info.nextSection = g.runs[after].name;
    } else if (next == UINT64_MAX) {
        const MusicNext due = predict(g.program, d, r.section, std::max(pos, r.looked), [&](const std::string& param) { return musicValue(d, param); });
        next = r.start + static_cast<uint64_t>(std::max<int64_t>(due.at - r.from, 0));
        if (due.section != kNoSection) info.nextSection = g.program.sections[due.section].name;
    }
    info.nextIn = next > frame ? static_cast<double>(next - frame) / rate : 0.0;
    return info;
}

} // namespace mkaudio
