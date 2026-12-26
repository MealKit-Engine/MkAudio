// HDR: on a bus with a window, loud sounds push the quiet ones down instead of clipping. How loud a sound is in the world is EventDef::loudness and what
// distance, curves and volume make of it. The loudest one is the top and plays at full level, the others keep their distance to it
#include "MixerImpl.h"

namespace mkaudio {
namespace {

constexpr float kHdrRise = 0.02f; // seconds the top takes to rise
constexpr float kFaintest = 1e-4f;

} // namespace

void Mixer::Impl::dropHdr() {
    if (hdrOn || !hdrMoved) return;
    hdrMoved = false;
    for (uint32_t i = 0; voices && i < kVoiceSlots; ++i) voices[i].hdr = 1.0f;
    for (auto& b : buses) b->top = 0.0f; // a window that comes back starts from nothing
}

void Mixer::Impl::moveHdr(const std::vector<uint32_t>& active, double dt) {
    std::vector<uint32_t> ruler(buses.size(), kMissing); // the nearest bus with a window, the bus itself first
    for (uint32_t i = 0; i < buses.size(); ++i)
        for (uint32_t p = i;; p = buses[p]->parent) {
            if (buses[p]->now.hdrWindow > 0.0f) {
                ruler[i] = p;
                break;
            }
            if (p == 0) break;
        }
    const auto level = [&](const Voice& v, float gain = 1.0f) { return events[v.event].def.loudness + 20.0f * std::log10(std::max(v.audibility * gain, kFaintest)); };
    const auto left = [&](const Voice& v) { // of one that is being stopped. The end part of a timeline doesn't fade
        if (v.live && v.live->timeline && v.live->timeline->ending) return 1.0f;
        const float fade = v.fading ? static_cast<float>(std::clamp((v.fadeEnd - time) / std::max(v.fadeEnd - v.fadeStart, 1e-4), 0.0, 1.0)) : 1.0f;
        return v.live ? fade * v.live->motion.life : fade;
    };
    std::vector<float> aim(buses.size(), 0.0f);
    const uint64_t frame = engineFrame();
    for (const uint32_t i : active) {
        const Voice& v = voices[i];
        const uint32_t bus = ruler[events[v.event].bus];
        if (bus != kMissing && v.startAt <= frame && v.heard > 0.0f) aim[bus] = std::max(aim[bus], level(v, left(v)));
    }
    for (uint32_t i = 0; i < buses.size(); ++i) {
        Bus& b = *buses[i];
        if (b.now.hdrWindow <= 0.0f) {
            b.top = 0.0f;
            continue;
        }
        const float seconds = aim[i] > b.top ? kHdrRise : b.now.hdrRelease;
        b.top = seconds > 0.0f ? b.top + (aim[i] - b.top) * (1.0f - std::exp(-static_cast<float>(dt) / seconds)) : aim[i];
        if (std::fabs(b.top - aim[i]) < 0.001f) b.top = aim[i];
    }
    for (const uint32_t i : active) {
        Voice& v = voices[i];
        const uint32_t bus = ruler[events[v.event].bus];
        if (bus == kMissing) {
            v.hdr = 1.0f;
            continue;
        }
        const float top = buses[bus]->top, loud = level(v);
        // One above the top (which is still rising) plays at full level. The others: exactly 1 when neither is there, so nothing changes
        v.hdr = loud > top ? 1.0f / std::max(v.audibility, kFaintest) : std::pow(10.0f, (events[v.event].def.loudness - top) / 20.0f);
        v.audibility = loud < top - buses[bus]->now.hdrWindow ? 0.0f : v.audibility * v.hdr;
    }
}

void Mixer::hdr(std::vector<HdrInfo>& out) const {
    out.clear();
    if (!m->ready || !m->hdrOn) return;
    for (const auto& b : m->buses)
        if (b->now.hdrWindow > 0.0f) out.push_back({b->name, b->top, b->now.hdrWindow});
}

} // namespace mkaudio
