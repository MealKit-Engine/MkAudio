#pragma once

// Edits about space without any drawing: the cone of an event, curves by distance, walls and their materials, and the surfaces the scenes of a
// project name.
#include "Shorthand.h"
#include "mkaudio/Events.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <istream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace mkaudio::tool {

// ---------------------------------------------------------------- Cone

inline bool hasCone(const EventDef& e) { return e.coneInner < 360.0f; }

// How much of the outside is heard at this many degrees off the front: 0 inside the inner angle, 1 outside the outer one. The angles are whole ones,
// so half of each lies on either side
inline float coneOutside(const EventDef& e, float degrees) {
    if (!hasCone(e)) return 0.0f;
    const float inner = e.coneInner * 0.5f, outer = std::max(e.coneOuter, e.coneInner) * 0.5f;
    if (outer <= inner) return std::fabs(degrees) > inner ? 1.0f : 0.0f;
    return std::clamp((std::fabs(degrees) - inner) / (outer - inner), 0.0f, 1.0f);
}
// Whole degrees, and the outer angle never inside the inner one: the one that moves takes the other along. An inner angle of 360 is no cone at all,
// so a drag stops before it
inline constexpr float kWidestCone = 359.0f;
inline void setConeAngle(EventDef& e, bool outer, float degrees) {
    const float v = std::clamp(std::round(degrees), 0.0f, outer ? 360.0f : kWidestCone);
    if (outer) e.coneOuter = v, e.coneInner = std::min(e.coneInner, v);
    else e.coneInner = v, e.coneOuter = std::max(e.coneOuter, v);
}

// ---------------------------------------------------------------- Curves by distance

// The parameter that measures the distance, if there is one
inline const ParamDef* distanceParam(const EventDef& e) {
    const auto at = std::find_if(e.params.begin(), e.params.end(), [](const ParamDef& p) { return p.source == ParamSource::Distance; });
    return at == e.params.end() ? nullptr : &*at;
}
inline bool hasDistanceCurve(const EventDef& e, const std::string& target) {
    return std::any_of(e.params.begin(), e.params.end(), [&](const ParamDef& p) { return p.source == ParamSource::Distance && curveOf(e, p.name, target) >= 0; });
}
// Ready curves: highs go with the distance ("lowpass"), no direction up close ("flat"), wide up close ("spread"), more of a send far away
// ("send.<bus>"). False: that curve is there already
inline bool addDistanceCurve(EventDef& e, const std::string& target) {
    if (hasDistanceCurve(e, target)) return false;
    declareParam(e); // else the short form and the curves would be two places to look at
    if (!distanceParam(e)) {
        ParamDef p;
        p.name = freeId(e, "distance");
        p.source = ParamSource::Distance;
        p.max = std::max(e.maxDistance, 1.0f);
        e.params.push_back(std::move(p));
    }
    const ParamDef& p = *distanceParam(e);
    const float near = std::clamp(e.minDistance, p.min, p.min + (p.max - p.min) * 0.5f), far = p.max;
    CurveDef c;
    c.from = p.name;
    c.target = target;
    if (target == "lowpass") c.points = {{near, 20000.0f, CurveShape::Exp}, {far, 2500.0f, CurveShape::Linear}};
    else if (target == "flat") c.points = {{near, 1.0f, CurveShape::Linear}, {near + (far - near) * 0.1f, 0.0f, CurveShape::Linear}};
    else if (target == "spread") c.points = {{near, 180.0f, CurveShape::Linear}, {near + (far - near) * 0.25f, 0.0f, CurveShape::Linear}};
    else c.points = {{near, 0.1f, CurveShape::Linear}, {far, 1.0f, CurveShape::Linear}};
    e.curves.push_back(std::move(c));
    return true;
}

// ---------------------------------------------------------------- Walls

inline const MaterialDef* materialIn(const EventFile& file, std::string_view name) {
    const auto at = std::find_if(file.materials.begin(), file.materials.end(), [&](const MaterialDef& m) { return m.name == name; });
    return at == file.materials.end() ? nullptr : &*at;
}
// What the game passes for one wall. No such material: what the event itself says about walls (setOcclusion with a number)
inline Occlusion wallOf(const MaterialDef& m, float blocked) {
    Occlusion o;
    o.blocked = blocked;
    o.volume = m.volume;
    o.lowpass = m.lowpass >= 20000.0f ? 0.0f : m.lowpass;
    return o;
}

// The names after "field surface" in the text of a scene
inline void surfacesIn(std::istream& scene, std::vector<std::string>& names) {
    std::string line;
    while (std::getline(scene, line)) {
        size_t at = line.find_first_not_of(" \t");
        constexpr std::string_view kField = "field surface ";
        if (at == std::string::npos || line.compare(at, kField.size(), kField) != 0) continue;
        std::string name = line.substr(at + kField.size());
        at = name.find_first_not_of(" \t");
        name = at == std::string::npos ? std::string() : name.substr(at, name.find_last_not_of(" \t\r") + 1 - at);
        if (name.size() > 1 && name.front() == '"' && name.back() == '"') name = name.substr(1, name.size() - 2);
        if (!name.empty() && std::find(names.begin(), names.end(), name) == names.end()) names.push_back(name);
    }
}
// Of all scenes and prefabs under a folder, sorted
inline std::vector<std::string> sceneSurfaces(const std::filesystem::path& assets) {
    std::vector<std::string> names;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(assets, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        std::error_code is;
        const std::filesystem::path kind = it->path().extension();
        if ((kind != ".scene" && kind != ".prefab") || !it->is_regular_file(is)) continue;
        std::ifstream in(it->path(), std::ios::binary);
        surfacesIn(in, names);
    }
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace mkaudio::tool
