#pragma once

// Rooms and the openings between them, without sound: which way a sound takes to a listener in another room. Straight lines and rectangles only
#include "mkaudio/Mixer.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace mkaudio {

constexpr uint32_t kMaxPortals = 64; // more aren't used
constexpr uint32_t kMaxWay = 8;      // portals on one way

// What one listener can reach, found from its place. It is kept until that changes: Rooms::look
struct RoomView {
    struct Step { // through a portal in one direction
        float cost = 0.0f;
        int16_t before = -1; // the step before it, -1 = from the listener
        bool reached = false;
    };
    uint64_t version = 0; // of the Rooms, 0 = never looked
    Vec3 ear, from; // where it is, and where it was when it looked
    uint32_t room = 0;
    Step steps[2 * kMaxPortals];
    uint32_t searches = 0; // so far
};

// From a listener to a sound, through one portal or more
struct RoomWay {
    float length = 0.0f;
    float open = 1.0f;  // all portals together
    float bend = 0.0f;  // degrees it turns on the way, up to 180
    Vec3 toward;        // where it comes from for the listener, length 1
    uint32_t portal = 0; // the nearest one
    float volume() const { return open * (1.0f - 0.5f * bend / 180.0f); }
    float lowpass() const; // Hz: 20000 straight ahead, 1500 once it comes back
};

class Rooms {
public:
    void set(std::vector<RoomDef> rooms, std::vector<PortalDef> portals);
    void open(std::string_view name, float amount); // all portals of that name
    bool empty() const { return m_rooms.empty(); }

    uint32_t roomOf(Vec3 point) const; // 0 = outside of all
    const std::string& name(uint32_t room) const { return m_names[room < m_names.size() ? room : 0]; }
    struct Joined {
        uint32_t a = 0, b = 0; // behind and before it. The same: it leads nowhere, and is never used
    };
    Joined joined(uint32_t portal) const { return portal < m_portals.size() ? m_portals[portal].joins : Joined{}; }
    const std::vector<PortalDef>& portals() const { return m_defs; }

    // Searches only when the listener is in another room, went over 0.25 m, or something was changed
    void look(RoomView& view, Vec3 ear) const;
    // The best way to a sound in another room. false: there is none, or it is in the same room
    bool way(const RoomView& view, uint32_t room, Vec3 source, RoomWay& out) const;

private:
    struct Box {
        Vec3 center, half, axes[3];
        float volume = 0.0f;
        uint32_t room = 0;
    };
    struct Portal {
        Vec3 center, right, up, normal;
        float halfWidth = 0.0f, halfHeight = 0.0f, open = 0.0f;
        Joined joins;
        bool usable() const { return joins.a != joins.b && open > 0.001f; }
        Vec3 nearest(Vec3 from, Vec3 to) const; // to the straight line between them
    };
    RoomWay walk(const Portal* const (&through)[kMaxWay], uint32_t count, Vec3 ear, Vec3 source) const;

    std::vector<Box> m_rooms; // the smallest first
    std::vector<std::string> m_names{std::string()};
    std::vector<PortalDef> m_defs;
    std::vector<Portal> m_portals;
    uint64_t m_version = 1;
};

// How a sound in another room is heard: straight through the walls or by the way, whichever is louder
struct RoomHeard {
    float distance = 0.0f, volume = 1.0f, lowpass = 20000.0f; // volume without the distance
    Vec3 position; // where it seems to be: between both directions by their energy, `distance` away
    bool viaPortal = false;
};
// wallVolume, wallLowpass: what comes straight through. byDistance(meters): the volume the event has there. As loud: the way
template <class ByDistance>
RoomHeard heardBetween(Vec3 ear, Vec3 source, float wallVolume, float wallLowpass, const RoomWay& way, ByDistance&& byDistance) {
    const Vec3 to{source.x - ear.x, source.y - ear.y, source.z - ear.z};
    const float straight = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
    const float direct = wallVolume * byDistance(straight), around = way.volume() * byDistance(way.length);
    RoomHeard h;
    h.viaPortal = around >= direct;
    h.distance = h.viaPortal ? way.length : straight;
    h.volume = h.viaPortal ? way.volume() : wallVolume;
    h.lowpass = h.viaPortal ? way.lowpass() : wallLowpass;
    const float a = straight > 1e-4f ? direct * direct / straight : 0.0f, b = around * around;
    Vec3 mean{to.x * a + way.toward.x * b, to.y * a + way.toward.y * b, to.z * a + way.toward.z * b};
    float size = std::sqrt(mean.x * mean.x + mean.y * mean.y + mean.z * mean.z);
    if (!(size > 1e-4f * (direct * direct + b)) || size <= 0.0f) { // neither is heard, or they are opposite
        mean = h.viaPortal ? way.toward : to;
        size = std::max(h.viaPortal ? 1.0f : straight, 1e-4f);
    }
    h.position = {ear.x + mean.x / size * h.distance, ear.y + mean.y / size * h.distance, ear.z + mean.z / size * h.distance};
    return h;
}

} // namespace mkaudio
