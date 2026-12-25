#pragma once

// Directions for headphones by Steam Audio. In a library of its own (mkaudio_steam), so that a program without it has none of it
#include "mkaudio/Spatializer.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace mkaudio {

// sofa: a whole SOFA file with measured ears. Its open() reads it, which takes a few hundred ms: do it on another thread, or while loading
std::shared_ptr<Spatializer> steamSpatializer(std::vector<uint8_t> sofa);

} // namespace mkaudio
