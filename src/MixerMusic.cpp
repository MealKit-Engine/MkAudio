// Interactive music: tracks, transitions, stems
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
    if (at == Quantize::Immediate || !d) return soon;
    const int64_t after = static_cast<int64_t>(soon) - t.origin;
    if (after <= 0) return static_cast<uint64_t>(t.origin);
    const double unit = beatFrames(*d) * (at == Quantize::Bar ? std::max(d->beatsPerBar, 1u) : 1u);
    const double n = std::ceil(static_cast<double>(after) / unit);
    return static_cast<uint64_t>(t.origin + std::llround(n * unit));
}

float Mixer::Impl::stemWeight(const MusicDef& d, uint32_t stem, uint32_t count) const {
    if (stem == 0 || d.stemParam.empty() || count < 2) return 1.0f;
    float p = d.paramMin;
    for (const GivenParam& g : globals)
        if (g.name == d.stemParam && g.state.empty()) p = g.value; // a state is a name only events know
    const float range = d.paramMax - d.paramMin;
    const float t = range != 0.0f ? std::clamp((p - d.paramMin) / range, 0.0f, 1.0f) : 0.0f;
    return std::clamp(t * static_cast<float>(count - 1) - static_cast<float>(stem - 1), 0.0f, 1.0f);
}

void Mixer::Impl::stopTrack(MusicTrack& t, uint64_t at, uint64_t fade) {
    for (uint32_t i = 0; i < t.stemCount; ++i) ma_sound_set_stop_time_with_fade_in_pcm_frames(&t.stems[i], at + fade, fade);
    t.end = at + fade;
    t.until = at;
}

void Mixer::Impl::freeTrack(MusicTrack& t) {
    for (uint32_t i = 0; i < t.stemCount; ++i) ma_sound_uninit(&t.stems[i]);
    t.stemCount = 0;
}

bool Mixer::Impl::startTrack(const MusicDef& d, uint64_t at, uint64_t from, bool fades) {
    auto t = std::make_unique<MusicTrack>();
    t->name = d.name;
    t->bus = d.bus.empty() ? "music" : d.bus;
    t->start = at;
    t->from = from;
    t->origin = static_cast<int64_t>(at + frames(d.offset)) - static_cast<int64_t>(from);
    const uint32_t on = bus(t->bus);
    ma_node* target = &buses[on]->group;
    if (auditioning && !heard(nullptr, on)) t->heard = 0.0f;
    const uint64_t fade = fades ? frames(d.crossfade) : 0;
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(d.stems.size(), kMaxStems));
    for (uint32_t i = 0; i < count; ++i) {
        ma_sound& s = t->stems[t->stemCount];
        ma_sound_config config = ma_sound_config_init_2(&engine);
        config.pFilePath = d.stems[i].file.c_str();
        config.flags = MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_SPATIALIZATION;
        config.initialSeekPointInPCMFrames = from; // before the first page is read, so the stems stay in step
        if (d.loop) { // from the start: the first pages of the stream are read right here
            config.flags |= MA_SOUND_FLAG_LOOPING;
            config.loopPointBegInPCMFrames = frames(d.loopStart);
            if (d.loopEnd > std::max(d.loopStart, 0.0f)) config.loopPointEndInPCMFrames = frames(d.loopEnd);
        }
        if (d.stems[i].file.empty() || tooBig(d.stems[i].file) || !openable(d.stems[i].file) || ma_sound_init_ex(&engine, &config, &s) != MA_SUCCESS) {
            log(LogLevel::Warn, "music " + d.name + ": cannot open stem " + d.stems[i].name);
            vfs.kept = {};
            continue;
        }
        vfs.kept = {};
        ma_node_attach_output_bus(&s, 0, target, 0);
        ma_sound_set_looping(&s, d.loop);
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

void Mixer::Impl::playMusic(std::string_view name, const Quantize* at) {
    const MusicDef* d = findMusic(name);
    if (!d) {
        cull(std::string(name), "missing music");
        return;
    }
    MusicTrack* cur = current();
    if (cur && cur->name == name) return;
    uint64_t when = engineFrame() + lookahead();
    if (cur && cur->start > engineFrame()) { // the current one hasn't started yet: this one takes its place
        when = cur->start;
        freeTrack(*cur);
        std::erase_if(tracks, [&](const auto& t) { return t.get() == cur; });
    } else if (cur) {
        when = boundary(*cur, at ? *at : d->transition);
        stopTrack(*cur, when, frames(d->crossfade));
    }
    startTrack(*d, when);
}

void Mixer::Impl::playMusicFrom(std::string_view name, double seconds) {
    const MusicDef* d = findMusic(name);
    if (!d) {
        cull(std::string(name), "missing music");
        return;
    }
    stopMusic(0.0f);
    startTrack(*d, engineFrame() + lookahead(), static_cast<uint64_t>(std::max(seconds, 0.0) * ma_engine_get_sample_rate(&engine)));
}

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
    const uint64_t frame = engineFrame();
    for (auto& t : tracks) {
        if (t->end != UINT64_MAX) continue;
        if (t->start > frame) freeTrack(*t); // not started yet
        else stopTrack(*t, frame + lookahead(), frames(fadeSeconds));
    }
    std::erase_if(tracks, [](const auto& t) { return t->stemCount == 0; });
}

void Mixer::Impl::updateMusic(double dt) {
    const uint64_t frame = engineFrame();
    for (auto& t : tracks) {
        const MusicDef* d = findMusic(t->name);
        if (!d) { // the definition vanished
            if (t->end == UINT64_MAX) stopTrack(*t, frame, lookahead());
            continue;
        }
        const float step = d->stemFade > 0.0f ? static_cast<float>(dt) / d->stemFade : 1.0f;
        for (uint32_t i = 0; i < t->stemCount; ++i) {
            t->weights[i] += std::clamp(stemWeight(*d, i, t->stemCount) - t->weights[i], -step, step);
            ma_sound_set_volume(&t->stems[i], d->volume * t->weights[i] * t->heard);
        }
    }
    watchMusic();
    for (auto& t : tracks) // stopped tracks are freed a little after their end (the audio thread may still be mixing their last chunk)
        if (t->end != UINT64_MAX && frame > t->end + lookahead()) freeTrack(*t);
    std::erase_if(tracks, [](const auto& t) { return t->stemCount == 0; });
}

} // namespace mkaudio
