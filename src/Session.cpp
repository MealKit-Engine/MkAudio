#include "mkaudio/Session.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <type_traits>

namespace mkaudio {
namespace {

constexpr uint32_t kVersion = 1;
constexpr double kChunkSeconds = 0.999; // so that rounding makes no frame late
constexpr size_t kMaxNames = 65535, kMaxName = 256, kMaxRows = 1024, kMaxDrops = 1024, kMaxAllDrops = 200000;
constexpr size_t kChunkHead = 40; // with its magic and size
constexpr uint32_t kMaxChunkSamples = kSessionSoundRate * 4;
constexpr double kMaxHole = 2.0; // seconds after a frame it still stands for

// ---------------------------------------------------------------- Fields: their names in the file, in the order of SessionRow::values
enum : uint32_t { kTotals, kMusic, kBuses, kVoices, kParams };
const char* const kTables[] = {"totals", "music", "buses", "voices", "params"};
static_assert(std::size(kTables) == kSessionTables);

enum : uint32_t { kReal, kVirtual, kPlays, kCulled, kClipBytes, kStreamBytes, kUpdateUs };
enum : uint32_t { kTrack, kNext, kSection, kNextSection, kPlaylist, kBpm, kBeatsPerBar, kBar, kBeat, kSeconds, kLength, kNextIn };
enum : uint32_t { kParent, kBusFlags, kVolume, kPeak, kMix, kDuck, kSnapshot, kLowpass, kLimiterGain, kCompressorGain };
enum : uint32_t { kEvent, kVoiceFlags, kAudibility, kDistance, kBorn, kOcclusion, kHdr, kListener, kBlocked, kRoom, kX, kY, kZ, kSpread };
const std::vector<const char*>& fieldsOf(uint32_t table) {
    static const std::vector<const char*> kFields[kSessionTables] = {
        {"real", "virtual", "plays", "culled", "clipBytes", "streamBytes", "updateUs"},
        {"track", "next", "section", "nextSection", "playlist", "bpm100", "beatsPerBar", "bar", "beat1000", "ms", "lengthMs", "nextInMs"},
        {"parent", "flags", "volume", "peak", "mix", "duck", "snapshot", "lowpassHz", "limiterGain", "compressorGain"}, // gains in 1/10000
        {"event", "flags", "audibility", "distanceCm", "bornCs", "occlusion1000", "hdr100", "listener", "blocked1000", "room", "xCm", "yCm", "zCm", "spread10"},
        {"bits"}, // of the float
    };
    return kFields[table];
}
constexpr int64_t kBusReverb = 1, kBusLimiter = 2, kBusCompressor = 4;
constexpr int64_t kIsVirtual = 1, kIsLoop = 2, kIsWaiting = 4, kIsPaused = 8, kViaPortal = 16;

int64_t steps(double value, double per) { return std::isfinite(value) ? static_cast<int64_t>(std::llround(std::clamp(value * per, -1e15, 1e15))) : 0; }
float back(int64_t value, double per) { return static_cast<float>(static_cast<double>(value) / per); }

// ---------------------------------------------------------------- Bytes
template <class T>
void put(std::string& out, T value) { // little endian
    using U = std::make_unsigned_t<T>;
    for (size_t i = 0; i < sizeof(T); ++i) out += static_cast<char>(static_cast<unsigned char>(static_cast<uint64_t>(static_cast<U>(value)) >> (8 * i)));
}
void putDouble(std::string& out, double value) { put(out, std::bit_cast<uint64_t>(value)); }
void putVar(std::string& out, uint64_t value) {
    for (; value >= 0x80; value >>= 7) out += static_cast<char>(static_cast<unsigned char>(value | 0x80));
    out += static_cast<char>(value);
}
uint64_t zigzag(int64_t v) { return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63); }
int64_t unzigzag(uint64_t v) { return static_cast<int64_t>((v >> 1) ^ (~(v & 1) + 1)); }

struct Bytes { // reads. After the end everything is 0 and ok is false
    const char* data = nullptr;
    size_t left = 0;
    bool ok = true;

    void fail() {
        ok = false;
        left = 0;
    }
    void skip(size_t size) {
        data += size;
        left -= size;
    }
    template <class T>
    T take() {
        if (left < sizeof(T)) {
            fail();
            return T{};
        }
        uint64_t v = 0;
        for (size_t i = 0; i < sizeof(T); ++i) v |= static_cast<uint64_t>(static_cast<unsigned char>(data[i])) << (8 * i);
        skip(sizeof(T));
        return static_cast<T>(v);
    }
    double real() { return std::bit_cast<double>(take<uint64_t>()); }
    uint64_t var() {
        uint64_t v = 0;
        for (uint32_t shift = 0; shift < 64; shift += 7) {
            const uint64_t b = take<uint8_t>();
            v |= (b & 0x7F) << shift;
            if ((b & 0x80) == 0) return v;
        }
        fail();
        return 0;
    }
    std::string_view text(size_t size) {
        if (left < size) {
            fail();
            return {};
        }
        const std::string_view s(data, size);
        skip(size);
        return s;
    }
};

// ---------------------------------------------------------------- IMA ADPCM: 4 bits a sample
constexpr int kStepSizes[] = {7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
                              50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
                              337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
                              2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
                              15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
constexpr int kLastStep = static_cast<int>(std::size(kStepSizes)) - 1;
static_assert(kLastStep == 88);

void turnAdpcm(int code, int& predictor, int& index) {
    constexpr int kTurns[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    const int step = kStepSizes[index];
    int change = step >> 3;
    if (code & 4) change += step;
    if (code & 2) change += step >> 1;
    if (code & 1) change += step >> 2;
    predictor = std::clamp(code & 8 ? predictor - change : predictor + change, -32768, 32767);
    index = std::clamp(index + kTurns[code & 7], 0, kLastStep);
}
int toAdpcm(int sample, int& predictor, int& index) {
    int away = sample - predictor, code = 0, step = kStepSizes[index];
    if (away < 0) {
        code = 8;
        away = -away;
    }
    for (int bit = 4; bit > 0; bit >>= 1, step >>= 1)
        if (away >= step) {
            code |= bit;
            away -= step;
        }
    turnAdpcm(code, predictor, index);
    return code;
}

// ---------------------------------------------------------------- Frames: for each table the keys that went, and the rows that are new or changed
void sortRows(SessionRows& rows) {
    std::stable_sort(rows.begin(), rows.end(), [](const SessionRow& a, const SessionRow& b) { return a.key < b.key; });
    rows.erase(std::unique(rows.begin(), rows.end(), [](const SessionRow& a, const SessionRow& b) { return a.key == b.key; }), rows.end());
    if (rows.size() > kMaxRows) rows.resize(kMaxRows);
}

void writeTable(std::string& out, const SessionRows& was, const SessionRows& now, uint32_t fields) {
    std::string gone, changed;
    uint64_t goneCount = 0, changedCount = 0, goneKey = 0, changedKey = 0;
    size_t old = 0;
    const auto went = [&] {
        putVar(gone, was[old].key - goneKey);
        goneKey = was[old].key;
        ++goneCount;
        ++old;
    };
    for (const SessionRow& row : now) {
        while (old < was.size() && was[old].key < row.key) went();
        const SessionRow* const before = old < was.size() && was[old].key == row.key ? &was[old++] : nullptr;
        uint64_t mask = 0;
        for (uint32_t f = 0; f < fields; ++f)
            if (row.values[f] != (before ? before->values[f] : 0)) mask |= uint64_t{1} << f;
        if (before && mask == 0) continue;
        putVar(changed, row.key - changedKey);
        changedKey = row.key;
        ++changedCount;
        putVar(changed, mask);
        for (uint32_t f = 0; f < fields; ++f)
            if ((mask >> f) & 1) putVar(changed, zigzag(row.values[f] - (before ? before->values[f] : 0)));
    }
    while (old < was.size()) went();
    putVar(out, goneCount);
    out += gone;
    putVar(out, changedCount);
    out += changed;
}

// rows null: a table that isn't known, only passed over. fields: which of ours each field of the file is
bool readTable(Bytes& in, SessionRows* rows, const std::vector<int>& fields) {
    const auto at = [&](uint64_t k) { return std::lower_bound(rows->begin(), rows->end(), k, [](const SessionRow& r, uint64_t value) { return r.key < value; }); };
    uint64_t count = in.var(), key = 0;
    for (uint64_t i = 0; i < count && in.ok; ++i) {
        key += in.var();
        if (!rows || !in.ok) continue;
        const auto row = at(key);
        if (row == rows->end() || row->key != key) return false;
        rows->erase(row);
    }
    count = in.var();
    key = 0;
    for (uint64_t i = 0; i < count && in.ok; ++i) {
        key += in.var();
        const uint64_t mask = in.var();
        if (fields.size() < 64 && (mask >> fields.size()) != 0) return false;
        SessionRow* row = nullptr;
        if (rows && in.ok) {
            auto place = at(key);
            if (place == rows->end() || place->key != key) {
                if (rows->size() >= kMaxRows) return false;
                SessionRow fresh;
                fresh.key = key;
                place = rows->insert(place, fresh);
            }
            row = &*place;
        }
        for (size_t f = 0; f < fields.size(); ++f) {
            if (((mask >> f) & 1) == 0) continue;
            const int64_t change = unzigzag(in.var());
            if (!row || fields[f] < 0) continue;
            int64_t& v = row->values[fields[f]];
            v = static_cast<int64_t>(static_cast<uint64_t>(v) + static_cast<uint64_t>(change)); // a broken file may go over
        }
    }
    return in.ok;
}

} // namespace

// ---------------------------------------------------------------- Recorder
size_t SessionRecorder::Chunk::size() const { return kChunkHead + data.size() + sound.size(); }

void SessionRecorder::Chunk::write(std::string& out) const {
    out += "MKSC";
    put(out, static_cast<uint32_t>(size() - 8));
    put(out, static_cast<uint32_t>(number));
    putDouble(out, time);
    put(out, frames);
    put(out, static_cast<uint32_t>(data.size()));
    put(out, static_cast<int16_t>(predictor));
    put(out, static_cast<int16_t>(index));
    put(out, samples);
    put(out, uint32_t{0}); // for later
    out += data;
    out += sound;
}

void SessionRecorder::start(const SessionLimits& limits) {
    const SessionLimits asked = limits;
    *this = SessionRecorder();
    m_limits = asked;
    m_limits.framesPerSecond = std::isfinite(asked.framesPerSecond) ? std::clamp(asked.framesPerSecond, 1.0f, 60.0f) : 30.0f;
    m_names.emplace_back(); // 0: no name
    m_nameOf.emplace(std::string(), 0u);
    m_on = true;
}

void SessionRecorder::stop() {
    if (m_on) close();
    m_on = false;
}

double SessionRecorder::seconds() const { return m_chunks.empty() ? 0.0 : m_chunks.back().last - m_chunks.front().time; }

uint64_t SessionRecorder::bytes() const { return m_bytes + (m_open ? m_chunks.back().size() : 0); }

uint32_t SessionRecorder::nameOf(std::string_view text) {
    std::string name(text.substr(0, kMaxName));
    if (const auto at = m_nameOf.find(name); at != m_nameOf.end()) return at->second;
    if (m_names.size() >= kMaxNames) return 0;
    const auto id = static_cast<uint32_t>(m_names.size());
    m_names.push_back(name);
    m_nameOf.emplace(std::move(name), id);
    return id;
}

void SessionRecorder::look(const Mixer& mixer, double time, SessionRows (&now)[kSessionTables]) {
    SessionRow totals;
    const Stats& stats = mixer.stats();
    totals.values[kReal] = stats.realVoices;
    totals.values[kVirtual] = stats.virtualVoices;
    totals.values[kPlays] = stats.playsThisFrame;
    totals.values[kCulled] = stats.culledThisFrame;
    totals.values[kClipBytes] = static_cast<int64_t>(stats.clipBytes);
    totals.values[kStreamBytes] = static_cast<int64_t>(stats.streamBytes);
    totals.values[kUpdateUs] = steps(static_cast<double>(stats.updateMs), 1000.0);
    now[kTotals].push_back(totals);

    const MusicInfo m = mixer.music();
    if (!m.track.empty() || !m.next.empty()) {
        SessionRow r;
        r.values[kTrack] = nameOf(m.track);
        r.values[kNext] = nameOf(m.next);
        r.values[kSection] = nameOf(m.section);
        r.values[kNextSection] = nameOf(m.nextSection);
        r.values[kPlaylist] = nameOf(m.playlist);
        r.values[kBpm] = steps(static_cast<double>(m.bpm), 100.0);
        r.values[kBeatsPerBar] = m.beatsPerBar;
        r.values[kBar] = m.bar;
        r.values[kBeat] = steps(static_cast<double>(m.beat), 1000.0);
        r.values[kSeconds] = steps(static_cast<double>(m.seconds), 1000.0);
        r.values[kLength] = steps(static_cast<double>(m.length), 1000.0);
        r.values[kNextIn] = steps(static_cast<double>(m.nextIn), 1000.0);
        now[kMusic].push_back(r);
    }

    std::vector<BusInfo> buses;
    mixer.buses(buses);
    for (const BusInfo& b : buses) {
        SessionRow r;
        r.key = nameOf(b.name);
        r.values[kParent] = nameOf(b.parent);
        r.values[kBusFlags] = (b.reverb ? kBusReverb : 0) | (b.limiter ? kBusLimiter : 0) | (b.compressor ? kBusCompressor : 0);
        r.values[kVolume] = steps(static_cast<double>(b.volume), 1e4);
        r.values[kPeak] = steps(static_cast<double>(b.peak), 1e4);
        r.values[kMix] = steps(static_cast<double>(b.mix), 1e4);
        r.values[kDuck] = steps(static_cast<double>(b.duck), 1e4);
        r.values[kSnapshot] = steps(static_cast<double>(b.snapshot), 1e4);
        r.values[kLowpass] = steps(static_cast<double>(b.lowpass), 1.0);
        r.values[kLimiterGain] = steps(static_cast<double>(b.limiterGain), 1e4);
        r.values[kCompressorGain] = steps(static_cast<double>(b.compressorGain), 1e4);
        now[kBuses].push_back(r);
    }

    std::vector<VoiceInfo> voices;
    mixer.voices(voices);
    for (const VoiceInfo& v : voices) {
        SessionRow r;
        r.key = static_cast<uint64_t>(v.handle.index) << 32 | v.handle.generation;
        r.values[kEvent] = nameOf(v.event);
        r.values[kVoiceFlags] = (v.virtualVoice ? kIsVirtual : 0) | (v.loop ? kIsLoop : 0) | (v.waiting ? kIsWaiting : 0) | (v.paused ? kIsPaused : 0) | (v.viaPortal ? kViaPortal : 0);
        r.values[kAudibility] = steps(static_cast<double>(v.audibility), 1e4);
        r.values[kDistance] = steps(static_cast<double>(v.distance), 100.0);
        r.values[kBorn] = steps(time - static_cast<double>(v.age), 100.0); // stays the same, the age wouldn't
        r.values[kOcclusion] = steps(static_cast<double>(v.occlusion), 1000.0);
        r.values[kHdr] = steps(static_cast<double>(v.hdr), 100.0);
        r.values[kListener] = v.listener;
        r.values[kBlocked] = steps(static_cast<double>(v.blocked), 1000.0);
        r.values[kRoom] = nameOf(v.room);
        r.values[kX] = steps(static_cast<double>(v.position.x), 100.0);
        r.values[kY] = steps(static_cast<double>(v.position.y), 100.0);
        r.values[kZ] = steps(static_cast<double>(v.position.z), 100.0);
        r.values[kSpread] = steps(static_cast<double>(v.spread), 10.0);
        now[kVoices].push_back(r);
    }

    std::vector<std::pair<std::string, float>> params;
    mixer.globalParams(params);
    for (const auto& [name, value] : params) {
        SessionRow r;
        r.key = nameOf(name);
        r.values[0] = static_cast<int64_t>(std::bit_cast<uint32_t>(value));
        now[kParams].push_back(r);
    }
    for (SessionRows& rows : now) sortRows(rows);
}

void SessionRecorder::add(const Mixer& mixer, double time) {
    if (!m_on || !std::isfinite(time) || (m_begun && time <= m_time)) return;
    // The mixer keeps only the last drops, so they are taken every time. A smaller number: it was opened again
    if (const std::deque<CullInfo>& culls = mixer.culls(); !culls.empty()) {
        if (!m_begun) m_drop = culls.back().number;
        else if (culls.back().number < m_drop) m_drop = 0;
        for (const CullInfo& c : culls)
            if (c.number > m_drop && m_drops.size() < kMaxDrops) m_drops.emplace_back(nameOf(c.event), nameOf(c.reason));
        m_drop = culls.back().number;
    }
    if (m_begun && time - m_time < 1.0 / static_cast<double>(m_limits.framesPerSecond) - 0.002) return;
    if (!m_begun) m_begin = time;
    m_begun = true;
    m_time = time;

    if (m_limits.audio) hear(mixer, time); // from the frame before to this one, so it goes behind that one
    if (m_open && time - m_chunks.back().time >= kChunkSeconds) close();
    if (!m_open) {
        Chunk c;
        c.number = m_chunks.empty() ? 0 : m_chunks.back().number + 1;
        c.time = c.last = time;
        c.predictor = m_predictor;
        c.index = m_index;
        m_chunks.push_back(std::move(c));
        m_open = true;
        for (SessionRows& rows : m_was) rows.clear(); // it starts with everything
    }
    SessionRows now[kSessionTables];
    look(mixer, time, now);
    Chunk& chunk = m_chunks.back();
    chunk.last = time;
    ++chunk.frames;
    putVar(chunk.data, static_cast<uint64_t>(steps(time - chunk.time, 1e6)));
    for (uint32_t t = 0; t < kSessionTables; ++t) {
        writeTable(chunk.data, m_was[t], now[t], static_cast<uint32_t>(fieldsOf(t).size()));
        m_was[t] = std::move(now[t]);
    }
    putVar(chunk.data, m_drops.size());
    for (const auto& [event, reason] : m_drops) {
        putVar(chunk.data, event);
        putVar(chunk.data, reason);
    }
    m_drops.clear();
}

void SessionRecorder::hear(const Mixer& mixer, double time) {
    mixer.heard(m_heard);
    const double since = time - m_heardAt;
    m_heardAt = time;
    if (!m_open) return; // the first frame: this was before the recording
    // Not more than there was time for (and what a device takes at once), or all that follows would come late
    const double most = (since + 0.1) * static_cast<double>(mixer.sampleRate());
    if (static_cast<double>(m_heard.size()) > most) m_heard.erase(m_heard.begin(), m_heard.end() - static_cast<std::ptrdiff_t>(most));
    Chunk& chunk = m_chunks.back();
    const double rate = std::max(static_cast<double>(mixer.sampleRate()), 1000.0), step = rate / static_cast<double>(kSessionSoundRate);
    const auto keep = static_cast<float>(1.0 - std::exp(-6.283185307179586 * std::min(9000.0 / rate, 0.45))); // four soft poles, against what would fold back
    for (float x : m_heard) {
        if (!std::isfinite(x)) x = 0.0f;
        for (float& pole : m_low) {
            pole += (x - pole) * keep;
            x = pole;
        }
        for (; m_soundAt < 1.0; m_soundAt += step) { // between the sample before and this one
            if (chunk.samples >= kMaxChunkSamples) continue;
            const double y = static_cast<double>(m_soundWas) + static_cast<double>(x - m_soundWas) * m_soundAt;
            const int code = toAdpcm(static_cast<int>(std::lround(std::clamp(y, -1.0, 1.0) * 32767.0)), m_predictor, m_index);
            if (chunk.samples % 2 == 0) chunk.sound += static_cast<char>(code);
            else chunk.sound.back() = static_cast<char>(static_cast<unsigned char>(static_cast<unsigned char>(chunk.sound.back()) | (code << 4)));
            ++chunk.samples;
        }
        m_soundAt -= 1.0;
        m_soundWas = x;
    }
}

void SessionRecorder::close() {
    if (!m_open) return;
    m_open = false;
    m_bytes += m_chunks.back().size();
    trim();
}

void SessionRecorder::trim() {
    const double end = m_chunks.back().last;
    for (Chunk& c : m_chunks) {
        if (end - c.time <= static_cast<double>(kSessionSoundSeconds)) break;
        m_bytes -= c.sound.size();
        c.sound = std::string();
        c.samples = 0;
    }
    while (m_chunks.size() > 1 && (m_bytes > m_limits.maxBytes || end - m_chunks.front().time > static_cast<double>(m_limits.maxSeconds))) {
        m_bytes -= m_chunks.front().size();
        m_chunks.pop_front();
    }
}

std::string SessionRecorder::head() const {
    std::string rest;
    const auto text = [&](std::string_view s) {
        put(rest, static_cast<uint16_t>(s.size()));
        rest += s;
    };
    putDouble(rest, m_begin);
    put(rest, uint32_t{kSessionSoundRate});
    put(rest, static_cast<uint8_t>(kSessionTables));
    for (uint32_t t = 0; t < kSessionTables; ++t) {
        text(kTables[t]);
        put(rest, static_cast<uint8_t>(fieldsOf(t).size()));
        for (const char* field : fieldsOf(t)) text(field);
    }
    put(rest, static_cast<uint32_t>(m_names.size()));
    for (const std::string& name : m_names) text(name);
    std::string out = "MKAS";
    put(out, uint32_t{kVersion});
    put(out, static_cast<uint32_t>(rest.size()));
    return out + rest;
}

std::string SessionRecorder::save() const {
    std::string out = head();
    out.reserve(out.size() + static_cast<size_t>(bytes()));
    for (const Chunk& c : m_chunks) c.write(out);
    return out;
}

std::string SessionRecorder::chunks(uint64_t from, size_t maxBytes, uint64_t& first, uint64_t& next) const {
    std::string out;
    const uint64_t begin = dropped(), end = begin + m_chunks.size() - (m_open ? 1 : 0); // the numbers have no holes
    first = next = std::clamp(from, begin, end);
    for (; next < end; ++next) {
        const Chunk& c = m_chunks[static_cast<size_t>(next - begin)];
        if (!out.empty() && out.size() + c.size() > maxBytes) break;
        c.write(out);
    }
    return out;
}

// ---------------------------------------------------------------- Reader
const std::string& SessionReader::name(int64_t id) const {
    static const std::string kNone;
    return id >= 0 && static_cast<uint64_t>(id) < m_names.size() ? m_names[static_cast<size_t>(id)] : kNone;
}

// frame(time, tables) for each frame, false ends it. Returns false for a broken chunk
template <class Frame>
bool SessionReader::frames(const Chunk& chunk, Frame&& frame, std::vector<std::pair<uint32_t, uint32_t>>* drops) const {
    Bytes in{m_bytes.data() + chunk.at, chunk.size};
    SessionRows tables[kSessionTables];
    double last = -1.0;
    for (uint32_t f = 0; f < chunk.frames; ++f) {
        const double at = static_cast<double>(in.var()) * 1e-6;
        if (!in.ok || at <= last || at > 1e6) return false;
        last = at;
        for (size_t t = 0; t < m_tables.size(); ++t)
            if (!readTable(in, m_tables[t] >= 0 ? &tables[m_tables[t]] : nullptr, m_fields[t])) return false;
        const uint64_t count = in.var();
        if (count > kMaxDrops) return false;
        if (drops) drops->clear();
        for (uint64_t i = 0; i < count; ++i) {
            const uint64_t event = std::min<uint64_t>(in.var(), kMaxNames), reason = std::min<uint64_t>(in.var(), kMaxNames);
            if (drops) drops->emplace_back(static_cast<uint32_t>(event), static_cast<uint32_t>(reason));
        }
        if (!in.ok) return false;
        if (!frame(chunk.time + at, tables)) return true;
    }
    return in.left == 0;
}

bool SessionReader::open(std::string bytes, std::string& error) {
    *this = SessionReader();
    m_bytes = std::move(bytes);
    const auto refuse = [&](const char* why) {
        error = why;
        *this = SessionReader();
        return false;
    };
    constexpr const char* kBroken = "the file is broken";
    constexpr const char* kCut = "the file is cut off";
    Bytes in{m_bytes.data(), m_bytes.size()};
    if (in.text(4) != "MKAS") return refuse("not a recording of MkAudio");
    if (in.take<uint32_t>() != kVersion) return refuse("made by another version of MkAudio");
    const std::string_view rest = in.text(in.take<uint32_t>());
    if (!in.ok) return refuse(kCut);
    Bytes h{rest.data(), rest.size()};
    const auto text = [&] {
        const size_t size = h.take<uint16_t>();
        if (size > kMaxName) h.fail();
        return std::string(h.text(size));
    };
    m_begin = h.real();
    if (h.take<uint32_t>() != kSessionSoundRate) return refuse(kBroken);
    const uint32_t tables = h.take<uint8_t>();
    for (uint32_t t = 0; t < tables && h.ok; ++t) {
        const std::string table = text();
        int ours = -1;
        for (uint32_t i = 0; i < kSessionTables; ++i)
            if (table == kTables[i] && std::find(m_tables.begin(), m_tables.end(), static_cast<int>(i)) == m_tables.end()) ours = static_cast<int>(i);
        m_tables.push_back(ours);
        const uint32_t count = h.take<uint8_t>();
        if (count > 64) return refuse(kBroken);
        std::vector<int>& fields = m_fields.emplace_back();
        for (uint32_t f = 0; f < count && h.ok; ++f) {
            const std::string field = text();
            fields.push_back(-1);
            if (ours < 0) continue;
            const std::vector<const char*>& known = fieldsOf(static_cast<uint32_t>(ours));
            for (size_t i = 0; i < known.size(); ++i)
                if (field == known[i]) fields.back() = static_cast<int>(i);
        }
    }
    const uint32_t names = h.take<uint32_t>();
    if (names > kMaxNames) return refuse(kBroken);
    for (uint32_t i = 0; i < names && h.ok; ++i) m_names.push_back(text());
    if (!h.ok || !std::isfinite(m_begin)) return refuse(kBroken);

    int64_t number = -1;
    std::vector<std::pair<uint32_t, uint32_t>> drops;
    while (in.left > 0) {
        const std::string_view magic = in.text(4);
        if (!in.ok) return refuse(kCut);
        if (magic != "MKSC") return refuse(kBroken);
        const std::string_view body = in.text(in.take<uint32_t>());
        if (!in.ok) return refuse(kCut);
        Bytes b{body.data(), body.size()};
        Chunk c;
        const int64_t own = b.take<uint32_t>();
        c.time = c.last = b.real();
        c.frames = b.take<uint32_t>();
        c.size = b.take<uint32_t>();
        int predictor = b.take<int16_t>(), index = b.take<int16_t>();
        const uint32_t samples = b.take<uint32_t>();
        b.take<uint32_t>(); // for later
        const std::string_view data = b.text(c.size), sound = b.text((static_cast<size_t>(samples) + 1) / 2);
        if (!b.ok || own <= number || !std::isfinite(c.time) || std::fabs(c.time) > 1e9 || c.frames == 0 || c.frames > c.size || index < 0 || index > kLastStep || samples > kMaxChunkSamples ||
            (!m_chunks.empty() && c.time <= m_chunks.back().last))
            return refuse(kBroken);
        number = own;
        c.at = static_cast<size_t>(data.data() - m_bytes.data());
        const auto took = [&](double time, const SessionRows(&)[kSessionTables]) {
            c.last = time;
            for (const auto& [event, reason] : drops) m_drops.push_back({time, name(event), name(reason)});
            return m_drops.size() <= kMaxAllDrops; // a few bytes each in the file, but not here
        };
        if (!frames(c, took, &drops) || m_drops.size() > kMaxAllDrops) return refuse(kBroken);
        m_chunks.push_back(c);
        // The sound is one piece up to the end: silence where some is missing, and after a long hole it starts over
        if (samples == 0) continue;
        if (m_sound.empty()) m_soundFrom = c.time;
        const double place = std::max((c.time - m_soundFrom) * static_cast<double>(kSessionSoundRate), 0.0), off = place - static_cast<double>(m_sound.size());
        if (off > 5.0 * static_cast<double>(kSessionSoundRate)) {
            m_sound.clear();
            m_soundFrom = c.time;
        } else if (std::fabs(off) > 0.05 * static_cast<double>(kSessionSoundRate)) { // samples were lost: back in time with the frames
            m_sound.resize(static_cast<size_t>(place), 0.0f);
        }
        if (m_sound.size() > size_t{kSessionSoundRate} * 1200) return refuse(kBroken);
        for (uint32_t i = 0; i < samples; ++i) {
            const int two = static_cast<unsigned char>(sound[i / 2]);
            turnAdpcm(i % 2 ? two >> 4 : two & 15, predictor, index);
            m_sound.push_back(static_cast<float>(predictor) / 32768.0f);
        }
    }
    if (m_chunks.empty()) return refuse("nothing was recorded");
    return true;
}

bool SessionReader::read(double time, SessionFrame& out) const {
    out = SessionFrame();
    const double until = time + 1e-6; // the file has whole microseconds
    auto at = std::upper_bound(m_chunks.begin(), m_chunks.end(), until, [](double t, const Chunk& c) { return t < c.time; });
    if (at == m_chunks.begin()) return false;
    --at;
    if (time - at->last > kMaxHole) return false;
    SessionRows found[kSessionTables];
    double when = at->time;
    const auto take = [&](double t, const SessionRows(&tables)[kSessionTables]) {
        if (t > until) return false;
        when = t;
        for (uint32_t i = 0; i < kSessionTables; ++i) found[i] = tables[i];
        return true;
    };
    frames(*at, take, nullptr);
    out.time = when;
    if (!found[kTotals].empty()) {
        const int64_t* const v = found[kTotals][0].values;
        out.stats.realVoices = static_cast<uint32_t>(v[kReal]);
        out.stats.virtualVoices = static_cast<uint32_t>(v[kVirtual]);
        out.stats.playsThisFrame = static_cast<uint32_t>(v[kPlays]);
        out.stats.culledThisFrame = static_cast<uint32_t>(v[kCulled]);
        out.stats.clipBytes = static_cast<uint64_t>(v[kClipBytes]);
        out.stats.streamBytes = static_cast<uint64_t>(v[kStreamBytes]);
        out.stats.updateMs = static_cast<decltype(out.stats.updateMs)>(static_cast<double>(v[kUpdateUs]) / 1000.0);
    }
    if (!found[kMusic].empty()) {
        const int64_t* const v = found[kMusic][0].values;
        MusicInfo& m = out.music;
        m.track = name(v[kTrack]);
        m.next = name(v[kNext]);
        m.section = name(v[kSection]);
        m.nextSection = name(v[kNextSection]);
        m.playlist = name(v[kPlaylist]);
        m.bpm = back(v[kBpm], 100.0);
        m.beatsPerBar = static_cast<uint32_t>(v[kBeatsPerBar]);
        m.bar = static_cast<uint32_t>(v[kBar]);
        m.beat = back(v[kBeat], 1000.0);
        m.seconds = static_cast<decltype(m.seconds)>(static_cast<double>(v[kSeconds]) / 1000.0);
        m.length = static_cast<decltype(m.length)>(static_cast<double>(v[kLength]) / 1000.0);
        m.nextIn = static_cast<decltype(m.nextIn)>(static_cast<double>(v[kNextIn]) / 1000.0);
    }
    const auto has = [](int64_t flags, int64_t flag) { return (flags & flag) != 0; };
    for (const SessionRow& r : found[kBuses]) {
        const int64_t* const v = r.values;
        BusInfo b;
        b.name = name(static_cast<int64_t>(r.key));
        b.parent = name(v[kParent]);
        b.reverb = has(v[kBusFlags], kBusReverb);
        b.limiter = has(v[kBusFlags], kBusLimiter);
        b.compressor = has(v[kBusFlags], kBusCompressor);
        b.volume = back(v[kVolume], 1e4);
        b.peak = back(v[kPeak], 1e4);
        b.mix = back(v[kMix], 1e4);
        b.duck = back(v[kDuck], 1e4);
        b.snapshot = back(v[kSnapshot], 1e4);
        b.lowpass = back(v[kLowpass], 1.0);
        b.limiterGain = back(v[kLimiterGain], 1e4);
        b.compressorGain = back(v[kCompressorGain], 1e4);
        out.buses.push_back(std::move(b));
    }
    for (const SessionRow& r : found[kVoices]) {
        const int64_t* const v = r.values;
        VoiceInfo i;
        i.handle.index = static_cast<uint32_t>(r.key >> 32); // tells the sounds of a recording apart, no mixer knows it
        i.handle.generation = static_cast<uint32_t>(r.key);
        i.event = name(v[kEvent]);
        i.virtualVoice = has(v[kVoiceFlags], kIsVirtual);
        i.loop = has(v[kVoiceFlags], kIsLoop);
        i.waiting = has(v[kVoiceFlags], kIsWaiting);
        i.paused = has(v[kVoiceFlags], kIsPaused);
        i.viaPortal = has(v[kVoiceFlags], kViaPortal);
        i.audibility = back(v[kAudibility], 1e4);
        i.distance = back(v[kDistance], 100.0);
        i.age = static_cast<decltype(i.age)>(std::max(when - static_cast<double>(v[kBorn]) / 100.0, 0.0));
        i.occlusion = back(v[kOcclusion], 1000.0);
        i.hdr = back(v[kHdr], 100.0);
        i.listener = static_cast<uint32_t>(v[kListener]);
        i.blocked = back(v[kBlocked], 1000.0);
        i.room = name(v[kRoom]);
        i.position = {back(v[kX], 100.0), back(v[kY], 100.0), back(v[kZ], 100.0)};
        i.spread = back(v[kSpread], 10.0);
        out.voices.push_back(std::move(i));
    }
    for (const SessionRow& r : found[kParams]) out.params.emplace_back(name(static_cast<int64_t>(r.key)), std::bit_cast<float>(static_cast<uint32_t>(r.values[0])));
    return true;
}

} // namespace mkaudio
