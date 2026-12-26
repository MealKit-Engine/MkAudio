#pragma once

// Effects in a free order (EffectDef): a chain of them, on a bus or on one playing sound. The main thread builds a chain with all it needs and hands it over
// as a pointer; from then on it only stores values. The audio thread runs it and allocates nothing
#include "mkaudio/EventParts.h"

#include "Convolver.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace mkaudio {

// One effect. Works on interleaved samples in place, two channels or more (BusEffects.h)
struct Effect {
    virtual ~Effect() = default;
    virtual void process(float* samples, uint32_t frames, uint32_t channels, const float* values) = 0; // values: in the order of effectKeys, within their ranges
    virtual void clear() = 0;                    // as new: nothing of an old sound is left
    virtual float gain() const { return 1.0f; }  // what a compressor or limiter did in the last call
};

struct Chain {
    struct Slot {
        std::string id;
        EffectKind kind = EffectKind::Eq;
        std::unique_ptr<Effect> effect;
        std::atomic<float> want[kEffectValues] = {}; // moves there over about 20 ms
        std::atomic<bool> on{true};                  // within 10 ms
        std::atomic<float> gain{1.0f};
        double seconds = 0.0; // convolution: of the recording
        // audio thread only
        float now[kEffectValues] = {};
        float wet = 0.0f; // 0..1: how much of it is on
        bool used = false; // it has heard something since it was cleared
    };
    std::vector<std::unique_ptr<Slot>> slots;
    uint32_t rate = 48000, channels = 2;
    // audio thread only
    std::vector<float> dry; // as many frames as it takes at once
    bool fresh = true; // the first values are taken at once

    void process(float* samples, uint32_t frames);
    void part(float* samples, uint32_t frames);
    void clear();           // not while the audio thread uses it
    double ringing() const; // the longest delay in it, seconds: it isn't over before that long a silence
    Slot* find(std::string_view id) const;
};

struct ChainNeeds {
    uint32_t rate = 48000;
    uint32_t channels = 2; // of the samples, 2 to 8
    uint32_t frames = 480; // most of one call of process
    std::function<const std::atomic<float>*(const std::string& bus)> level; // what a sidechain reads
    std::function<std::shared_ptr<const Impulse>(const ClipRef& ir)> impulse; // null: there is none, the effect stays silent
    const std::atomic<bool>* headphones = nullptr; // while it is true `stereo` mixes nothing across: the directions are ears' already
};
uint32_t chainsBuilt(); // since the start (a test)
// The first `most` effects; null without one
std::unique_ptr<Chain> buildChain(const std::vector<EffectDef>& effects, uint32_t most, const ChainNeeds& needs);
bool sameChain(const std::vector<EffectDef>& a, const std::vector<EffectDef>& b); // only values differ, so the chain can stay
void setValue(Chain::Slot& slot, uint32_t key, float value);                      // brought into its range
void setValues(Chain& chain, const std::vector<EffectDef>& effects);

} // namespace mkaudio
