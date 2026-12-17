// Some games rent their depth textures from a pool: the scene is drawn into
// another one almost every picture. A lineage is what stays the same.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include "core/depth_geometry.h"

namespace sj3d {
struct DepthDefinition {
    uintptr_t queue=0;
    DepthSite site{};
    bool reversed=false;
    uint32_t width=0,height=0,format=0,samples=1;
    bool operator==(const DepthDefinition&) const=default;
};

// Every depth buffer of one picture, whether or not its route was accepted.
struct DepthRival {
    uint32_t width=0,height=0,format=0,samples=1;
    uint32_t draws=0;
    uint64_t vertices=0;
    bool accepted=false;
    bool same_shape(const DepthRival& o) const {
        return width==o.width && height==o.height && format==o.format && samples==o.samples;
    }
};

// May this one inherit the evidence of the last pictures? Only if it is the
// single accepted buffer of its shape, and none of that shape drew more.
inline bool depth_heir(std::span<const DepthRival> picture,size_t index) {
    if (index>=picture.size() || !picture[index].accepted) return false;
    const auto& me=picture[index];
    for (size_t i=0;i<picture.size();++i) {
        const auto& other=picture[i];
        if (i==index || !me.same_shape(other)) continue;
        if (other.accepted || other.draws>me.draws || other.vertices>me.vertices) return false;
    }
    return true;
}
} // namespace sj3d
