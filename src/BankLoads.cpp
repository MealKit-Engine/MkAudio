// Mixer::loadBankAsync: clips are read and decoded beside the game, and update() takes them over. All that belongs to the mixer changes there only; a job
// knows its ClipLoad, and Desc::readFile when that may be called from it
#include "MixerImpl.h"

#include <thread>

namespace mkaudio {
namespace {

constexpr uint32_t kSlice = 4096; // frames
constexpr uint32_t kJobs = 2;     // at a time
constexpr uint32_t kReads = 2;    // the same, for whole files
constexpr double kKeepRead = 5.0; // seconds a file that was read stays for who asked for it

} // namespace

ClipLoad::~ClipLoad() {
    close();
    ma_free(pcm, nullptr);
}

void ClipLoad::close() {
    if (std::exchange(open, false)) ma_decoder_uninit(&decoder);
    vfs.kept = {};
    bytes.reset();
}

bool ClipLoad::begin() {
    if (!bytes) return false;
    vfs.kept = {file, bytes};
    if (ma_decoder_init_vfs(&vfs, file.c_str(), &config, &decoder) != MA_SUCCESS) return false;
    open = true;
    channels = decoder.outputChannels;
    ma_uint64 length = 0;
    if (ma_decoder_get_length_in_pcm_frames(&decoder, &length) != MA_SUCCESS || channels == 0) return false;
    if (length == 0) return true; // not known
    const size_t size = sizeof(float) * channels;
    if (length > SIZE_MAX / size) return false;
    pcm = static_cast<float*>(ma_malloc(static_cast<size_t>(length) * size, nullptr));
    if (!pcm) return false;
    std::fill(pcm, pcm + static_cast<size_t>(length) * channels, 0.0f);
    frames = length;
    return true;
}

bool ClipLoad::slice() {
    if (!open && !begin()) return failed = true;
    const uint64_t done = at, all = frames;
    ma_uint64 got = 0;
    ma_result r = MA_AT_END;
    if (all > 0) {
        if (done < all) r = ma_decoder_read_pcm_frames(&decoder, pcm + static_cast<size_t>(done) * channels, std::min<ma_uint64>(kSlice, all - done), &got);
    } else {
        const size_t from = pieces.size();
        pieces.resize(from + size_t{kSlice} * channels);
        r = ma_decoder_read_pcm_frames(&decoder, pieces.data() + from, kSlice, &got);
        pieces.resize(from + static_cast<size_t>(got) * channels);
    }
    at = done + got;
    if (r == MA_SUCCESS && got > 0) return false;
    failed = r != MA_SUCCESS && r != MA_AT_END;
    if (!failed && all == 0) { // now it is
        frames = done + got;
        pcm = pieces.empty() ? nullptr : static_cast<float*>(ma_malloc(pieces.size() * sizeof(float), nullptr));
        failed = pcm == nullptr;
        if (pcm) std::copy(pieces.begin(), pieces.end(), pcm);
        pieces = {};
    }
    close();
    return true;
}

float ClipLoad::part() const {
    const uint64_t all = frames.load(std::memory_order_relaxed);
    return all > 0 ? std::min(static_cast<float>(static_cast<double>(at.load(std::memory_order_relaxed)) / static_cast<double>(all)), 1.0f) : 0.0f;
}

void Mixer::Impl::readFor(ClipLoad& l) const {
    std::vector<uint8_t> read;
    if (readWhole(l.file, read)) l.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(read));
}

void Mixer::Impl::finishLoad(ClipLoad& l) const {
    int state = ClipLoad::Waiting;
    if (l.state.compare_exchange_strong(state, ClipLoad::Running)) { // its job finds nothing to do when it comes
        if (!l.open && !l.bytes) readFor(l);
        while (!l.slice()) {}
        l.state = ClipLoad::Done;
        return;
    }
    while (l.state.load(std::memory_order_acquire) != ClipLoad::Done) std::this_thread::sleep_for(std::chrono::microseconds(200));
}

bool Mixer::Impl::adopt(ClipLoad& l) {
    Clip& c = *clips[l.clip];
    if (c.decoded) return true;
    ma_resource_manager* const manager = engine.pResourceManager;
    bool opened = false;
    if (!l.failed && ma_resource_manager_register_decoded_data(manager, l.file.c_str(), l.pcm, l.frames, ma_format_f32, l.channels, ma_engine_get_sample_rate(&engine)) == MA_SUCCESS) {
        opened = ma_sound_init_from_file(&engine, l.file.c_str(), MA_SOUND_FLAG_DECODE | MA_SOUND_FLAG_NO_SPATIALIZATION, nullptr, nullptr, &c.source) == MA_SUCCESS;
        if (opened) {
            ma_resource_manager_data_buffer_node& node = *c.source.pResourceManagerDataSource->backend.buffer.pNode;
            // From now on the manager frees them, after the last sound with them. A sound that still played the file may have had it there already
            if (node.data.type == ma_resource_manager_data_supply_type_decoded && node.data.backend.decoded.pData == l.pcm) {
                node.data.backend.decoded.decodedFrameCount = l.frames;
                node.isDataOwnedByResourceManager = MA_TRUE;
                l.pcm = nullptr;
            }
        }
        ma_resource_manager_unregister_data(manager, l.file.c_str()); // the source holds it
    }
    if (opened) {
        counted(c);
        return true;
    }
    log(LogLevel::Warn, "cannot decode " + l.file);
    for (BankLoad& b : loading) b.failed.push_back(l.clip); // those without it don't mind
    return false;
}

bool Mixer::Impl::takeLoad(Clip& c) {
    const auto at = std::find_if(loads.begin(), loads.end(), [&](const auto& l) { return clips[l->clip].get() == &c; });
    if (at == loads.end()) return false;
    const std::shared_ptr<ClipLoad> l = *at;
    loads.erase(at);
    loadsMoved = true;
    finishLoad(*l);
    adopt(*l);
    return true;
}

void Mixer::Impl::dropLoad(const std::shared_ptr<ClipLoad>& l) {
    l->dropped = true;
    int state = ClipLoad::Waiting;
    if (!l->state.compare_exchange_strong(state, ClipLoad::Done) && state == ClipLoad::Running) leaving.push_back(l);
}

void Mixer::Impl::forgetLoad(uint32_t clip) {
    for (BankLoad& b : loading) std::erase(b.failed, clip);
    const auto at = std::find_if(loads.begin(), loads.end(), [&](const auto& l) { return l->clip == clip; });
    if (at == loads.end()) return;
    dropLoad(*at);
    loads.erase(at);
}

void Mixer::Impl::dropLoads() {
    loading.clear();
    for (const auto& l : loads) dropLoad(l);
    loads.clear();
    for (const auto& l : leaving) finishLoad(*l); // readFile, the decoders and the bytes belong to somebody who may be gone after this
    leaving.clear();
    for (const auto& a : ahead) {
        int state = ClipLoad::Waiting;
        if (!a->state.compare_exchange_strong(state, ClipLoad::Done)) finishRead(*a);
    }
    ahead.clear();
}

// ---------------------------------------------------------------- Whole files ahead of their use
void Mixer::Impl::readAhead(FileAhead& a) const {
    std::vector<uint8_t> read;
    if (!readWhole(a.path, read)) return;
    a.stamp = stampOf(read);
    a.bytes = std::make_shared<const std::vector<uint8_t>>(std::move(read));
}

void Mixer::Impl::finishRead(FileAhead& a) const {
    int state = ClipLoad::Waiting;
    if (a.state.compare_exchange_strong(state, ClipLoad::Running)) {
        readAhead(a);
        a.state = ClipLoad::Done;
        return;
    }
    while (a.state.load(std::memory_order_acquire) != ClipLoad::Done) std::this_thread::sleep_for(std::chrono::microseconds(200));
}

bool Mixer::Impl::fetched(const std::string& file) {
    if (!readsAhead() || file.empty() || vfs.held.contains(file)) return true;
    for (const auto& a : ahead)
        if (a->path == file) {
            a->wanted = time;
            return a->state.load(std::memory_order_acquire) == ClipLoad::Done;
        }
    if (desc.readFileFixed && std::any_of(streamed.begin(), streamed.end(), [&](const StreamedFile& s) { return s.path == file && !s.bytes.expired(); })) return true;
    ahead.push_back(std::make_shared<FileAhead>());
    ahead.back()->path = file;
    ahead.back()->wanted = time;
    sendReads();
    return false;
}

bool Mixer::Impl::awaits(const Voice& v) {
    if (!readsAhead() || v.startAt > 0) return false;
    const EventInfo& e = events[v.event];
    bool waits = false;
    eachClip(e, [&](uint32_t c) {
        if (e.def.stream || !clips[c]->decoded) waits = !fetched(clips[c]->file) || waits;
    });
    return waits;
}

void Mixer::Impl::sendReads() {
    auto busy = std::count_if(ahead.begin(), ahead.end(), [](const auto& a) { return a->sent && a->state.load(std::memory_order_relaxed) != ClipLoad::Done; });
    for (size_t i = 0; i < ahead.size() && busy < static_cast<std::ptrdiff_t>(kReads); ++i) {
        const std::shared_ptr<FileAhead> a = ahead[i];
        if (std::exchange(a->sent, true)) continue;
        ++busy;
        desc.runJob([this, a] {
            int state = ClipLoad::Waiting;
            if (!a->state.compare_exchange_strong(state, ClipLoad::Running)) return; // the mixer may be gone
            readAhead(*a);
            a->state.store(ClipLoad::Done, std::memory_order_release); // and from here on
        });
    }
}

void Mixer::Impl::runReads() {
    std::erase_if(ahead, [&](const auto& a) { return time - a->wanted > kKeepRead && a->state.load(std::memory_order_acquire) == ClipLoad::Done; });
    sendReads();
}

void Mixer::Impl::planLoads() {
    loadsMoved = true;
    std::vector<bool> wanted(clips.size(), false);
    std::vector<uint32_t> order;
    for (const BankLoad& b : loading)
        for (const EventInfo& e : events) {
            if (e.old || e.def.stream || e.def.bank != b.name) continue;
            eachClip(e, [&](uint32_t c) {
                if (wanted[c] || clips[c]->decoded || std::find(b.failed.begin(), b.failed.end(), c) != b.failed.end()) return;
                wanted[c] = true;
                order.push_back(c);
            });
        }
    std::erase_if(loads, [&](const auto& l) {
        if (wanted[l->clip]) {
            wanted[l->clip] = false; // it is there
            return false;
        }
        dropLoad(l);
        return true;
    });
    for (const uint32_t c : order) {
        if (!wanted[c]) continue;
        if (tooBig(clips[c]->file)) {
            for (BankLoad& b : loading) b.failed.push_back(c);
            continue;
        }
        auto l = std::make_shared<ClipLoad>();
        l->clip = c;
        l->file = clips[c]->file;
        l->config = decoderConfig(ma_engine_get_sample_rate(&engine));
        l->config.resampling = engine.pResourceManager->config.resampling;
        l->vfs.cb = vfs.cb;
        loads.push_back(std::move(l));
    }
}

void Mixer::Impl::finishBanks() {
    loadsMoved = false;
    std::erase_if(loading, [&](const BankLoad& b) {
        bool whole = true;
        for (const EventInfo& e : events)
            if (!e.old && !e.def.stream && e.def.bank == b.name)
                eachClip(e, [&](uint32_t c) { whole = whole && (clips[c]->decoded || std::find(b.failed.begin(), b.failed.end(), c) != b.failed.end()); });
        if (!whole) return false;
        if (!b.name.empty()) loadedBanks.push_back(b.name);
        for (EventInfo& e : events)
            if (e.def.bank == b.name) e.warned = false;
        return true;
    });
}

void Mixer::Impl::runLoads() {
    std::erase_if(leaving, [](const auto& l) { return l->state.load(std::memory_order_acquire) == ClipLoad::Done; });
    const auto over = [&](size_t i) {
        const std::shared_ptr<ClipLoad> l = loads[i];
        loads.erase(loads.begin() + static_cast<std::ptrdiff_t>(i));
        adopt(*l);
        loadsMoved = true;
    };
    for (size_t i = 0; i < loads.size();) {
        if (loads[i]->state.load(std::memory_order_acquire) == ClipLoad::Done) over(i);
        else ++i;
    }
    const bool readHere = desc.readFile && !desc.readFileThreadSafe;
    if (desc.runJob) {
        bool read = false; // one file each time
        auto busy = static_cast<uint32_t>(std::count_if(loads.begin(), loads.end(), [](const auto& l) { return l->sent; }) + static_cast<std::ptrdiff_t>(leaving.size()));
        for (size_t i = 0; i < loads.size() && busy < kJobs; ++i) {
            const std::shared_ptr<ClipLoad> l = loads[i];
            if (l->sent) continue;
            if (readHere) {
                if (std::exchange(read, true)) break;
                readFor(*l);
            }
            l->sent = true;
            ++busy;
            desc.runJob([this, l, readHere] {
                int state = ClipLoad::Waiting;
                if (!l->state.compare_exchange_strong(state, ClipLoad::Running)) return; // the mixer may be gone
                if (!readHere) readFor(*l);
                while (!l->dropped.load(std::memory_order_relaxed) && !l->slice()) {}
                l->close(); // here, not after shutdown(), which waits for Done only
                l->state.store(ClipLoad::Done, std::memory_order_release); // and from here on
            });
        }
    } else if (!loads.empty()) {
        const auto until = CpuMeter::Clock::now() + std::chrono::duration<double, std::milli>(static_cast<double>(std::max(desc.loadBudgetMs, 0.0f)));
        do {
            ClipLoad& l = *loads.front();
            if (!l.open && !l.bytes) readFor(l);
            if (l.slice()) over(0);
        } while (!loads.empty() && CpuMeter::Clock::now() < until);
    }
    if (loadsMoved) finishBanks();
}

void Mixer::loadBankAsync(std::string_view bank) {
    if (!m->ready || m->bankLoaded(bank) || m->isLoading(bank)) return;
    m->loading.push_back({std::string(bank), {}});
    m->planLoads();
    m->finishBanks(); // nothing to load
}

float Mixer::bankProgress(std::string_view bank) const {
    if (bankLoaded(bank)) return 1.0f;
    const auto at = std::find_if(m->loading.begin(), m->loading.end(), [&](const BankLoad& b) { return b.name == bank; });
    if (at == m->loading.end()) return 0.0f;
    std::vector<bool> counted(m->clips.size(), false);
    float done = 0.0f, all = 0.0f;
    for (const EventInfo& e : m->events) {
        if (e.old || e.def.stream || e.def.bank != bank) continue;
        eachClip(e, [&](uint32_t c) {
            if (counted[c]) return;
            counted[c] = true;
            all += 1.0f;
            if (m->clips[c]->decoded || std::find(at->failed.begin(), at->failed.end(), c) != at->failed.end()) {
                done += 1.0f;
                return;
            }
            for (const auto& l : m->loads)
                if (l->clip == c) done += l->part();
        });
    }
    return all > 0.0f ? std::min(done / all, 0.999f) : 0.999f; // 1 is for a loaded one
}

} // namespace mkaudio
