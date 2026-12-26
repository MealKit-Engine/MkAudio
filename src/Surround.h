#pragma once

// 3D sounds on more than two speakers. miniaudio would play them on the subwoofer at full range and on every speaker a little, so there it only makes them
// quieter with the distance, and this node gives them to the speakers: the two beside the direction, by equal power
#include "mkaudio/Mixer.h"

#include "BusEffects.h"
#include "MiniaudioConfig.h"

#include <atomic>
#include <memory>

namespace mkaudio {

// How much each speaker plays. to: the direction as the listener sees it (+x right, +y up, +z ahead), focus: 1 = all of the sound comes from there, 0 = from
// all around. As loud together as a sound ahead is in stereo
void surroundGains(Vec3 to, float focus, uint32_t channels, float (&gains)[kMaxChannels]);

struct SurroundNode {
    ma_node_base base; // first member: miniaudio casts the ma_node* to it
    std::atomic<float> want[kMaxChannels] = {}; // they move there within one chunk
    uint32_t channels = 0;
    bool made = false; // main thread
    // audio thread only
    float now[kMaxChannels] = {};
    bool fresh = true;
    SurroundNode() = default;
    SurroundNode(const SurroundNode&) = delete;
    SurroundNode& operator=(const SurroundNode&) = delete;
    ~SurroundNode(); // the audio thread is done with it after this
    void turn(const float (&gains)[kMaxChannels]);
};
std::unique_ptr<SurroundNode> openSurround(ma_engine& engine, ma_node* to); // attached to `to`; null: miniaudio couldn't
uint32_t surroundsMade(); // since the start (a test: stereo makes none)

} // namespace mkaudio
