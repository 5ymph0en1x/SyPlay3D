#pragma once
#include "core/bubble_lab.h"
#include <array>
#include <cstdint>
#include <type_traits>

namespace sj3d {
// Sparse current tangent planes in sensor coordinates. q and slopes only
// gate a scalar power adjustment. Never textures or an admission decision.
struct SurfaceHints {
    static constexpr int cols=32, rows=18, count=cols*rows;
    struct Patch { float q,du,dv,support; };
    struct Tag {
        uint64_t picture, stamp, token;
        uint32_t generation,width,height,dw,dh,reversed;
        uint32_t sync,tracked,hidden,restored,near_count,usable;
        uint32_t walls,lower,upper;
    } tag{};
    std::array<Patch,count> patches{};
    BubbleReading lab{};
};
static_assert(sizeof(SurfaceHints::Patch)==16 && std::is_trivially_copyable_v<SurfaceHints>);
} // namespace sj3d
