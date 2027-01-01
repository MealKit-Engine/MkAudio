#include "MixerImpl.h"

#include "mkaudio/Events.h"

#include <chrono>
#include <cstring>
#include <filesystem>

namespace mkaudio {
namespace {

// Clip files through Desc::readFile (pack files), or read before: the whole file is served from memory. Others are the disk's
struct MemoryFile {
    FileBytes bytes;
    size_t cursor = 0;
    ma_vfs* disk = nullptr;
    ma_vfs_file file = nullptr; // there
};
FileBytes bytesOf(std::vector<uint8_t>&& bytes) { return std::make_shared<const std::vector<uint8_t>>(std::move(bytes)); }
ma_result vfsOpen(ma_vfs* vfs, const char* path, ma_uint32 mode, ma_vfs_file* file) {
    if (!path || !file || (mode & MA_OPEN_MODE_WRITE)) return MA_INVALID_ARGS;
    ReaderVfs& reader = *static_cast<ReaderVfs*>(vfs);
    auto f = std::make_unique<MemoryFile>();
    if (const auto held = reader.held.find(path); held != reader.held.end()) {
        f->bytes = held->second;
    } else if (!reader.kept.path.empty() && reader.kept.path == path) {
        f->bytes = reader.kept.bytes;
    } else if (!reader.read) {
        f->disk = &reader.disk;
        if (const ma_result r = ma_vfs_open(f->disk, path, mode, &f->file); r != MA_SUCCESS) return r;
        shareFile(f->file);
    } else {
        std::vector<uint8_t> bytes;
        if (!(*reader.read)(path, bytes)) return MA_DOES_NOT_EXIST;
        if (reader.maxBytes && bytes.size() > reader.maxBytes) return MA_TOO_BIG;
        f->bytes = bytesOf(std::move(bytes));
    }
    *file = f.release();
    return MA_SUCCESS;
}
ma_result vfsOpenW(ma_vfs*, const wchar_t*, ma_uint32, ma_vfs_file*) { return MA_NOT_IMPLEMENTED; }
ma_result vfsClose(ma_vfs*, ma_vfs_file file) {
    const std::unique_ptr<MemoryFile> f(static_cast<MemoryFile*>(file));
    return f->disk ? ma_vfs_close(f->disk, f->file) : MA_SUCCESS;
}
ma_result vfsRead(ma_vfs*, ma_vfs_file file, void* dst, size_t bytes, size_t* read) {
    MemoryFile& f = *static_cast<MemoryFile*>(file);
    if (f.disk) return ma_vfs_read(f.disk, f.file, dst, bytes, read);
    const size_t n = std::min(bytes, f.bytes->size() - f.cursor);
    if (n) std::memcpy(dst, f.bytes->data() + f.cursor, n);
    f.cursor += n;
    if (read) *read = n;
    return n == 0 && bytes > 0 ? MA_AT_END : MA_SUCCESS;
}
ma_result vfsWrite(ma_vfs*, ma_vfs_file, const void*, size_t, size_t*) { return MA_NOT_IMPLEMENTED; }
ma_result vfsSeek(ma_vfs*, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin) {
    MemoryFile& f = *static_cast<MemoryFile*>(file);
    if (f.disk) return ma_vfs_seek(f.disk, f.file, offset, origin);
    const ma_int64 base = origin == ma_seek_origin_start ? 0 : origin == ma_seek_origin_current ? static_cast<ma_int64>(f.cursor)
                                                                                                 : static_cast<ma_int64>(f.bytes->size());
    const ma_int64 to = base + offset;
    if (to < 0 || to > static_cast<ma_int64>(f.bytes->size())) return MA_BAD_SEEK;
    f.cursor = static_cast<size_t>(to);
    return MA_SUCCESS;
}
ma_result vfsTell(ma_vfs*, ma_vfs_file file, ma_int64* cursor) {
    const MemoryFile& f = *static_cast<MemoryFile*>(file);
    if (f.disk) return ma_vfs_tell(f.disk, f.file, cursor);
    *cursor = static_cast<ma_int64>(f.cursor);
    return MA_SUCCESS;
}
ma_result vfsInfo(ma_vfs*, ma_vfs_file file, ma_file_info* info) {
    const MemoryFile& f = *static_cast<MemoryFile*>(file);
    if (f.disk) return ma_vfs_info(f.disk, f.file, info);
    info->sizeInBytes = static_cast<ma_uint64>(f.bytes->size());
    return MA_SUCCESS;
}

// The bytes a decoder of the engine's files reads, if they are in memory
FileBytes bytesOpen(const ma_decoder& decoder) { return static_cast<const MemoryFile*>(decoder.data.vfs.file)->bytes; }

GivenParam& given(std::vector<GivenParam>& params, std::string_view name) {
    for (GivenParam& p : params)
        if (p.name == name) return p;
    params.push_back({std::string(name), 0.0f, {}});
    return params.back();
}

// What each group picked before, by its name
void keepPicks(EventInfo& e, const EventInfo& old) {
    std::unordered_map<std::string_view, const History*> before;
    for (size_t i = 0; i < old.def.nodes.size() && i + 1 < old.groups.size(); ++i) before.emplace(old.def.nodes[i].id, &old.groups[i + 1]);
    e.groups.resize(e.program->holders.size());
    for (size_t i = 0; i < e.def.nodes.size(); ++i)
        if (const auto at = before.find(e.def.nodes[i].id); at != before.end()) e.groups[i + 1] = *at->second;
}

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

} // namespace

FileStamp stampOf(const std::vector<uint8_t>& bytes) {
    uint64_t hash = 14695981039346656037ull; // FNV-1a
    for (const uint8_t b : bytes) hash = (hash ^ b) * 1099511628211ull;
    return {bytes.size(), static_cast<int64_t>(hash)};
}

bool diskStamp(const std::string& path, FileStamp& out) {
    std::error_code ec;
    out.size = std::filesystem::file_size(path, ec);
    if (ec) return false;
    out.version = static_cast<int64_t>(std::filesystem::last_write_time(path, ec).time_since_epoch().count());
    return true;
}

float attenuation(Falloff falloff, float minDistance, float maxDistance, float distance) {
    const float t = std::clamp((distance - minDistance) / std::max(maxDistance - minDistance, 0.01f), 0.0f, 1.0f);
    if (falloff == Falloff::Squared) return (1.0f - t) * (1.0f - t);
    if (falloff == Falloff::Inverse && t > 0.0f && t < 1.0f) { // min / distance, shifted to reach 0 at max
        const float full = std::max(minDistance, 0.1f), end = full / std::max(maxDistance, full + 0.01f); // not "near": a windows.h macro
        return std::clamp((full / std::max(distance, full) - end) / (1.0f - end), 0.0f, 1.0f);
    }
    return 1.0f - t;
}

ma_result pcmRead(ma_data_source* source, void* out, ma_uint64 frames, ma_uint64* got) {
    PcmStream& s = *reinterpret_cast<PcmStream*>(source);
    float* dst = static_cast<float*>(out);
    const uint64_t w = s.write.load(std::memory_order_acquire);
    uint64_t r = s.readPos.load(std::memory_order_relaxed);
    ma_uint64 n = 0;
    for (; n < frames && r < w; ++n, ++r) dst[n] = s.ring[r % PcmStream::kRing];
    s.readPos.store(r, std::memory_order_release);
    for (; n < frames; ++n) dst[n] = 0.0f; // dry: silence, never "end of data"
    *got = frames;
    return MA_SUCCESS;
}
ma_result pcmSeek(ma_data_source*, ma_uint64) { return MA_NOT_IMPLEMENTED; }
ma_result pcmFormat(ma_data_source* source, ma_format* format, ma_uint32* channels, ma_uint32* rate, ma_channel* map, size_t mapCap) {
    *format = ma_format_f32;
    *channels = 1;
    *rate = reinterpret_cast<PcmStream*>(source)->rate;
    if (map && mapCap > 0) map[0] = MA_CHANNEL_MONO;
    return MA_SUCCESS;
}
ma_result pcmCursor(ma_data_source*, ma_uint64*) { return MA_NOT_IMPLEMENTED; }
ma_result pcmLength(ma_data_source*, ma_uint64*) { return MA_NOT_IMPLEMENTED; }
const ma_data_source_vtable kPcmVtable = {pcmRead, pcmSeek, pcmFormat, pcmCursor, pcmLength, nullptr, 0};

void Mixer::Impl::log(LogLevel level, const std::string& text) const {
    if (desc.log) desc.log(level, text);
}

void Mixer::Impl::tell(std::string text) {
    if (std::find(told.begin(), told.end(), text) != told.end() || told.size() >= 256) return;
    log(LogLevel::Warn, text);
    told.push_back(std::move(text));
}

void Mixer::Impl::cull(const std::string& event, const char* reason) {
    culls.push_back({event, reason, time, ++cullCount});
    if (culls.size() > kCullHistory) culls.pop_front();
    ++stats.culledThisFrame;
}

uint32_t Mixer::Impl::clip(const std::string& file, bool stream) {
    if (file.empty()) return kMissing;
    const auto [at, fresh] = clipOf.try_emplace(file, static_cast<uint32_t>(clips.size()));
    if (!fresh) {
        if (!stream && !clips[at->second]->decoded) decode(*clips[at->second]);
        return at->second;
    }
    auto c = std::make_unique<Clip>();
    c->file = file;
    if (!stream) decode(*c);
    clips.push_back(std::move(c));
    return static_cast<uint32_t>(clips.size() - 1);
}

bool Mixer::Impl::tooBig(const std::string& path) {
    if (desc.readFile || desc.maxFileBytes == 0) return false;
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size <= desc.maxFileBytes) return false;
    log(LogLevel::Warn, "file too big (" + std::to_string(size >> 20) + " MiB, limit " + std::to_string(desc.maxFileBytes >> 20) + " MiB): " + path);
    return true;
}

bool Mixer::Impl::readWhole(const std::string& path, std::vector<uint8_t>& out) const {
    if (desc.readFile) return desc.readFile(path, out) && (!desc.maxFileBytes || out.size() <= desc.maxFileBytes);
    ma_default_vfs disk;
    void* data = nullptr;
    size_t size = 0;
    if (ma_default_vfs_init(&disk, nullptr) != MA_SUCCESS || ma_vfs_open_and_read_file(&disk, path.c_str(), &data, &size, nullptr) != MA_SUCCESS || !data) return false;
    const auto* const first = static_cast<const uint8_t*>(data);
    if (!desc.maxFileBytes || size <= desc.maxFileBytes) out.assign(first, first + size);
    ma_free(data, nullptr);
    return !out.empty();
}

ma_decoder_config Mixer::Impl::decoderConfig(uint32_t rate) {
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 0, rate);
    config.ppCustomBackendVTables = backends.data();
    config.customBackendCount = static_cast<ma_uint32>(backends.size());
    config.pCustomBackendUserData = &decoderFiles;
    return config;
}

// ma_engine_config has no place for them, and ma_resource_manager_init fails with any (0.11.25). Nothing is loading yet
void Mixer::Impl::addBackends() {
    decoderFiles.bytes = bytesOpen;
    backends = {&g_vorbisDecoder};
    if (desc.decoders) { // asked first
        auto** const more = static_cast<ma_decoding_backend_vtable**>(desc.decoders->backends);
        backends.insert(backends.begin(), more, more + desc.decoders->count);
    }
    ma_resource_manager_config& to = engine.pResourceManager->config;
    const size_t size = backends.size() * sizeof(backends[0]);
    auto** const list = static_cast<ma_decoding_backend_vtable**>(ma_malloc(size, &to.allocationCallbacks)); // ma_resource_manager_uninit frees it
    if (!list) return;
    std::memcpy(list, backends.data(), size);
    to.ppCustomDecodingBackendVTables = list;
    to.customDecodingBackendCount = static_cast<ma_uint32>(backends.size());
    to.pCustomDecodingBackendUserData = &decoderFiles;
}

bool Mixer::Impl::opens(const std::string& path) {
    const ma_decoder_config config = decoderConfig(0);
    ma_decoder decoder;
    if (ma_decoder_init_vfs(&vfs, path.c_str(), &config, &decoder) != MA_SUCCESS) return false;
    ma_uint64 length = 0;
    const bool good = ma_decoder_get_length_in_pcm_frames(&decoder, &length) == MA_SUCCESS;
    ma_decoder_uninit(&decoder);
    return good;
}

bool Mixer::Impl::openable(const std::string& path) {
    if (vfs.held.count(path)) return true;
    FileStamp stamp, onDisk;
    if (!desc.readFile && !diskStamp(path, onDisk)) return false;
    if (inWhole()) {
        const auto share = [&](auto&& same) { // with a sound that plays it
            for (const StreamedFile& s : streamed) {
                if (s.path != path) continue;
                if (FileBytes b = s.bytes.lock(); b && same(s, *b)) {
                    vfs.kept = {path, std::move(b)};
                    return true;
                }
            }
            return false;
        };
        if (!desc.readFile && share([&](const StreamedFile& s, const auto&) { return s.stamp == onDisk; })) return true;
        if (desc.readFile && desc.readFileFixed && share([](const StreamedFile&, const auto&) { return true; })) return true;
        FileBytes whole;
        if (const auto a = std::find_if(ahead.begin(), ahead.end(), [&](const auto& f) { return f->path == path; }); a != ahead.end()) {
            finishRead(**a);
            whole = (*a)->bytes;
            stamp = (*a)->stamp;
        } else if (std::vector<uint8_t> bytes; readWhole(path, bytes)) {
            whole = bytesOf(std::move(bytes));
        }
        if (!whole) return false;
        if (desc.readFile && share([&](const StreamedFile&, const auto& b) { return b == *whole; })) return true;
        if (stamp.size == 0) stamp = stampOf(*whole);
        vfs.kept = {path, std::move(whole)};
    } else {
        stamp = onDisk;
    }
    const auto [at, fresh] = files.try_emplace(path);
    KnownFile& known = at->second;
    if (fresh || !(known.stamp == stamp)) {
        known = {stamp, opens(path)};
    }
    if (!known.good) vfs.kept = {};
    else if (inWhole()) {
        std::erase_if(streamed, [](const StreamedFile& s) { return s.bytes.expired(); });
        streamed.push_back({path, onDisk, vfs.kept.bytes});
    }
    return known.good;
}

void Mixer::Impl::decode(Clip& c) {
    if (c.decoded || takeLoad(c)) return;
    if (tooBig(c.file)) return;
    const bool opened = openable(c.file) && ma_sound_init_from_file(&engine, c.file.c_str(), MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr,
                                                                    nullptr, &c.source) == MA_SUCCESS;
    vfs.kept = {};
    if (!opened) {
        log(LogLevel::Warn, "cannot decode " + c.file);
        return;
    }
    counted(c);
}

bool Mixer::Impl::noClips(std::string_view bank) const {
    bool any = false;
    for (const EventInfo& e : events) {
        if (e.old || e.def.bank != bank) continue;
        any = true;
        if (!e.def.clips.empty() || std::any_of(e.def.nodes.begin(), e.def.nodes.end(), [](const NodeDef& n) { return n.kind == NodeKind::Clip || !n.clips.empty(); })) return false;
    }
    return any;
}

void Mixer::Impl::counted(Clip& c) {
    c.decoded = true;
    c.length = -1;
    ma_uint64 length = 0;
    ma_format format = ma_format_f32;
    ma_uint32 channels = 0;
    ma_sound_get_length_in_pcm_frames(&c.source, &length);
    ma_sound_get_data_format(&c.source, &format, &channels, nullptr, nullptr, 0);
    c.bytes = length * ma_get_bytes_per_frame(format, channels);
    clipBytes += c.bytes;
    const bool over = desc.clipBudgetBytes > 0 && clipBytes > desc.clipBudgetBytes;
    if (over && !overBudget)
        log(LogLevel::Warn, "clips take " + std::to_string(clipBytes >> 20) + " MiB, over the budget of " + std::to_string(desc.clipBudgetBytes >> 20) +
                                " MiB (at " + c.file + ")");
    overBudget = over;
}

int64_t Mixer::Impl::clipFrames(uint32_t clip) {
    if (clip == kMissing) return 0;
    Clip& c = *clips[clip];
    if (c.length >= 0) return c.length;
    ma_uint64 length = 0;
    const ReaderVfs::Kept kept = vfs.kept; // someone may be about to open it
    if (c.decoded) {
        ma_sound_get_length_in_pcm_frames(&c.source, &length);
    } else if (!c.file.empty() && !tooBig(c.file) && openable(c.file)) {
        const ma_decoder_config config = decoderConfig(ma_engine_get_sample_rate(&engine));
        ma_decoder decoder;
        if (ma_decoder_init_vfs(&vfs, c.file.c_str(), &config, &decoder) == MA_SUCCESS) {
            if (ma_decoder_get_length_in_pcm_frames(&decoder, &length) != MA_SUCCESS) length = 0;
            if (length == 0) { // an Ogg whose last page is damaged: it is as long as what can be read of it
                std::vector<float> part(size_t{4096} * decoder.outputChannels);
                for (ma_uint64 got = 1; got > 0; length += got)
                    if (got = 0; ma_decoder_read_pcm_frames(&decoder, part.data(), 4096, &got) != MA_SUCCESS && got == 0) break;
            }
            ma_decoder_uninit(&decoder);
        }
    }
    vfs.kept = kept;
    return c.length = static_cast<int64_t>(length);
}

void Mixer::Impl::give(Voice* v, std::string_view name, float value) {
    if (!std::isfinite(value)) return; // the last one stays
    GivenParam& p = given(v ? v->params : globals, name);
    p.value = value;
    p.state.clear();
}

void Mixer::Impl::giveState(Voice* v, std::string_view name, std::string_view state) {
    // A state nobody has doesn't take the place of a value that was good
    bool known = false, declared = v != nullptr;
    float value = 0.0f;
    const auto look = [&](const EventDef& d) {
        const uint32_t i = paramNamed(d, std::string(name));
        if (i == kMissing) return;
        declared = true;
        known = known || stateValue(d.params[i], state, value);
    };
    if (v) look(events[v->event].def);
    else for (const EventInfo& e : events) look(e.def);
    const auto lookIn = [&](const std::vector<ParamDef>& params) {
        for (const ParamDef& p : params) {
            if (v || p.name != name) continue;
            declared = true;
            known = known || stateValue(p, state, value);
        }
    };
    for (const MusicDef& track : music) lookIn(track.params);
    for (const auto& b : buses) lookIn(b->def.params);
    for (const SnapshotState& s : snapshots) lookIn(s.def.params);
    if (declared && !known) {
        tell((v ? "event " + v->eventName + ": " : std::string()) + "parameter " + std::string(name) + " has no state " + std::string(state));
        const std::vector<GivenParam>& params = v ? v->params : globals;
        if (std::any_of(params.begin(), params.end(), [&](const GivenParam& p) { return p.name == name; })) return;
    }
    GivenParam& p = given(v ? v->params : globals, name);
    p.value = 0.0f;
    p.state = state;
}

void Mixer::Impl::freeUnused() {
    std::vector<bool> used(clips.size(), false);
    for (const EventInfo& e : events)
        if (inMemory(e.def) || (!e.def.stream && isLoading(e.def.bank)))
            eachClip(e, [&](uint32_t c) { used[c] = true; });
    for (uint32_t i = 0; voices && i < kVoiceSlots; ++i)
        if (voices[i].used && voices[i].given < used.size()) used[voices[i].given] = true;
    for (size_t i = 0; i < clips.size(); ++i) {
        Clip& c = *clips[i];
        if (used[i] || !c.decoded) continue;
        ma_sound_uninit(&c.source);
        c.decoded = false;
        clipBytes -= c.bytes;
        c.bytes = 0;
    }
    overBudget = overBudget && clipBytes > desc.clipBudgetBytes;
}

void Mixer::Impl::loadBank(std::string_view name) {
    if (bankLoaded(name)) return;
    const bool begun = std::erase_if(loading, [&](const BankLoad& b) { return b.name == name; }) > 0;
    loadedBanks.emplace_back(name);
    for (EventInfo& e : events) {
        if (e.old || e.def.bank != name) continue;
        e.warned = false;
        if (!e.def.stream) eachClip(e, [&](uint32_t c) { decode(*clips[c]); }); // one that is loading is taken over
    }
    if (begun) planLoads();
}

namespace {

bool otherFiles(const EventDef& was, const EventDef& now) {
    std::unordered_map<std::string_view, std::string_view> files;
    forEachClip(was, [&](const ClipRef& c) { files.emplace(c.name, c.file); });
    bool other = false;
    forEachClip(now, [&](const ClipRef& c) {
        const auto at = files.find(c.name);
        other = other || (at != files.end() && !c.file.empty() && !at->second.empty() && at->second != c.file);
    });
    return other;
}

} // namespace

void Mixer::Impl::setEvents(std::vector<EventDef> defs) {
    watchVoices(); // with the markers they had
    for (auto& c : clips) c->length = -1; // a streamed file may be another one now
    if (desc.loadInBackground && !isLoading("") && std::any_of(defs.begin(), defs.end(), [](const EventDef& d) { return d.bank.empty() && !d.stream; }))
        loading.push_back({}); // what has no bank. What is there already stays
    std::vector<EventInfo> next;
    next.reserve(defs.size() + 1);
    std::unordered_map<std::string_view, const EventInfo*> before; // of the same name: the last one
    for (const EventInfo& e : events)
        if (!e.old) before[e.def.name] = &e;
    for (EventDef& d : defs) {
        EventInfo e;
        e.def = std::move(d);
        for (const ClipRef& c : e.def.clips) e.clips.push_back(clip(c.file, !inMemory(e.def)));
        e.bus = bus(e.def.bus.empty() ? "sfx" : e.def.bus);
        for (const SendDef& s : e.def.sends) e.sendTo.push_back(bus(s.bus));
        for (const EffectDef& f : e.def.effects)
            if (f.kind == EffectKind::Convolution) impulse(f.ir.file); // read now, not when it plays
        if (needsProgram(e.def))
            e.program = compile(e.def, e.clips, [&](const ClipRef& c) { return clip(c.file, !inMemory(e.def)); }, [&](const std::string& name) { return bus(name); });
        e.shaped = e.def.spatial && (e.def.size > 0.0f || e.def.coneInner < 360.0f || (e.program && e.program->space));
        if (const auto at = before.find(e.def.name); at != before.end()) { // cooldowns/last clips carry over even after a reload
            const EventInfo& old = *at->second;
            e.lastPlay = old.lastPlay;
            e.history = old.history;
            if (e.program && old.program) keepPicks(e, old);
        }
        next.push_back(std::move(e));
    }
    for (EventInfo& old : events) // the audition event (playFile) is not part of the definitions
        if (old.def.name == kAuditionEvent) next.push_back(std::move(old));
    std::vector<bool> ends(kVoiceSlots, false); // it plays, and will be over by itself
    for (uint32_t i = 0; i < kVoiceSlots; ++i) ends[i] = voices[i].used && !voices[i].pending && !voices[i].waiting && !loops(voices[i]);
    std::swap(events, next); // next: the old ones
    // The same clips by name with other files are another language: what plays ends as it began, with its old event
    std::vector<uint32_t> kept(next.size(), kMissing);
    oldEvents = 0;
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        if (!ends[i]) continue;
        const uint32_t was = voices[i].event;
        const EventInfo* const e = kept[was] == kMissing ? find(voices[i].eventName) : nullptr;
        ends[i] = kept[was] != kMissing || (e && otherFiles(next[was].def, e->def));
        if (!ends[i] || kept[was] != kMissing) continue;
        kept[was] = static_cast<uint32_t>(events.size());
        events.push_back(std::move(next[was]));
        events.back().old = true;
        ++oldEvents;
    }
    findDialogues();
    if (!loading.empty()) {
        for (BankLoad& b : loading) b.failed.clear(); // the file may be there now
        planLoads();
    }
    freeUnused();
    followBuses();
    findWays();
    // Playing sounds find their new definitions by name (vanished events stop)
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        Voice& v = voices[i];
        if (!v.used) continue;
        if (ends[i]) {
            v.event = kept[v.event];
            continue;
        }
        const EventInfo& was = kept[v.event] == kMissing ? next[v.event] : events[kept[v.event]];
        if (const EventInfo* e = find(v.eventName)) {
            v.event = static_cast<uint32_t>(e - events.data());
            if (otherFiles(was.def, e->def)) v.asked = false; // another language: its cues
            rebind(v, was);
            if (v.used) rewire(v, false);
            if (v.marks.state == MarkClock::State::Runs) v.marks.state = MarkClock::State::Lost;
        } else {
            endVoice(v, EndReason::Stopped, false);
        }
    }
    resting.clear(); // of the old definitions
    freeImpulses();
}

void Mixer::Impl::setAudition(const std::string& file, float volume, bool loop) {
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (voices[i].used && voices[i].eventName == kAuditionEvent) endVoice(voices[i], EndReason::Stopped);
    EventInfo e;
    e.def.name = kAuditionEvent;
    e.def.clips.push_back({file, file});
    e.def.spatial = false;
    e.def.bus = "ui";
    e.def.volume = volume;
    e.def.loop = loop;
    e.clips.push_back(clip(file, false));
    e.bus = bus("ui");
    for (EventInfo& old : events)
        if (old.def.name == kAuditionEvent) {
            old = std::move(e);
            findWays();
            return;
        }
    events.push_back(std::move(e));
    findWays();
}

const EventInfo* Mixer::Impl::find(std::string_view name) const {
    for (const EventInfo& e : events)
        if (!e.old && e.def.name == name) return &e;
    return nullptr;
}

Mixer::Mixer() : m(new Impl()) {}

Mixer::~Mixer() {
    shutdown();
    unlistenAll(); // also of one that never ran
    delete m;
}

bool Mixer::init(const Desc& desc) {
    shutdown();
    m->desc = desc;
    m->desc.maxVoices = std::clamp(desc.maxVoices, 1u, kVoiceSlots);
    m->desc.maxListeners = std::clamp(desc.maxListeners, 1u, kMaxListeners);
    ma_engine_config config = ma_engine_config_init();
    config.listenerCount = m->desc.maxListeners;
    if (config.listenerCount > 1) config.gainSmoothTimeInMilliseconds = 50; // a sound that another listener takes over moves there
    // Stereo unless asked for more, miniaudio converts to device channels (7.1 etc.) (mixing cost scales with channel count)
    config.channels = desc.speakers == Speakers::Surround51 ? 6u : desc.speakers == Speakers::Surround71 ? 8u : desc.speakers == Speakers::Device && !desc.noDevice ? 0u : 2u;
    if (config.channels != 2) config.monoExpansionMode = ma_mono_expansion_mode_stereo_only; // 2D sounds: the front left and right, as those with two channels
    if (desc.noDevice) {
        config.noDevice = MA_TRUE;
        config.sampleRate = desc.sampleRate;
    }
    m->vfs.cb = {vfsOpen, vfsOpenW, vfsClose, vfsRead, vfsWrite, vfsSeek, vfsTell, vfsInfo};
    ma_default_vfs_init(&m->vfs.disk, nullptr);
    m->vfs.read = m->desc.readFile ? &m->desc.readFile : nullptr;
    m->vfs.maxBytes = m->desc.maxFileBytes;
    config.pResourceManagerVFS = &m->vfs;
    config.onProcess = [](void* impl, float* out, ma_uint64 frames) { // after each round
        Impl& i = *static_cast<Impl*>(impl);
        i.gate.between();
        i.ring.write(out, static_cast<uint32_t>(frames), ma_engine_get_channels(&i.engine));
    };
    config.pProcessUserData = m;
    config.dataCallback = [](ma_device* device, void* out, const void*, ma_uint32 frames) { // as miniaudio's own, and measured
        ma_engine* const engine = static_cast<ma_engine*>(device->pUserData);
        Impl& i = *static_cast<Impl*>(engine->pProcessUserData);
#ifdef __EMSCRIPTEN__
        if (engine->pResourceManager && (engine->pResourceManager->config.flags & MA_RESOURCE_MANAGER_FLAG_NO_THREADING)) ma_resource_manager_process_next_job(engine->pResourceManager);
#endif
        i.cpu.begin();
        ma_engine_read_pcm_frames(engine, out, frames, nullptr);
        i.cpu.end(frames, ma_engine_get_sample_rate(engine));
    };
#if defined(__APPLE__) && TARGET_OS_IPHONE
    if (!desc.noDevice && !m->ownContext) {
        const ma_context_config contextSettings = contextConfig(false);
        m->ownContext = ma_context_init(nullptr, 0, &contextSettings, &m->context) == MA_SUCCESS;
    }
    if (m->ownContext) config.pContext = &m->context;
#endif
    ma_result opened = ma_engine_init(&config, &m->engine);
    if (const ma_uint32 has = opened == MA_SUCCESS ? ma_engine_get_channels(&m->engine) : 2; has != 2 && has != 6 && has != 8) { // it took what the device has
        ma_engine_uninit(&m->engine);
        config.channels = 2;
        opened = ma_engine_init(&config, &m->engine);
    }
    if (opened != MA_SUCCESS) {
        m->desc.spatializer.reset();
        m->log(LogLevel::Warn, desc.noDevice ? "cannot start the mixer" : "no output device - running without sound");
        return false;
    }
    m->ready = true;
    m->addBackends();
    m->headCount = 1;
    for (uint32_t i = 1; i < m->desc.maxListeners; ++i) ma_engine_listener_set_enabled(&m->engine, i, MA_FALSE);
    m->voices = std::make_unique<Voice[]>(kVoiceSlots);
    for (uint32_t i = 0; i < kVoiceSlots; ++i) m->voices[i].generation = m->firstGeneration;
    m->bus("master");
    for (const char* name : {"music", "sfx", "ui", "voice"}) m->bus(name);
    const uint64_t seed = desc.seed ? desc.seed : static_cast<uint64_t>(now() * 1000.0) | 1u; // cosmetic (unrelated to determinism)
    m->rng.reseed(seed);
    m->musicRng.reseed(seed ^ 0x6d75736963ull);
    setMuted(desc.muted);
    m->openEars(); // a spatializer may load its data beside the game, for the rate it learns here
    return true;
}

void Mixer::shutdown() {
    if (!m->ready) return;
    setProfiling(false);
    m->dropLoads();
    unlistenAll(); // may be called by one of them
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (m->voices[i].used) m->release(m->voices[i]);
    for (auto& t : m->tracks) m->freeTrack(*t);
    m->tracks.clear();
    m->lists.clear();
    for (auto& st : m->streams) {
        if (st->soundOk) ma_sound_uninit(&st->sound);
        st->around.reset();
        ma_data_source_uninit(&st->base);
    }
    m->streams.clear();
    for (auto& c : m->clips)
        if (c->decoded) ma_sound_uninit(&c->source);
    m->clips.clear();
    m->clipOf.clear();
    m->files.clear();
    m->muteEvents.clear();
    m->soloEvents.clear();
    m->muteBuses.clear();
    m->soloBuses.clear();
    m->auditioning = false;
    m->clipBytes = 0;
    m->overBudget = false;
    m->loadedBanks.clear();
    m->musicWait.reset();
    m->lines.clear();
    m->waiting.clear();
    m->line = {};
    m->lineFree = 0.0;
    m->dialogues.clear();
    m->decks.clear();
    m->lastSaid.clear();
    m->oldEvents = 0;
    m->speaks = false;
    for (Head& h : m->heads) h.placed = false;
    for (auto* wires : {&m->tails, &m->resting}) {
        for (auto& w : *wires) m->gate.stop(w->tap);
        wires->clear();
    }
    for (auto& b : m->buses)
        if (b->tap) {
            m->gate.stop(*b->tap);
            b->tap.reset();
        }
    for (size_t i = m->buses.size(); i-- > 0;) { // child buses first
        ma_node_uninit(&m->buses[i]->fx.base, nullptr);
        ma_sound_group_uninit(&m->buses[i]->group);
    }
    m->buses.clear();
    m->events.clear();
    ma_engine_uninit(&m->engine);
#if defined(__APPLE__) && TARGET_OS_IPHONE
    if (m->ownContext) ma_context_uninit(&m->context);
    m->ownContext = false;
#endif
    m->cpu.runs = false; // the audio thread is gone, and may not have seen that it is off
    m->retired.clear();
    m->impulses.clear();
    m->setTargets.clear();
    for (SnapshotState& s : m->snapshots) s.targets.clear(); // setBuses finds them again
    m->setsWritten = m->hdrOn = m->hdrMoved = false;
    m->tap.reset(); // nothing reads its bus any more
    m->vfs.held.clear();
    m->vfs.kept = {};
    m->streamed.clear();
    for (uint32_t i = 0; i < kVoiceSlots; ++i) m->firstGeneration = std::max(m->firstGeneration, m->voices[i].generation);
    m->voices.reset();
    m->desc.spatializer.reset();
    m->headphones.store(false, std::memory_order_relaxed);
    m->earsState = Impl::Ears::Unknown;
    m->ready = false;
}

uint32_t Mixer::openStream(std::string_view bus, uint32_t sampleRate, bool spatial) {
    if (!m->ready || m->streams.size() >= 16 || sampleRate < 8000 || sampleRate > 192000) return 0;
    auto s = std::make_unique<PcmStream>();
    s->rate = sampleRate;
    ma_data_source_config config = ma_data_source_config_init();
    config.vtable = &kPcmVtable;
    if (ma_data_source_init(&config, &s->base) != MA_SUCCESS) return 0;
    s->bus = m->bus(bus);
    Bus& b = *m->buses[s->bus];
    if (ma_sound_init_from_data_source(&m->engine, &s->base, spatial ? 0 : MA_SOUND_FLAG_NO_SPATIALIZATION, &b.group, &s->sound) != MA_SUCCESS) {
        ma_data_source_uninit(&s->base);
        return 0;
    }
    s->soundOk = true;
    if (m->auditioning && !m->heard(nullptr, s->bus)) ma_sound_set_volume(&s->sound, s->heard = 0.0f);
    ma_sound_set_doppler_factor(&s->sound, 0.0f); // voices keep their pitch
    if (spatial && m->surround() && (s->around = openSurround(m->engine, &b.group))) {
        ma_sound_set_directional_attenuation_factor(&s->sound, 0.0f);
        ma_node_attach_output_bus(&s->sound, 0, &s->around->base, 0);
        m->turnStreams();
    }
    ma_sound_start(&s->sound);
    s->id = m->nextStream++;
    const uint32_t id = s->id;
    m->streams.push_back(std::move(s));
    return id;
}

uint32_t Mixer::pushStream(uint32_t stream, const float* mono, uint32_t frames) {
    if (!mono) return 0;
    for (auto& s : m->streams) {
        if (s->id != stream) continue;
        const uint64_t w = s->write.load(std::memory_order_relaxed);
        const uint64_t r = s->readPos.load(std::memory_order_acquire);
        const uint32_t room = static_cast<uint32_t>(PcmStream::kRing - (w - r));
        const uint32_t n = std::min(frames, room);
        for (uint32_t i = 0; i < n; ++i) s->ring[(w + i) % PcmStream::kRing] = mono[i];
        s->write.store(w + n, std::memory_order_release);
        return n;
    }
    return 0;
}

uint32_t Mixer::streamBuffered(uint32_t stream) const {
    for (const auto& s : m->streams)
        if (s->id == stream) return static_cast<uint32_t>(s->write.load(std::memory_order_acquire) - s->readPos.load(std::memory_order_acquire));
    return 0;
}

void Mixer::setStreamPosition(uint32_t stream, Vec3 position, float minDistance, float maxDistance) {
    for (auto& s : m->streams) {
        if (s->id != stream || !s->soundOk) continue;
        s->position = position;
        ma_sound_set_position(&s->sound, position.x, position.y, -position.z); // left-handed → miniaudio right-handed, as for events
        ma_sound_set_min_distance(&s->sound, std::max(minDistance, 0.01f));
        ma_sound_set_max_distance(&s->sound, std::max(maxDistance, minDistance + 0.01f));
        ma_sound_set_attenuation_model(&s->sound, ma_attenuation_model_linear);
        return;
    }
}

void Mixer::closeStream(uint32_t stream) {
    for (size_t i = 0; i < m->streams.size(); ++i) {
        if (m->streams[i]->id != stream) continue;
        if (m->streams[i]->soundOk) ma_sound_uninit(&m->streams[i]->sound);
        m->streams[i]->around.reset();
        ma_data_source_uninit(&m->streams[i]->base);
        m->streams.erase(m->streams.begin() + static_cast<std::ptrdiff_t>(i));
        return;
    }
}

bool Mixer::ready() const { return m->ready; }

void Mixer::setEvents(std::vector<EventDef> events) {
    if (m->ready) m->setEvents(std::move(events));
}

void Mixer::setBuses(const std::vector<BusDef>& buses) {
    if (m->ready) m->setBuses(buses);
}

Handle Mixer::play(std::string_view event, Vec3 position, std::initializer_list<Param> params) {
    return m->request(event, true, position, params);
}

Handle Mixer::play2D(std::string_view event, std::initializer_list<Param> params) { return m->request(event, false, {}, params); }

Handle Mixer::playWith(std::string_view event, const std::string& file, Vec3 position, std::initializer_list<Param> params) {
    return m->give(m->request(event, true, position, params), file);
}

Handle Mixer::play2DWith(std::string_view event, const std::string& file, std::initializer_list<Param> params) {
    return m->give(m->request(event, false, {}, params), file);
}

Handle Mixer::Impl::give(Handle h, const std::string& file) {
    Voice* const v = voiceOf(h);
    if (!v || file.empty()) return h;
    freeUnused(); // of earlier ones
    v->given = clip(file, !inMemory(events[v->event].def));
    return h;
}

void Mixer::setParam(Handle h, std::string_view name, float value) {
    if (Voice* v = m->voiceOf(h)) m->give(v, name, value);
}

void Mixer::setParam(Handle h, std::string_view name, std::string_view state) {
    if (Voice* v = m->voiceOf(h)) m->giveState(v, name, state);
}

void Mixer::setPosition(Handle h, Vec3 position) {
    if (Voice* v = m->voiceOf(h)) v->position = position;
}

void Mixer::stop(Handle h, float fadeSeconds) { m->stop(h, fadeSeconds); }

void Mixer::stopAll() {
    if (!m->ready) return;
    for (uint32_t i = 0; i < kVoiceSlots; ++i)
        if (m->voices[i].used) m->endVoice(m->voices[i], EndReason::Stopped);
    for (auto& w : m->tails) m->cutTail(*w);
    m->lines.clear();
    m->waiting.clear(); // "stop everything" isn't a sound that is over
}

void Mixer::loadBank(std::string_view bank) {
    if (m->ready) m->loadBank(bank);
}

void Mixer::unloadBank(std::string_view bank) {
    const bool begun = std::erase_if(m->loading, [&](const BankLoad& b) { return b.name == bank; }) > 0;
    if (begun) m->planLoads();
    if ((std::erase(m->loadedBanks, std::string(bank)) > 0 || begun) && m->ready) m->freeUnused();
}

bool Mixer::bankLoaded(std::string_view bank) const { return m->bankLoaded(bank) || m->noClips(bank); }

void Mixer::banks(std::vector<BankInfo>& out) const {
    out.clear();
    std::vector<std::vector<uint32_t>> counted; // clips of each bank, once
    for (const EventInfo& e : m->events) {
        if (e.old || e.def.name == kAuditionEvent) continue;
        size_t i = 0;
        while (i < out.size() && out[i].name != e.def.bank) ++i;
        if (i == out.size()) {
            out.push_back({e.def.bank, bankLoaded(e.def.bank), 0, 0});
            counted.emplace_back();
        }
        ++out[i].events;
        if (!m->inMemory(e.def)) continue;
        eachClip(e, [&](uint32_t c) {
            if (std::find(counted[i].begin(), counted[i].end(), c) != counted[i].end()) return;
            counted[i].push_back(c);
            out[i].bytes += m->clips[c]->bytes;
        });
    }
    std::sort(out.begin(), out.end(), [](const BankInfo& a, const BankInfo& b) { return a.name < b.name; });
}

bool Mixer::playing(Handle h) const { return m->voiceOf(h) != nullptr; }

void Mixer::pause(Handle h, bool on) {
    if (Voice* v = m->voiceOf(h)) m->pause(*v, on);
}

bool Mixer::paused(Handle h) const {
    const Voice* v = m->voiceOf(h);
    return v && v->paused;
}

void Mixer::seek(Handle h, double seconds) {
    Voice* const v = m->voiceOf(h);
    if (!v) return;
    if ((m->noticeMask & kVoiceNotices) != 0) m->watch(*v, m->engineFrame());
    m->seek(*v, seconds);
    m->moveMarks(*v);
}

Playhead Mixer::playhead(Handle h) const {
    const Voice* v = m->voiceOf(h);
    return v ? m->playhead(*v) : Playhead{};
}

void Mixer::setGlobalParam(std::string_view name, float value) { m->give(nullptr, name, value); }

void Mixer::setGlobalParam(std::string_view name, std::string_view state) { m->giveState(nullptr, name, state); }

void Mixer::values(Handle h, std::vector<ValueInfo>& out) const {
    out.clear();
    if (const Voice* v = m->voiceOf(h)) m->values(*v, out);
}

void Mixer::parts(Handle h, std::vector<PartInfo>& out) const {
    out.clear();
    if (const Voice* v = m->voiceOf(h)) m->parts(*v, out);
}

void Mixer::setBusVolume(std::string_view name, float volume) {
    if (!m->ready) return;
    Bus& b = *m->buses[m->bus(name)];
    b.volume = std::max(volume, 0.0f);
    m->applyBusVolume(b);
}

void Mixer::setVcaVolume(std::string_view name, float volume) {
    if (!m->ready || !std::isfinite(volume)) return;
    m->vcaLevels[std::string(name)] = std::max(volume, 0.0f);
    for (auto& b : m->buses)
        if (b->def.vca == name) m->applyBusVolume(*b);
}

float Mixer::busVolume(std::string_view name) const {
    for (const auto& b : m->buses)
        if (b->name == name) return b->volume;
    return 1.0f;
}

void Mixer::setMuted(bool muted) {
    m->muted = muted;
    if (m->ready) ma_engine_set_volume(&m->engine, muted ? 0.0f : 1.0f);
}

bool Mixer::muted() const { return m->muted; }

const std::vector<Subtitle>& Mixer::subtitles() const { return m->subtitles; }

void Mixer::setMusic(std::vector<MusicDef> tracks) {
    if (m->ready) m->watchMusic(); // with the beats and markers they had
    std::swap(m->music, tracks);
    if (m->ready) m->changeMusic(tracks);
}

void Mixer::emitters(std::vector<Emitter>& out) const {
    out.clear();
    if (!m->ready) return;
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        const Voice& v = m->voices[i];
        if (v.used && v.real && v.spatial) out.push_back({m->handleOf(i), placeOf(v), v.audibility, v.occlusionTarget});
    }
}

void Mixer::setReverb(const ReverbParams& reverb, float seconds) {
    m->reverbFrom = m->reverbNow;
    m->reverbTarget = reverb;
    m->reverbElapsed = 0.0f;
    m->reverbSeconds = std::max(seconds, 0.0f);
}

const ReverbParams& Mixer::reverb() const { return m->reverbTarget; }

void Mixer::playMusic(std::string_view track) {
    if (m->ready) m->playMusic(track, nullptr);
}

void Mixer::playMusic(std::string_view track, Quantize at) {
    if (m->ready) m->playMusic(track, &at);
}

void Mixer::playMusicFrom(std::string_view track, double seconds) {
    if (m->ready) m->playMusicFrom(track, seconds);
}

void Mixer::stopMusic(float fadeSeconds) {
    if (m->ready) m->stopMusic(fadeSeconds);
}

bool Mixer::musicGoTo(std::string_view section, std::optional<Quantize> at, bool keep) {
    if (m->ready) m->settleMusic();
    return m->ready && m->musicGoTo(section, at.value_or(Quantize::Bar), keep);
}

void Mixer::musicNext(Quantize at) {
    if (!m->ready) return;
    m->settleMusic();
    m->musicNext(at);
}

Handle Mixer::stinger(std::string_view event, Quantize at, std::initializer_list<Param> params) {
    const Handle h = m->request(event, false, {}, params);
    Voice* v = m->voiceOf(h);
    const MusicTrack* cur = m->current();
    if (v) v->stinger = true;
    if (v && cur && at != Quantize::Immediate) v->startAt = m->boundary(*cur, at);
    return h;
}

MusicInfo Mixer::music() const {
    MusicInfo info;
    if (!m->ready) return info;
    const uint64_t frame = m->engineFrame();
    const MusicTrack *playing = nullptr, *next = nullptr;
    for (const auto& t : m->tracks) {
        if (t->start <= frame && frame < t->end) playing = t.get();
        else if (t->start > frame && t->end == UINT64_MAX) next = t.get();
    }
    if (next) info.next = next->name;
    if (m->musicWait) { // not even about to start, for want of its file
        const MusicWait& w = *m->musicWait;
        info.next = w.list ? w.first : w.name;
        if (!playing) {
            info.track = std::exchange(info.next, {});
            if (w.list) info.playlist = w.name;
            return info;
        }
    }
    if (!playing) {
        std::swap(info.track, info.next); // only a track about to start
        if (next) info.playlist = next->playlist;
        return info;
    }
    info.track = playing->name;
    info.playlist = playing->playlist;
    const MusicDef* d = m->findMusic(playing->name);
    if (d && playing->graph) {
        MusicInfo known = m->sectionInfo(*playing, *d);
        known.track = std::move(info.track);
        known.next = std::move(info.next);
        known.playlist = std::move(info.playlist);
        return known;
    }
    if (d) {
        info.bpm = d->bpm;
        info.beatsPerBar = std::max(d->beatsPerBar, 1u);
        const double beats = std::max(static_cast<double>(static_cast<int64_t>(frame) - playing->origin) / m->beatFrames(*d), 0.0);
        info.bar = static_cast<uint32_t>(beats / info.beatsPerBar);
        info.beat = static_cast<float>(std::fmod(beats, static_cast<double>(info.beatsPerBar)));
        ma_uint64 length = 0;
        ma_sound_get_length_in_pcm_frames(&playing->stems[0], &length);
        info.length = static_cast<double>(length) / ma_engine_get_sample_rate(&m->engine);
        info.seconds = m->musicSeconds(*playing, *d, length);
    }
    return info;
}

void Mixer::update(double dt) {
    if (!m->ready) return;
    if (m->telling) {
        m->tell("update() was called by a listener, which does nothing");
        return;
    }
    const double begin = now();
    ++m->updates;
    m->time += dt;
#if defined(__APPLE__) && TARGET_OS_IPHONE
    // A phone call or the background stopped the device (miniaudio's interruption handler). Updates go on only in front, so start it again
    if (ma_device* const device = ma_engine_get_device(&m->engine); device && (m->retryDevice -= dt) <= 0.0 && !ma_device_is_started(device)) {
        m->retryDevice = 0.5;
        ma_engine_start(&m->engine);
    }
#endif
    for (Subtitle& s : m->subtitles) s.secondsLeft -= static_cast<float>(dt);
    std::erase_if(m->subtitles, [](const Subtitle& s) { return s.secondsLeft <= 0.0f; });
    m->stats.playsThisFrame = m->stats.culledThisFrame = 0;
    for (uint32_t i = 0; i < m->headCount; ++i) {
        Head& h = m->heads[i];
        follow(h.velocity, h.last, h.position, dt);
        ma_engine_listener_set_velocity(&m->engine, i, h.velocity.x, h.velocity.y, -h.velocity.z);
    }
    if (!m->rooms.empty())
        for (uint32_t i = 0; i < m->headCount; ++i) m->rooms.look(m->heads[i].view, m->heads[i].position);
    if (!m->streams.empty() && m->surround()) m->turnStreams();
    m->listenToBuses();
    if (m->auditioning) m->audition(dt);
    if (!m->loading.empty() || !m->leaving.empty()) m->runLoads();
    if (!m->ahead.empty()) m->runReads();
    m->updateLines();
    m->startPending();
    m->followLeaders();
    m->manageVoices(dt);
    m->runActions(*this); // what they start begins with the next update
    if (!m->tails.empty()) m->runTails();
    m->timeLineSubtitle();
    if (m->speaks) m->talk(dt);
    if (m->oldEvents > 0) m->dropOld();
    m->updateMusic(dt);
    m->updateMix(dt);
    if (!m->retired.empty()) std::erase_if(m->retired, [&](const auto& r) { return m->gate.passed(r.first); });
    if (!m->vfs.held.empty()) m->vfs.held.clear(); // whoever needed them has them open
    m->stats.clipBytes = m->clipBytes;
    m->stats.streamBytes = 0;
    std::erase_if(m->streamed, [&](const StreamedFile& s) {
        const FileBytes b = s.bytes.lock();
        if (b) m->stats.streamBytes += b->size();
        return !b;
    });
    m->watchVoices();
    m->stats.updateMs = (now() - begin) * 1000.0;
    m->tellListeners(); // last: they may do anything, even shut the mixer down
}

uint64_t Mixer::render(float* out, uint64_t frames) {
    if (!m->ready || !m->desc.noDevice) return 0;
    ma_uint64 read = 0;
    m->gate.between(); // what update() just started begins with the first frame
    m->cpu.begin();
    if (ma_engine_read_pcm_frames(&m->engine, out, frames, &read) != MA_SUCCESS) return 0;
    m->cpu.end(read, ma_engine_get_sample_rate(&m->engine));
    return read;
}

Handle Mixer::playFile(const std::string& file, float volume, double from, bool loop) {
    if (!m->ready || file.empty()) return {};
    m->setAudition(file, std::max(volume, 0.0f), loop);
    const Handle h = m->request(kAuditionEvent, false, {}, {});
    seek(h, from);
    return h;
}

bool Mixer::peaks(const std::string& file, uint32_t bins, std::vector<float>& out, double& seconds) const {
    out.clear();
    seconds = 0.0;
    if (bins == 0 || file.empty() || m->tooBig(file)) return false;
    ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, 0);
    useDecoders(config, m->desc.decoders);
    ma_decoder decoder;
    std::vector<uint8_t> bytes;
    if (m->inWhole() && !m->readWhole(file, bytes)) return false;
    const ma_result opened = m->inWhole() ? ma_decoder_init_memory(bytes.data(), bytes.size(), &config, &decoder)
                                          : ma_decoder_init_file(file.c_str(), &config, &decoder);
    if (opened != MA_SUCCESS) return false;
    ma_uint64 total = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &total) != MA_SUCCESS || total == 0) {
        ma_decoder_uninit(&decoder);
        return false;
    }
    out.assign(bins, 0.0f);
    float buffer[2048];
    for (ma_uint64 at = 0; at < total;) {
        ma_uint64 got = 0;
        ma_decoder_read_pcm_frames(&decoder, buffer, std::min<ma_uint64>(2048, total - at), &got);
        if (got == 0) break;
        for (ma_uint64 i = 0; i < got; ++i) {
            float& bin = out[static_cast<size_t>((at + i) * bins / total)];
            bin = std::max(bin, std::min(std::fabs(buffer[i]), 1.0f));
        }
        at += got;
    }
    seconds = static_cast<double>(total) / decoder.outputSampleRate;
    ma_decoder_uninit(&decoder);
    return true;
}

std::vector<std::string> Mixer::eventNames() const {
    std::vector<std::string> names;
    for (const EventInfo& e : m->events)
        if (e.def.name != kAuditionEvent) names.push_back(e.def.name);
    return names;
}

const EventDef* Mixer::event(std::string_view name) const {
    const EventInfo* e = m->find(name);
    return e ? &e->def : nullptr;
}

void Mixer::voices(std::vector<VoiceInfo>& out) const {
    out.clear();
    if (!m->ready) return;
    for (uint32_t i = 0; i < kVoiceSlots; ++i) {
        const Voice& v = m->voices[i];
        if (!v.used || v.pending) continue;
        out.push_back({v.eventName, !v.real, m->loops(v), v.audibility, v.distance, m->time - v.startTime, v.occlusion, v.waiting, v.paused, m->handleOf(i),
                       v.hdr == 1.0f ? 0.0f : 20.0f * std::log10(std::max(v.hdr, 1e-6f)), v.head, m->rooms.name(v.room), v.occlusion, v.detour.on && v.detour.viaPortal, v.spread,
                       v.spatial ? placeOf(v) : Vec3{}, m->clipName(v)});
    }
}

void Mixer::setProfiling(bool on) {
    if (on == m->cpu.on.load(std::memory_order_relaxed)) return;
    m->cpu.load = m->cpu.loadMax = m->cpu.voices = 0.0f; // of the last time
    m->cpu.overruns = 0;
    for (const auto& b : m->buses)
        for (std::atomic<float>& us : b->fx.meters.us) us = 0.0f;
    m->cpu.on.store(on, std::memory_order_relaxed);
}

CpuInfo Mixer::cpu() const {
    CpuInfo out;
    if (!m->ready || !m->cpu.on.load(std::memory_order_relaxed)) return out;
    out.load = m->cpu.load;
    out.loadMax = m->cpu.loadMax;
    out.voicesUs = m->cpu.voices;
    out.overruns = m->cpu.overruns;
    for (const auto& b : m->buses) {
        const auto us = [&](int part) { return b->fx.meters.us[part].load(std::memory_order_relaxed); };
        out.buses.push_back({b->name, us(BusMeter::Filter), us(BusMeter::Eq), us(BusMeter::Compressor), us(BusMeter::Echo), us(BusMeter::Reverb), us(BusMeter::Limiter),
                             us(BusMeter::Effects), us(BusMeter::kParts)});
    }
    return out;
}

void Mixer::globalParams(std::vector<std::pair<std::string, float>>& out) const {
    out.clear();
    for (const GivenParam& p : m->globals)
        if (p.state.empty()) out.emplace_back(p.name, p.value);
}

void Mixer::heard(std::vector<float>& out) const {
    out.clear();
    if (m->ready) m->ring.read(out);
}

const std::deque<CullInfo>& Mixer::culls() const { return m->culls; }

void Mixer::buses(std::vector<BusInfo>& out) const {
    out.clear();
    for (size_t i = 0; i < m->buses.size(); ++i) {
        const Bus& b = *m->buses[i];
        out.push_back({b.name, b.volume, b.fx.peak.load(std::memory_order_relaxed), b.mix, i ? m->buses[b.parent]->name : std::string(), b.duck,
                       b.snapshot, b.lowpass, b.reverb, b.fx.limiterOn.load(std::memory_order_relaxed),
                       b.fx.limiterGain.load(std::memory_order_relaxed), b.fx.compressorOn.load(std::memory_order_relaxed),
                       b.fx.compressorGain.load(std::memory_order_relaxed), {}, {}, b.driven});
        for (size_t s = 0; s < b.sendOut.size(); ++s)
            if (b.sendOut[s]) out.back().sends.push_back({b.def.sends[s].bus, b.sendAmount[s]});
        for (const EffectDef& e : b.def.effects) {
            const Chain::Slot* const slot = b.chain ? b.chain->find(e.id) : nullptr; // none: more than play, or its recording is missing
            out.back().effects.push_back({e.id, e.kind, slot && slot->on.load(std::memory_order_relaxed), slot ? slot->gain.load(std::memory_order_relaxed) : 1.0f});
        }
    }
}

void Mixer::setLoudnessMeter(bool on) {
    if (!m->ready || on == m->buses[0]->fx.loudnessOn.load(std::memory_order_relaxed)) return;
    if (on) resetLoudness();
    m->buses[0]->fx.loudnessOn.store(on, std::memory_order_release);
}

void Mixer::resetLoudness() {
    if (!m->ready) return;
    publishLoudness(m->buses[0]->fx, {});
    m->buses[0]->fx.loudnessReset.store(true, std::memory_order_release);
}

LoudnessInfo Mixer::loudness() const {
    LoudnessInfo i;
    if (!m->ready || !m->buses[0]->fx.loudnessOn.load(std::memory_order_relaxed)) return i;
    float* const fields[6] = {&i.momentary, &i.shortTerm, &i.integrated, &i.maxMomentary, &i.truePeak, &i.seconds};
    for (int k = 0; k < 6; ++k) *fields[k] = m->buses[0]->fx.loudness[k].load(std::memory_order_relaxed);
    return i;
}

const Stats& Mixer::stats() const { return m->stats; }

uint32_t Mixer::sampleRate() const { return m->ready ? ma_engine_get_sample_rate(&m->engine) : 0; }

uint32_t Mixer::channels() const { return m->ready ? ma_engine_get_channels(&m->engine) : 0; }

uint32_t Mixer::maxVoices() const { return m->desc.maxVoices; }

} // namespace mkaudio
