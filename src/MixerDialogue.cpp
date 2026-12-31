// Dialogue: which line is said, whose turn it is, subtitles that change with the clip, how far a mouth is open
#include "MixerImpl.h"

#include "EventText.h"

#include <iterator>

namespace mkaudio {
namespace {

constexpr float kMouthRise = 0.02f, kMouthFall = 0.08f; // seconds from shut to open, and back
constexpr float kMouthTurn = 0.05f; // seconds from one vowel to the next

const GivenParam* givenParam(const std::vector<GivenParam>& params, std::string_view name) {
    for (const GivenParam& p : params)
        if (p.name == name) return &p;
    return nullptr;
}

bool compare(Compare op, float a, float b) {
    switch (op) {
    case Compare::Equal: return a == b;
    case Compare::NotEqual: return a != b;
    case Compare::Less: return a < b;
    case Compare::LessEqual: return a <= b;
    case Compare::Greater: return a > b;
    case Compare::GreaterEqual: return a >= b;
    }
    return false;
}

} // namespace

// ---------------------------------------------------------------- Which line
void Mixer::Impl::findDialogues() {
    dialogues.clear();
    speaks = false;
    for (uint32_t i = 0; i < events.size(); ++i) {
        const EventDef& d = events[i].def;
        speaks = speaks || d.mouth || !d.cues.empty();
        if (!events[i].old && !d.dialogue.empty()) dialogues[d.dialogue].push_back(i);
    }
}

std::string Mixer::Impl::speakerOf(const EventDef& d, const std::vector<GivenParam>& params) const {
    if (!d.speaker.empty()) return d.speaker;
    const GivenParam* const p = givenParam(params, "speaker");
    return p ? p->state : std::string();
}

bool Mixer::Impl::holds(const EventDef& d, const ConditionDef& c, const std::vector<GivenParam>& params) const {
    const uint32_t own = paramNamed(d, c.param);
    const auto number = [&](const std::string& word, float& out) { return parseFinite(word, out) || (own != kMissing && stateValue(d.params[own], word, out)); };
    float wanted = 0.0f;
    const bool known = number(c.value, wanted);
    const auto fits = [&](const GivenParam& p) {
        if (p.state.empty()) return known && compare(c.op, p.value, wanted);
        float plain = 0.0f, value = 0.0f;
        if (!parseFinite(c.value, plain) && (c.op == Compare::Equal || c.op == Compare::NotEqual)) return (p.state == c.value) == (c.op == Compare::Equal);
        return known && number(p.state, value) && compare(c.op, value, wanted);
    };
    if (const GivenParam* p = givenParam(params, c.param)) return fits(*p);
    if (own != kMissing) return known && compare(c.op, startValue(d.params[own]), wanted);
    const GivenParam* const all = givenParam(globals, c.param);
    return all && fits(*all);
}

const EventInfo* Mixer::Impl::chooseLine(const std::string& dialogue, const std::vector<GivenParam>& params) {
    const auto at = dialogues.find(dialogue);
    if (at == dialogues.end()) return nullptr;
    const GivenParam* const given = givenParam(params, "speaker");
    const std::string who = given ? given->state : std::string();
    std::vector<uint32_t> best;
    size_t most = 0;
    for (const uint32_t i : at->second) {
        const EventDef& d = events[i].def;
        if (!d.speaker.empty() && !who.empty() && d.speaker != who) continue;
        if (!std::all_of(d.conditions.begin(), d.conditions.end(), [&](const ConditionDef& c) { return holds(d, c, params); })) continue;
        const size_t count = d.conditions.size() + (d.speaker.empty() ? 0u : 1u);
        if (count > most) best.clear();
        most = std::max(most, count);
        if (count == most) best.push_back(i);
    }
    if (best.empty()) return nullptr;
    const std::string deck = dialogue + '\n' + who;
    std::string& last = lastSaid[deck];
    if (best.size() == 1) {
        last = events[best[0]].def.name;
        return &events[best[0]];
    }
    std::vector<std::string>& left = decks[deck];
    const auto fits = [&](const std::string& name) { return std::any_of(best.begin(), best.end(), [&](uint32_t i) { return events[i].def.name == name; }); };
    auto next = std::find_if(left.rbegin(), left.rend(), fits);
    if (next == left.rend()) { // all of them were said: once more, in a new order that doesn't begin with the last one
        const size_t from = left.size();
        for (const uint32_t i : best) left.push_back(events[i].def.name);
        for (size_t i = best.size() - 1; i > 0; --i) std::swap(left[from + i], left[from + rng.below(static_cast<uint32_t>(i + 1))]);
        if (left.back() == last) std::swap(left.back(), left[from + rng.below(static_cast<uint32_t>(best.size() - 1))]);
        next = left.rbegin();
    }
    last = *next;
    left.erase(std::next(next).base());
    return find(last);
}

void Mixer::Impl::say(std::string_view name, bool spatial, Vec3 position, std::initializer_list<Param> params) {
    if (!ready) return;
    Line l;
    l.said = std::string(name);
    l.spatial = spatial;
    l.position = position;
    l.asked = time;
    for (const Param& p : params) l.params.push_back({p.name, p.value, p.state ? p.state : ""});
    const EventInfo* e = find(name);
    if (!e && !dialogues.contains(l.said)) {
        cull(l.said, "missing event");
        return;
    }
    const std::string who = e ? std::string() : speakerOf({}, l.params);
    for (const Line& other : lines) // already waits
        if (e ? other.event == name : other.said == name && (who.empty() || other.speaker == who)) return;
    if (!e && !(e = chooseLine(l.said, l.params))) {
        cull(l.said, "no line fits");
        return;
    }
    l.event = e->def.name;
    l.priority = e->def.priority;
    l.dialogue = e->def.dialogue;
    l.speaker = speakerOf(e->def, l.params);
    lines.push_back(std::move(l));
}

// ---------------------------------------------------------------- Whose turn it is
size_t Mixer::Impl::nextLine() const {
    size_t best = 0;
    for (size_t i = 1; i < lines.size(); ++i)
        if (lines[i].priority > lines[best].priority) best = i;
    return best;
}

void Mixer::Impl::stopLine(float fadeSeconds) {
    if (const Voice* v = voiceOf(line)) {
        const EventDef& d = events[v->event].def;
        const std::string& key = d.cues.empty() ? d.subtitle : v->cueKey;
        std::erase_if(subtitles, [&](const Subtitle& s) { return !key.empty() && s.key == key; });
    }
    stop(line, fadeSeconds);
    line = {};
}

void Mixer::Impl::updateLines() {
    for (size_t i = 0; i < lines.size();) {
        const EventInfo* e = find(lines[i].event);
        if (e && time - lines[i].asked <= static_cast<double>(e->def.lineWait)) {
            ++i;
            continue;
        }
        cull(lines[i].event, e ? "line waited too long" : "missing event");
        lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(i));
    }
    const Voice* now = voiceOf(line);
    if (line.valid() && !now) { // ended
        line = {};
        lineFree = time + kLineGap;
    }
    if (lines.empty()) return;
    const size_t next = nextLine();
    if (now) {
        if (lines[next].priority <= linePriority) return;
        cull(now->eventName, "line interrupted");
        stopLine(0.1f);
    } else if (time < lineFree) {
        return;
    }
    const Line l = std::move(lines[next]);
    lines.erase(lines.begin() + static_cast<std::ptrdiff_t>(next));
    std::vector<Param> params;
    for (const GivenParam& p : l.params) params.push_back({p.name.c_str(), p.value, p.state.empty() ? nullptr : p.state.c_str()});
    line = request(l.event, l.spatial, l.position, params.data(), params.size());
    linePriority = l.priority;
    lineStarted = true;
}

void Mixer::Impl::timeLineSubtitle() {
    if (!std::exchange(lineStarted, false)) return;
    Voice* v = voiceOf(line);
    if (!v || !v->real || (v->live && !v->live->timeline && v->live->mixed == 0)) return;
    const EventDef& d = events[v->event].def;
    if (!d.cues.empty()) return; // showCue() does it
    float seconds = 0.0f;
    if (v->live && v->live->timeline) {
        const Timeline& t = *v->live->timeline;
        if (d.subtitle.empty() || loops(*v) || t.length <= 0.0) return;
        seconds = static_cast<float>(static_cast<double>(t.origin - static_cast<int64_t>(engineFrame())) / t.rate + t.length);
        for (Subtitle& s : subtitles)
            if (s.key == d.subtitle) s.secondsLeft = seconds;
        return;
    }
    const ma_sound* sound = v->live ? &v->live->parts[0]->layer.sound : &v->layers[0].sound;
    if (d.subtitle.empty() || loops(*v) || ma_sound_get_length_in_seconds(sound, &seconds) != MA_SUCCESS || seconds <= 0.0f) return;
    seconds /= std::max(ma_sound_get_pitch(sound), 0.01f);
    if (const uint64_t frame = engineFrame(); v->startAt > frame) seconds += static_cast<float>(v->startAt - frame) / static_cast<float>(ma_engine_get_sample_rate(&engine));
    for (Subtitle& s : subtitles)
        if (s.key == d.subtitle) s.secondsLeft = seconds;
}

// ---------------------------------------------------------------- Another language
void Mixer::Impl::dropOld() {
    std::vector<bool> used(events.size(), false);
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (voices[i].used) used[voices[i].event] = true;
    bool dropped = false;
    for (size_t i = 0; i < events.size(); ++i) {
        if (!events[i].old || used[i] || events[i].def.name.empty()) continue;
        events[i] = EventInfo{}; // its place stays until the next setEvents: voices know events by number
        events[i].old = true;
        --oldEvents;
        dropped = true;
    }
    if (dropped) freeUnused();
}

// ---------------------------------------------------------------- Later subtitles, and the mouth
bool Mixer::Impl::spokenPlace(const Voice& v, SpokenPlace& out) {
    const EventInfo& e = events[v.event];
    const double rate = ma_engine_get_sample_rate(&engine);
    const uint64_t frame = v.paused ? v.pausedAt : engineFrame();
    out = {};
    if (v.live && v.live->timeline) {
        const Timeline& t = *v.live->timeline;
        out.end = t.length;
        if (!t.placed) return true;
        const auto now = static_cast<int64_t>(frame);
        out.at = headSeconds(t, loops(v), now);
        out.wait = static_cast<double>(std::max<int64_t>(t.origin - now, 0)) / t.rate;
        return true;
    }
    if (v.startAt > frame) out.wait = static_cast<double>(v.startAt - frame) / rate;
    const ma_sound* sound = nullptr;
    if (v.live) { // the first clip, as for markers
        if (v.live->picks.empty()) return false;
        const Instance::Pick& p = v.live->picks.front();
        if (const Program::Child& c = e.program->holders[p.holder].children[p.child]; pickClip(e, p) == kMissing && !c.synth) return false;
        out.at = p.cursor;
        out.end = playedOf(e, p);
        out.speed = static_cast<double>(pitchOf(v, e.def) * p.pitch);
        for (size_t i = 0; i < v.live->mixed; ++i)
            if (v.live->parts[i]->pick == 0) sound = &v.live->parts[i]->layer.sound;
    } else {
        const uint32_t clip = spokenClip(v);
        if (clip == kMissing) return false;
        out.at = loops(v) ? v.virtualCursor : v.from;
        out.end = static_cast<double>(clipFrames(clip)) / rate;
        out.speed = static_cast<double>(pitchOf(v, e.def));
        if (v.real && v.layerCount > 0) sound = &v.layers[0].sound;
    }
    out.speed = std::max(out.speed, 0.01);
    if (ma_uint64 cursor = 0; sound && ma_sound_get_cursor_in_pcm_frames(sound, &cursor) == MA_SUCCESS) out.at = static_cast<double>(cursor) / rate;
    if (loops(v) && out.end > 0.0) out.at = std::fmod(out.at, out.end);
    return true;
}

uint32_t Mixer::Impl::spokenClip(const Voice& v) const {
    const EventInfo& e = events[v.event];
    if (v.live) {
        if (v.live->picks.empty()) return kMissing;
        const Instance::Pick& p = v.live->picks.front();
        return pickClip(e, p);
    }
    if (v.given != kMissing) return v.given;
    if (!together(e.def.container)) return e.clips.empty() ? kMissing : e.clips[v.clip % e.clips.size()];
    for (size_t i = 0; i < e.clips.size() && i < kMaxLayers; ++i)
        if (e.clips[i] != kMissing) return e.clips[i];
    return kMissing;
}

void Mixer::Impl::showCue(Voice& v) {
    SpokenPlace place;
    if (v.waiting || v.fading || !spokenPlace(v, place)) return;
    if (!v.asked) {
        const uint32_t clip = spokenClip(v);
        v.spoken = desc.languageOf && clip != kMissing ? desc.languageOf(clips[clip]->file) : std::string();
        if (v.spoken.empty()) v.spoken = language;
        v.asked = clip != kMissing;
    }
    const EventDef& d = events[v.event].def;
    const bool own = std::any_of(d.cues.begin(), d.cues.end(), [&](const Cue& c) { return !c.language.empty() && c.language == v.spoken; });
    const std::string* key = &d.subtitle;
    double since = 0.0, until = place.end;
    for (const Cue& c : d.cues) {
        if (own ? c.language != v.spoken : !c.language.empty()) continue;
        const auto at = static_cast<double>(c.seconds);
        if (at > place.at) {
            until = until > 0.0 ? std::min(until, at) : at;
        } else if (at >= since) {
            since = at;
            key = &c.key;
        }
    }
    static const std::string none;
    if (*key == "-") key = &none;
    const float left = until > 0.0 ? static_cast<float>((until - place.at) / place.speed + place.wait) : d.subtitleSeconds;
    if (left <= 0.0f) return; // its last moment
    const auto shown = [&](const std::string& k) { return std::find_if(subtitles.begin(), subtitles.end(), [&](const Subtitle& s) { return s.key == k; }); };
    const auto longer = [&](const Subtitle& s) { return time + static_cast<double>(s.secondsLeft) > v.cueUntil + 0.01; }; // another sound shows it too
    if (*key != v.cueKey) {
        if (const auto old = shown(v.cueKey); old != subtitles.end() && !longer(*old)) subtitles.erase(old);
        v.cueKey = *key;
        v.cueUntil = 0.0;
    }
    if (key->empty()) return;
    if (const auto now = shown(*key); now == subtitles.end()) subtitles.push_back({*key, left, speakerOf(d, v.params)});
    else now->secondsLeft = longer(*now) ? std::max(now->secondsLeft, left) : left;
    v.cueUntil = time + static_cast<double>(left);
}

void Mixer::Impl::moveMouth(Voice& v, float dt) {
    if (!v.real || v.paused || v.waiting) {
        v.mouth = 0.0f;
        return;
    }
    float level = 0.0f;
    const Slice* loudest = nullptr;
    const auto hear = [&](const Slice& s) {
        const float l = s.level.load(std::memory_order_relaxed);
        if (l > level) level = l, loudest = &s;
    };
    if (v.live)
        for (size_t i = 0; i < v.live->mixed; ++i) hear(v.live->parts[i]->slice);
    else
        for (uint32_t i = 0; i < v.layerCount; ++i)
            if (v.layers[i].measured) hear(*v.layers[i].measured);
    if (loudest) { // it keeps its shape while it shuts
        std::array<float, kVowels> now;
        float sum = 0.0f;
        for (size_t i = 0; i < kVowels; ++i) sum += now[i] = loudest->vowels[i].load(std::memory_order_relaxed);
        const float turn = v.mouth > 0.0f ? std::min(dt / kMouthTurn, 1.0f) : 1.0f;
        for (size_t i = 0; sum > 0.0f && i < kVowels; ++i) v.vowels[i] += (now[i] / sum - v.vowels[i]) * turn;
    }
    v.mouth += std::clamp(level - v.mouth, -dt / kMouthFall, dt / kMouthRise);
}

void Mixer::Impl::talk(double dt) {
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (!v.used || v.pending) continue;
        const EventDef& d = events[v.event].def;
        if (!d.cues.empty()) showCue(v);
        if (d.mouth) moveMouth(v, static_cast<float>(dt));
    }
}

// ---------------------------------------------------------------- Mixer
void Mixer::say(std::string_view event, Vec3 position, std::initializer_list<Param> params) { m->say(event, true, position, params); }

void Mixer::say2D(std::string_view event, std::initializer_list<Param> params) { m->say(event, false, {}, params); }

void Mixer::stopLines(float fadeSeconds) {
    m->lines.clear();
    m->stopLine(fadeSeconds);
}

void Mixer::lines(std::vector<LineInfo>& out) const {
    out.clear();
    if (const Voice* v = m->voiceOf(m->line)) out.push_back({v->eventName, true, m->linePriority, 0.0f, m->events[v->event].def.dialogue, m->speakerOf(m->events[v->event].def, v->params)});
    const size_t first = out.size();
    for (const Line& l : m->lines) out.push_back({l.event, false, l.priority, static_cast<float>(m->time - l.asked), l.dialogue, l.speaker});
    std::stable_sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end(), [](const LineInfo& a, const LineInfo& b) { return a.priority > b.priority; });
}

void Mixer::setLanguage(std::string_view language) { m->language = std::string(language); }

float Mixer::mouth(Handle h) const {
    const Voice* const v = m->voiceOf(h);
    return v && !v->pending && m->events[v->event].def.mouth ? v->mouth : 0.0f;
}

float Mixer::mouthOf(std::string_view speaker) const {
    float open = 0.0f;
    for (uint32_t i = 0; m->ready && m->speaks && !speaker.empty() && i < kVoiceSlots; ++i) {
        const Voice& v = m->voices[i];
        if (!v.used || v.pending || !m->events[v.event].def.mouth) continue;
        if (m->speakerOf(m->events[v.event].def, v.params) == speaker) open = std::max(open, v.mouth);
    }
    return open;
}

namespace {
MouthShape shapeOf(const Voice& v) {
    MouthShape s;
    s.open = v.mouth;
    s.a = v.vowels[0] * v.mouth, s.i = v.vowels[1] * v.mouth, s.u = v.vowels[2] * v.mouth, s.e = v.vowels[3] * v.mouth, s.o = v.vowels[4] * v.mouth;
    return s;
}
} // namespace

MouthShape Mixer::mouthShape(Handle h) const {
    const Voice* const v = m->voiceOf(h);
    return v && !v->pending && m->events[v->event].def.mouth ? shapeOf(*v) : MouthShape{};
}

MouthShape Mixer::mouthShapeOf(std::string_view speaker) const {
    MouthShape shape;
    for (uint32_t i = 0; m->ready && m->speaks && !speaker.empty() && i < kVoiceSlots; ++i) {
        const Voice& v = m->voices[i];
        if (!v.used || v.pending || !m->events[v.event].def.mouth || v.mouth <= shape.open) continue;
        if (m->speakerOf(m->events[v.event].def, v.params) == speaker) shape = shapeOf(v);
    }
    return shape;
}

} // namespace mkaudio
