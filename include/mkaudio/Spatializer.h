#pragma once

// Directions for headphones, for Desc::spatializer. MkAudio itself has none (it pans); SteamSpatializer.h is one, and a program can bring its own
#include "mkaudio/Mixer.h"

#include <cstdint>
#include <memory>
#include <string>

namespace mkaudio {

struct SpatialSource {
    Vec3 direction{0.0f, 0.0f, 1.0f}; // of length 1, as the listener sees it: +x right, +y up, +z ahead
    float blend = 1.0f;               // 0 = from nowhere, as loud in both ears
    bool cheap = false;               // one of many, far away: it may be less exact
};

// One playing sound. Made and deleted by the main thread, used by the audio thread in between
class SpatialEffect {
public:
    virtual ~SpatialEffect() = default;
    // out: the two ears. frames is always the `block` of open()
    virtual void process(const float* mono, float* const* out, uint32_t frames, const SpatialSource& source) noexcept = 0;
    virtual void reset() noexcept = 0; // forgets what it heard
};

class Spatializer { // main thread
public:
    virtual ~Spatializer() = default;
    virtual const char* name() const = 0;
    // Before create(), and again when the output device was opened again. false: panning goes on, and error says why in the log
    virtual bool open(uint32_t rate, uint32_t block, uint32_t channels, std::string& error) = 0;
    virtual std::unique_ptr<SpatialEffect> create() = 0; // null: this sound is panned
};
inline constexpr uint32_t kSpatialBlock = 256; // frames, 5.3 ms at 48 kHz: such a sound is heard that much later

} // namespace mkaudio
