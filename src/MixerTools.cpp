// What only tools ask for: mute and solo, the spectrum of a bus, clips that changed on the disk
#include "MixerImpl.h"

#include "Fft.h"

#include <cstring>

namespace mkaudio {
namespace {

constexpr float kAuditionEase = 0.05f; // seconds a sound takes to go silent and back

uint32_t u32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | static_cast<uint32_t>(p[1]) << 8 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[3]) << 24; }

// An OGG that isn't written to its end: a page isn't whole, or no last page came for a stream that began. Other bytes after the last page don't matter
// (tags of old tools), and a second stream after the first (a chain) needs a last page of its own
bool oggCutOff(const std::vector<uint8_t>& bytes) {
    std::unordered_set<uint32_t> open; // serial numbers of streams without their last page
    size_t at = 0;
    bool any = false;
    while (at < bytes.size()) {
        const uint8_t* const page = bytes.data() + at;
        const size_t left = bytes.size() - at;
        if (std::memcmp(page, "OggS", std::min<size_t>(left, 4)) != 0) return !any || !open.empty();
        if (left < 27 || left < 27u + page[26]) return true;
        size_t size = 27u + page[26];
        for (size_t i = 0; i < page[26]; ++i) size += page[27 + i];
        if (left < size) return true;
        const uint32_t serial = u32(page + 14);
        any = true;
        if (page[5] & 4) open.erase(serial);
        else open.insert(serial);
        at += size;
    }
    return !any || !open.empty();
}

// A sound file with a part still to come: a decoder takes what is there
bool cutOff(const std::vector<uint8_t>& bytes) {
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "OggS", 4) == 0) return oggCutOff(bytes);
    if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) != 0) return false;
    for (uint64_t at = 12; at + 8 <= bytes.size();) {
        const uint64_t size = u32(bytes.data() + at + 4);
        if (std::memcmp(bytes.data() + at, "data", 4) == 0) return size != 0xFFFFFFFFu && at + 8 + size > bytes.size(); // all ones: written to a pipe, up to the end
        at += 8 + size + (size & 1);
    }
    return true;
}

// Reads and decodes all of a file by itself. length: its frames at `rate`. false: it isn't a sound, or a part of it is still missing
bool decodes(const std::vector<uint8_t>& bytes, uint32_t rate, uint64_t& length) {
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, 0);
    ma_decoder decoder;
    if (bytes.empty() || cutOff(bytes) || ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder) != MA_SUCCESS) return false;
    ma_uint64 said = 0, frames = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &said) != MA_SUCCESS) said = 0;
    if (said > 0) {
        std::vector<float> buffer(4096u * decoder.outputChannels);
        for (;;) {
            ma_uint64 got = 0;
            const ma_result r = ma_decoder_read_pcm_frames(&decoder, buffer.data(), 4096, &got);
            frames += got;
            if (r != MA_SUCCESS || got == 0) break;
        }
        length = static_cast<uint64_t>(static_cast<double>(frames) * rate / std::max(decoder.outputSampleRate, 1u));
    }
    ma_decoder_uninit(&decoder);
    return frames > 0 && frames >= said;
}

} // namespace

// ---------------------------------------------------------------- Mute and solo
void Mixer::Impl::findWays() {
    const bool solo = soloing();
    for (auto& b : buses) b->under = b->leads = b->behind = b->fed = false;
    for (uint32_t i = 0; solo && i < buses.size(); ++i)
        for (uint32_t p = i;; p = buses[p]->parent) {
            buses[i]->under = buses[i]->under || soloBuses.contains(buses[p]->name);
            if (p == 0) break;
        }
    for (auto& b : buses) b->leads = b->behind = b->under;
    for (const EventInfo& e : events) {
        const bool own = solo && (e.def.name == kAuditionEvent || soloEvents.contains(e.def.name) || buses[e.bus]->under);
        if (own) buses[e.bus]->behind = true;
        for (const uint32_t to : e.sendTo) {
            buses[to]->fed = true;
            if (own) buses[to]->behind = true;
        }
    }
    for (bool more = true; more;) { // along the parents and sends, which lead in no circle
        more = false;
        const auto pass = [&](bool from, bool& to) {
            if (!from || to) return;
            to = more = true;
        };
        for (auto& b : buses) {
            const auto way = [&](Bus& to, bool send) {
                pass(send, to.fed);
                pass(b->fed, to.fed);
                pass(to.leads, b->leads);
                pass(b->behind, to.behind);
            };
            if (b != buses[0]) way(*buses[b->parent], false);
            for (size_t s = 0; s < b->sendOut.size(); ++s)
                if (b->sendOut[s]) way(*buses[b->sendTo[s]], true);
        }
    }
    for (auto& b : buses) writeSends(*b);
}

bool Mixer::Impl::heard(const EventInfo* event, uint32_t bus) const {
    if (event && event->def.name == kAuditionEvent) return true; // someone wants to hear just this file
    if (event && muteEvents.contains(event->def.name)) return false;
    for (uint32_t b = bus;; b = buses[b]->parent) {
        if (muteBuses.contains(buses[b]->name)) return false;
        if (b == 0) break;
    }
    if (!soloing() || buses[bus]->leads) return true;
    return event && (soloEvents.contains(event->def.name) || std::any_of(event->sendTo.begin(), event->sendTo.end(), [&](uint32_t to) { return buses[to]->leads; }));
}

void Mixer::Impl::audition(double dt) {
    const float step = static_cast<float>(dt) / kAuditionEase;
    bool all = true;
    const auto ease = [&](float& now, bool on) {
        now = std::clamp(now + (on ? step : -step), 0.0f, 1.0f);
        all = all && now == 1.0f;
    };
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (!v.used) continue;
        const EventInfo& e = events[v.event];
        const bool on = heard(&e, e.bus);
        v.onlySends = sendsOnly(e);
        if (v.pending) v.heard = on ? 1.0f : 0.0f;
        ease(v.heard, on);
    }
    for (auto& t : tracks) ease(t->heard, heard(nullptr, bus(t->bus)));
    for (auto& s : streams) {
        ease(s->heard, heard(nullptr, s->bus));
        ma_sound_set_volume(&s->sound, s->heard);
    }
    for (auto& b : buses) ease(b->audition, !(b->fed && muteBuses.contains(b->name))); // updateMix sets it
    auditioning = silences() || !all;
}

void Mixer::setAudition(const Audition& a) {
    const auto set = [](const std::vector<std::string>& names) { return std::unordered_set<std::string>(names.begin(), names.end()); };
    m->muteEvents = set(a.muteEvents);
    m->soloEvents = set(a.soloEvents);
    m->muteBuses = set(a.muteBuses);
    m->soloBuses = set(a.soloBuses);
    m->auditioning = m->auditioning || m->silences();
    m->findWays();
}

// ---------------------------------------------------------------- Spectrum
void Mixer::setSpectrum(std::string_view bus) {
    if (!m->ready) return;
    uint32_t to = kMissing;
    for (uint32_t i = 0; i < m->buses.size() && !bus.empty(); ++i)
        if (m->buses[i]->name == bus) to = i;
    if (m->tap && m->buses[m->tap->bus]->fx.spectrum.load(std::memory_order_relaxed)) {
        if (m->tap->bus == to) return;
        m->buses[m->tap->bus]->fx.spectrum.store(nullptr, std::memory_order_release); // the tap stays: the audio thread may still write to it
    }
    if (to == kMissing) return;
    if (!m->tap) m->tap = std::make_unique<SpectrumTap>();
    m->tap->bus = to;
    m->tap->start = m->tap->written.load(std::memory_order_acquire) + SpectrumTap::kSize / 4; // after what the other bus still writes
    m->buses[to]->fx.spectrum.store(m->tap.get(), std::memory_order_release);
}

bool Mixer::spectrum(uint32_t bands, std::vector<float>& db) const {
    constexpr uint32_t kSize = SpectrumTap::kSize, kRing = SpectrumTap::kRing;
    db.clear();
    if (!m->ready || !m->tap || bands == 0) return false;
    const SpectrumTap& tap = *m->tap;
    if (!m->buses[tap.bus]->fx.spectrum.load(std::memory_order_relaxed)) return false;
    static const Fft fft(kSize);
    static const std::vector<float> window = [] { // Hann
        std::vector<float> w(kSize);
        for (uint32_t i = 0; i < kSize; ++i) w[i] = static_cast<float>(0.5 - 0.5 * std::cos(6.283185307179586 * i / kSize));
        return w;
    }();
    std::vector<float> re(kSize), im(kSize, 0.0f);
    bool whole = false;
    for (int tries = 0; tries < 2 && !whole; ++tries) {
        const uint64_t end = tap.written.load(std::memory_order_acquire);
        if (end < tap.start + kSize) return false;
        for (uint32_t i = 0; i < kSize; ++i) re[i] = tap.ring[(end - kSize + i) % kRing].load(std::memory_order_acquire) * window[i];
        whole = tap.written.load(std::memory_order_acquire) - end <= (kRing - kSize) / 2; // the rest is for the chunk that is being written
    }
    if (!whole) return false;
    fft.run(re.data(), im.data());
    const auto level = [&](size_t bin) { // a full sine is 0 dB. The window adds up to half its size
        return 20.0 * std::log10(std::max(static_cast<double>(std::hypot(re[bin], im[bin])) * 4.0 / kSize, 1e-6));
    };
    const double bin = static_cast<double>(ma_engine_get_sample_rate(&m->engine)) / kSize, last = kSize / 2 - 1;
    db.reserve(bands);
    for (uint32_t b = 0; b < bands; ++b) {
        const double from = 20.0 * std::pow(1000.0, static_cast<double>(b) / bands) / bin, to = 20.0 * std::pow(1000.0, static_cast<double>(b + 1) / bands) / bin;
        double value = -120.0;
        if (std::ceil(from) < to) {
            for (double k = std::ceil(from); k < to && k <= last; ++k) value = std::max(value, level(static_cast<size_t>(k)));
        } else if (const double at = std::sqrt(from * to); at + 1.0 <= last) { // narrower than the bins
            const double k = std::floor(at);
            const double a = level(static_cast<size_t>(k));
            value = a + (level(static_cast<size_t>(k) + 1) - a) * (at - k);
        }
        db.push_back(static_cast<float>(value));
    }
    return true;
}

// ---------------------------------------------------------------- A clip that changed on the disk
bool Mixer::Impl::letGo(Voice& v, uint32_t clip) {
    EventInfo& e = events[v.event];
    if (!v.used || v.pending || v.waiting) return false;
    if (v.live) {
        Instance& live = *v.live;
        const auto uses = [&](const Instance::Pick& p) { return e.program->holders[p.holder].children[p.child].clip == clip; };
        if (std::none_of(live.picks.begin(), live.picks.end(), uses)) return false;
        if (live.timeline) {
            count(v, static_cast<int64_t>(v.paused ? v.pausedAt : engineFrame()));
            for (size_t i = 0; i < live.mixed;) { // the others play on
                PartVoice& part = *live.parts[i];
                Instance::Pick& p = live.picks[part.pick];
                if (!uses(p)) {
                    ++i;
                    continue;
                }
                p.done = p.done || (!p.loop && ma_sound_at_end(&part.layer.sound));
                p.open = false;
                closeLayer(part.layer);
                closeSlice(part.slice);
                std::swap(live.parts[i], live.parts[--live.mixed]);
            }
        }
    } else {
        const bool plays = together(e.def.container) ? std::find(e.clips.begin(), e.clips.end(), clip) != e.clips.end() : !e.clips.empty() && e.clips[v.clip % e.clips.size()] == clip;
        if (!plays) return false;
    }
    if (v.eventName == kAuditionEvent) {
        endVoice(v, EndReason::Stopped);
        return false;
    }
    if ((noticeMask & kVoiceNotices) != 0) watch(v, engineFrame());
    if (v.marks.state == MarkClock::State::Runs) v.marks.state = MarkClock::State::Lost;
    const bool real = v.real;
    if (!v.live || !v.live->timeline) {
        if (finished(v)) {
            if (repeats(e.def)) rest(v);
            else endVoice(v, v.fading ? EndReason::Stopped : EndReason::Finished);
            return false;
        }
        if (v.real) {
            keepPlace(v);
            unrealize(v);
            v.from = v.virtualCursor; // where a sound that plays once goes on
        } else if (const double whole = static_cast<double>(clipFrames(clip)) / ma_engine_get_sample_rate(&engine); !v.live && e.def.loop && whole > 0.0) {
            v.virtualCursor = std::fmod(v.virtualCursor, whole);
        }
    }
    if (v.live)
        for (Instance::Pick& p : v.live->picks) turn(e, p);
    return real;
}

void Mixer::Impl::restartMusic(const std::string& file, uint64_t length) {
    watchMusic();
    std::vector<MusicTrack*> with;
    for (const auto& t : tracks) {
        const MusicDef* d = findMusic(t->name);
        if (d && t->end == UINT64_MAX && std::any_of(d->stems.begin(), d->stems.end(), [&](const ClipRef& c) { return c.file == file; })) with.push_back(t.get());
    }
    for (MusicTrack* t : with) {
        const MusicDef& d = *findMusic(t->name);
        const uint64_t frame = engineFrame();
        const bool begun = t->start <= frame;
        uint64_t at = t->start, from = t->from;
        if (begun) { // the old one plays until the new one takes over
            ma_uint64 was = 0;
            ma_sound_get_length_in_pcm_frames(&t->stems[0], &was);
            at = frame + lookahead();
            from = musicFrame(d, t->from + (at - t->start), was);
        }
        from = d.loop ? musicFrame(d, from, length) : std::min(from, length - 1);
        if (!startTrack(d, at, from, !begun)) continue;
        MusicTrack& now = *tracks.back();
        now.origin = t->origin;
        now.heard = t->heard;
        now.told = begun; // for the listeners it is still the same one
        now.over = t->over;
        t->goesOn = true;
        if (now.stemCount == t->stemCount) std::copy(t->weights, t->weights + t->stemCount, now.weights);
        for (uint32_t i = 0; i < now.stemCount; ++i) ma_sound_set_volume(&now.stems[i], d.volume * now.weights[i] * now.heard);
        if (begun) stopTrack(*t, at, 0);
        else freeTrack(*t);
    }
    std::erase_if(tracks, [](const auto& t) { return t->stemCount == 0; });
}

bool Mixer::Impl::reload(const std::string& file) {
    vfs.held.erase(file);
    if (tooBig(file)) return false;
    // Read once. miniaudio only ever sees these bytes: a file that is still being written would leave it reading freed memory (openable)
    FileStamp stamp;
    std::vector<uint8_t> bytes;
    if ((!desc.readFile && !diskStamp(file, stamp)) || !readWhole(file, bytes)) return false;
    uint64_t length = 0;
    if (!decodes(bytes, ma_engine_get_sample_rate(&engine), length) || length == 0) return false;
    const FileBytes held = std::make_shared<const std::vector<uint8_t>>(std::move(bytes));
    vfs.kept = {file, held};
    const bool good = opens(file);
    vfs.kept = {};
    if (!good) return false;
    files.erase(file);
    if (inWhole()) { // sounds that open it from now on share the new one
        for (StreamedFile& s : streamed)
            if (s.path == file) s.path.clear();
        streamed.push_back({file, stamp, held});
    }

    if (const auto known = clipOf.find(file); known != clipOf.end()) {
        const uint32_t clip = known->second;
        Clip& c = *clips[clip];
        const auto uses = [&](const EventInfo& e) {
            bool found = false;
            eachClip(e, [&](uint32_t other) { found = found || other == clip; });
            return found;
        };
        std::vector<Voice*> again;
        for (uint32_t i = 0; i < kVoiceSlots; ++i)
            if (letGo(voices[i], clip)) again.push_back(&voices[i]);
        if (c.decoded) { // nobody holds the old one now, so miniaudio reads it anew
            ma_sound_uninit(&c.source);
            c.decoded = false;
            clipBytes -= c.bytes;
            c.bytes = 0;
        }
        c.length = -1;
        vfs.held[file] = held;
        bool memory = false;
        for (EventInfo& e : events) {
            if (!uses(e)) continue;
            memory = memory || inMemory(e.def);
            e.length = -1.0;
        }
        if (memory) decode(c);
        for (uint32_t i = 0; i < kVoiceSlots; ++i) { // their times may be others now
            Voice& v = voices[i];
            if (!v.used || v.pending || !v.live || !v.live->timeline || !uses(events[v.event])) continue;
            keepTimeline(v);
            for (size_t k = 0; k < v.live->mixed; ++k) schedule(v, *v.live->parts[k]);
        }
        for (Voice* v : again) {
            if (v->paused && v->live && v->live->timeline) continue; // it opens them when it goes on
            if (!realize(*v, loops(*v) ? v->virtualCursor : v->from) || !v->paused) continue; // failed: the next update says so
            eachLayer(*v, [](Layer& l) { ma_sound_stop(&l.sound); });
        }
    }
    vfs.held[file] = held;
    reloadImpulse(file); // also one that couldn't be read before
    restartMusic(file, length);
    return true;
}

bool Mixer::reloadClip(const std::string& file) { return m->ready && !file.empty() && m->reload(file); }

} // namespace mkaudio
