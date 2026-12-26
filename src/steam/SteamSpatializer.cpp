// Steam Audio's HRTF behind mkaudio::Spatializer
#include "mkaudio/SteamSpatializer.h"

#include <phonon.h>

#include <algorithm>
#include <climits>
#include <string>
#include <utility>

namespace mkaudio {
namespace {

// The context and the table. Effects hold it, so it outlives a Spatializer that is opened again or let go
struct Table {
    IPLContext context = nullptr;
    IPLHRTF hrtf = nullptr;
    IPLAudioSettings audio{};

    Table() = default;
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;
    ~Table() {
        if (hrtf) iplHRTFRelease(&hrtf);
        if (context) iplContextRelease(&context);
    }
};

class Effect final : public SpatialEffect {
public:
    Effect(std::shared_ptr<const Table> table, IPLBinauralEffect effect) : m_table(std::move(table)), m_effect(effect) {}
    Effect(const Effect&) = delete;
    Effect& operator=(const Effect&) = delete;
    ~Effect() override { iplBinauralEffectRelease(&m_effect); }

    void process(const float* mono, float* const* out, uint32_t frames, const SpatialSource& source) noexcept override {
        float* in[] = {const_cast<float*>(mono)}; // it only reads it
        float* ears[] = {out[0], out[1]};
        IPLAudioBuffer from{1, static_cast<IPLint32>(frames), in}, to{2, static_cast<IPLint32>(frames), ears};
        IPLBinauralEffectParams params{};
        params.direction = {source.direction.x, source.direction.y, -source.direction.z}; // ahead is -z there
        params.interpolation = source.cheap ? IPL_HRTFINTERPOLATION_NEAREST : IPL_HRTFINTERPOLATION_BILINEAR;
        params.spatialBlend = source.blend;
        params.hrtf = m_table->hrtf;
        iplBinauralEffectApply(m_effect, &params, &from, &to);
    }
    void reset() noexcept override { iplBinauralEffectReset(m_effect); }

private:
    std::shared_ptr<const Table> m_table;
    IPLBinauralEffect m_effect;
};

class Steam final : public Spatializer {
public:
    explicit Steam(std::vector<uint8_t> sofa) : m_sofa(std::move(sofa)) {}

    const char* name() const override { return "Steam Audio"; }

    bool open(uint32_t rate, uint32_t block, uint32_t channels, std::string& error) override {
        if (m_table && m_table->audio.samplingRate == static_cast<IPLint32>(rate) && m_table->audio.frameSize == static_cast<IPLint32>(block) && channels == 2) return true;
        m_table = nullptr;
        const auto refuse = [&](const char* why) {
            error = why;
            return false;
        };
        if (channels != 2) return refuse("headphones have two channels");
        if (m_sofa.empty() || m_sofa.size() > INT_MAX) return refuse("no SOFA file");
        auto table = std::make_shared<Table>();
        IPLContextSettings context{};
        context.version = STEAMAUDIO_VERSION;
        context.simdLevel = IPL_SIMDLEVEL_SSE2; // NEON has the same number. The code for more isn't in the library
        if (iplContextCreate(&context, &table->context) != IPL_STATUS_SUCCESS) return refuse("Steam Audio didn't start");
        table->audio.samplingRate = static_cast<IPLint32>(rate);
        table->audio.frameSize = static_cast<IPLint32>(block);
        IPLHRTFSettings hrtf{};
        hrtf.type = IPL_HRTFTYPE_SOFA; // never the built-in table: it isn't in the library
        hrtf.sofaData = m_sofa.data();
        hrtf.sofaDataSize = static_cast<int>(m_sofa.size());
        hrtf.volume = 1.0f;
        hrtf.normType = IPL_HRTFNORMTYPE_NONE;
        if (iplHRTFCreate(table->context, &table->audio, &hrtf, &table->hrtf) != IPL_STATUS_SUCCESS) return refuse("the SOFA file can't be used");
        m_table = std::move(table);
        return true;
    }

    std::unique_ptr<SpatialEffect> create() override {
        if (!m_table) return nullptr;
        IPLAudioSettings audio = m_table->audio;
        IPLBinauralEffectSettings settings{};
        settings.hrtf = m_table->hrtf;
        IPLBinauralEffect effect = nullptr;
        if (iplBinauralEffectCreate(m_table->context, &audio, &settings, &effect) != IPL_STATUS_SUCCESS) return nullptr;
        return std::make_unique<Effect>(m_table, effect);
    }

private:
    std::vector<uint8_t> m_sofa; // stays: another rate needs it again
    std::shared_ptr<const Table> m_table;
};

} // namespace

std::shared_ptr<Spatializer> steamSpatializer(std::vector<uint8_t> sofa) { return std::make_shared<Steam>(std::move(sofa)); }

} // namespace mkaudio
