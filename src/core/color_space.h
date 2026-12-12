// What a game's colours mean.
#pragma once

#include <cstdint>

namespace sj3d {

enum class ColorSpace : uint32_t {
    Sdr = 0,       // BT.709, encoded as sRGB
    ScRgb = 1,     // BT.709, linear, 1.0 = 80 cd/m2
    Pq = 2,        // HDR10: BT.2020, SMPTE ST 2084
};

}  // namespace sj3d
