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
    uintptr_t writer=0;
    bool stamped=false,uncleared=false;
    bool same_shape(const DepthRival& o) const {
        return width==o.width && height==o.height && format==o.format && samples==o.samples;
    }
};

// May this one inherit the evidence of the last pictures? Only if it is the
// single accepted buffer of its shape, with dominant scene geometry.
inline bool depth_heir(std::span<const DepthRival> picture,size_t index) {
    if (index>=picture.size() || !picture[index].accepted) return false;
    const auto& me=picture[index];
    for (size_t i=0;i<picture.size();++i) {
        const auto& other=picture[i];
        if (i==index || !me.same_shape(other)) continue;
        if (other.accepted || other.vertices>me.vertices) return false;
        if (other.draws>me.draws) {
            // A secondary pass can issue many small draws into retained
            // contents. It cannot provide a fresh scene of its own. Only
            // discount its draw count for a dominant, stamped writer.
            if (!me.stamped || !me.writer || other.writer!=me.writer || !other.uncleared ||
                !me.vertices || other.vertices>me.vertices/2) return false;
        }
    }
    return true;
}
} // namespace sj3d
