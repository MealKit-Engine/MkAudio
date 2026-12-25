#include "Rooms.h"

#include <iterator>
#include <limits>

namespace mkaudio {
namespace {

constexpr float kBeside = 0.3f;     // meters before and behind a portal where its rooms are looked up
constexpr float kLookAgain = 0.25f; // meters a listener goes before it looks again
constexpr float kNarrow = 3.0f;     // meters that a half open portal seems longer, so a wider way is taken instead

Vec3 minus(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 along(Vec3 a, Vec3 b, float t) { return {a.x + b.x * t, a.y + b.y * t, a.z + b.z * t}; } // a + b * t
float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
float sizeOf(Vec3 a) { return std::sqrt(dot(a, a)); }
Vec3 unit(Vec3 a, Vec3 other) {
    const float size = sizeOf(a);
    return std::isfinite(size) && size > 1e-6f ? Vec3{a.x / size, a.y / size, a.z / size} : other;
}
Vec3 turned(const Quat& q, Vec3 v) {
    const Vec3 u{q.x, q.y, q.z}, t = cross(u, v), twice{2.0f * t.x, 2.0f * t.y, 2.0f * t.z};
    return along(along(v, twice, q.w), cross(u, twice), 1.0f);
}
bool finite(Vec3 a) { return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z); }

} // namespace

float RoomWay::lowpass() const { return 20000.0f * std::pow(1500.0f / 20000.0f, std::clamp(bend / 180.0f, 0.0f, 1.0f)); }

void Rooms::set(std::vector<RoomDef> rooms, std::vector<PortalDef> portals) {
    m_rooms.clear();
    m_portals.clear();
    m_names.assign(1, std::string());
    m_defs = std::move(portals);
    ++m_version;
    for (const RoomDef& r : rooms) {
        if (!finite(r.center) || !finite(r.half)) continue;
        Box b;
        b.center = r.center;
        b.half = {std::fabs(r.half.x), std::fabs(r.half.y), std::fabs(r.half.z)};
        const float size = std::sqrt(r.rotation.x * r.rotation.x + r.rotation.y * r.rotation.y + r.rotation.z * r.rotation.z + r.rotation.w * r.rotation.w);
        const Quat q = std::isfinite(size) && size > 1e-6f ? Quat{r.rotation.x / size, r.rotation.y / size, r.rotation.z / size, r.rotation.w / size} : Quat{};
        b.axes[0] = turned(q, {1.0f, 0.0f, 0.0f});
        b.axes[1] = turned(q, {0.0f, 1.0f, 0.0f});
        b.axes[2] = turned(q, {0.0f, 0.0f, 1.0f});
        b.volume = b.half.x * b.half.y * b.half.z;
        const auto known = std::find(m_names.begin(), m_names.end(), r.name); // one without a name belongs to the outside
        b.room = static_cast<uint32_t>(known - m_names.begin());
        if (known == m_names.end()) m_names.push_back(r.name);
        m_rooms.push_back(b);
    }
    std::stable_sort(m_rooms.begin(), m_rooms.end(), [](const Box& a, const Box& b) { return a.volume < b.volume; });
    for (const PortalDef& d : m_defs) { // the same places as in m_defs
        Portal& p = m_portals.emplace_back();
        if (!finite(d.center) || !std::isfinite(d.halfWidth) || !std::isfinite(d.halfHeight)) continue; // it joins nothing
        p.center = d.center;
        p.right = unit(d.right, {1.0f, 0.0f, 0.0f});
        p.normal = unit(cross(p.right, d.up), std::fabs(p.right.y) < 0.9f ? unit(cross(p.right, {0.0f, 1.0f, 0.0f}), {0.0f, 0.0f, 1.0f}) : Vec3{0.0f, 0.0f, 1.0f});
        p.up = cross(p.normal, p.right);
        p.halfWidth = std::fabs(d.halfWidth);
        p.halfHeight = std::fabs(d.halfHeight);
        p.open = std::isfinite(d.open) ? std::clamp(d.open, 0.0f, 1.0f) : 1.0f;
        if (m_portals.size() <= kMaxPortals) p.joins = {roomOf(along(p.center, p.normal, -kBeside)), roomOf(along(p.center, p.normal, kBeside))};
    }
}

void Rooms::open(std::string_view name, float amount) {
    if (!std::isfinite(amount)) return;
    amount = std::clamp(amount, 0.0f, 1.0f);
    for (size_t i = 0; i < m_defs.size(); ++i) {
        if (m_defs[i].name != name || m_portals[i].open == amount) continue;
        m_defs[i].open = m_portals[i].open = amount;
        ++m_version;
    }
}

uint32_t Rooms::roomOf(Vec3 point) const {
    for (const Box& b : m_rooms) {
        const Vec3 to = minus(point, b.center);
        if (std::fabs(dot(to, b.axes[0])) <= b.half.x && std::fabs(dot(to, b.axes[1])) <= b.half.y && std::fabs(dot(to, b.axes[2])) <= b.half.z) return b.room;
    }
    return 0;
}

// Dijkstra over portals and the direction one goes through them (step 2 * portal: from a to b, 2 * portal + 1: from b to a), from middle to middle
void Rooms::look(RoomView& view, Vec3 ear) const {
    const uint32_t room = roomOf(ear);
    view.ear = ear;
    if (view.version == m_version && view.room == room && sizeOf(minus(ear, view.from)) <= kLookAgain) return;
    view.version = m_version;
    view.room = room;
    view.from = ear;
    ++view.searches;
    const uint32_t count = 2 * static_cast<uint32_t>(std::min<size_t>(m_portals.size(), kMaxPortals));
    const auto from = [&](uint32_t s) { return s % 2 ? m_portals[s / 2].joins.b : m_portals[s / 2].joins.a; };
    const auto to = [&](uint32_t s) { return s % 2 ? m_portals[s / 2].joins.a : m_portals[s / 2].joins.b; };
    const auto cost = [&](uint32_t s, Vec3 before) { return sizeOf(minus(m_portals[s / 2].center, before)) + kNarrow * (1.0f / m_portals[s / 2].open - 1.0f); };
    constexpr float kFar = std::numeric_limits<float>::max();
    bool done[2 * kMaxPortals] = {};
    for (uint32_t s = 0; s < 2 * kMaxPortals; ++s) {
        view.steps[s] = {kFar, -1, false};
        if (s < count && m_portals[s / 2].usable() && from(s) == room) view.steps[s] = {cost(s, ear), -1, true};
    }
    for (;;) {
        uint32_t best = count;
        for (uint32_t s = 0; s < count; ++s)
            if (view.steps[s].reached && !done[s] && (best == count || view.steps[s].cost < view.steps[best].cost)) best = s;
        if (best == count) return;
        done[best] = true;
        for (uint32_t s = 0; s < count; ++s) {
            if (done[s] || s / 2 == best / 2 || !m_portals[s / 2].usable() || from(s) != to(best)) continue;
            const float c = view.steps[best].cost + cost(s, m_portals[best / 2].center);
            if (c < view.steps[s].cost) view.steps[s] = {c, static_cast<int16_t>(best), true};
        }
    }
}

// Where the line goes through the plane, or, with both on one side, where it would be reflected; then the nearest point of the rectangle
Vec3 Rooms::Portal::nearest(Vec3 from, Vec3 to) const {
    const float a = std::fabs(dot(minus(from, center), normal)), b = std::fabs(dot(minus(to, center), normal));
    const Vec3 on = minus(along(from, minus(to, from), a + b > 1e-6f ? a / (a + b) : 0.5f), center);
    return along(along(center, right, std::clamp(dot(on, right), -halfWidth, halfWidth)), up, std::clamp(dot(on, up), -halfHeight, halfHeight));
}

RoomWay Rooms::walk(const Portal* const (&through)[kMaxWay], uint32_t count, Vec3 ear, Vec3 source) const {
    Vec3 points[kMaxWay + 2];
    points[0] = ear;
    points[count + 1] = source;
    for (uint32_t i = 0; i < count; ++i) points[i + 1] = through[i]->center;
    for (uint32_t round = 0; round < (count > 1 ? 3u : 1u); ++round) // one portal is right at once, several pull each other straight
        for (uint32_t i = 1; i <= count; ++i) points[i] = through[i - 1]->nearest(points[i - 1], points[i + 1]);
    RoomWay w;
    for (uint32_t i = 0; i < count; ++i) w.open *= through[i]->open;
    bool begun = false;
    Vec3 last;
    for (uint32_t i = 0; i <= count; ++i) {
        const Vec3 piece = minus(points[i + 1], points[i]);
        const float size = sizeOf(piece);
        w.length += size;
        if (!(size > 1e-3f)) continue; // someone stands in the portal: it has no direction
        const Vec3 ahead{piece.x / size, piece.y / size, piece.z / size};
        if (begun) w.bend += std::acos(std::clamp(dot(last, ahead), -1.0f, 1.0f)) * 57.29578f;
        else w.toward = ahead;
        begun = true;
        last = ahead;
    }
    if (!begun) w.toward = {0.0f, 0.0f, 1.0f};
    w.bend = std::min(w.bend, 180.0f);
    return w;
}

bool Rooms::way(const RoomView& view, uint32_t room, Vec3 source, RoomWay& out) const {
    if (view.version != m_version || room == view.room) return false;
    float best = 0.0f;
    for (uint32_t s = 0; s < 2 * std::min<size_t>(m_portals.size(), kMaxPortals); ++s) {
        if (!view.steps[s].reached) continue;
        const Joined& joins = m_portals[s / 2].joins;
        if ((s % 2 ? joins.a : joins.b) != room) continue;
        const Portal* through[kMaxWay] = {};
        uint32_t count = 0;
        int step = static_cast<int>(s);
        for (; step >= 0 && count < kMaxWay; step = view.steps[step].before) through[count++] = &m_portals[static_cast<size_t>(step) / 2];
        if (step >= 0) continue; // too long
        std::reverse(through, through + count);
        const RoomWay w = walk(through, count, view.ear, source);
        const float loud = w.volume() / std::max(w.length, 0.1f);
        if (loud <= best) continue;
        best = loud;
        out = w;
        out.portal = static_cast<uint32_t>(through[0] - m_portals.data());
    }
    return best > 0.0f;
}

} // namespace mkaudio
