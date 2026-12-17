// Where the depth of a game was found, told from one play to the next.
#pragma once
#include <cstdint>

namespace sj3d {
struct DepthRecipe {
    uint32_t site=0, two_queues=0, format=0, samples=1, reversed=0, flipped=0;
    uint32_t width_ratio=0, height_ratio=0;     // of the picture, in thousandths
    bool valid() const {
        return site<7 && format && samples>=1 && samples<=16 && two_queues<2 && reversed<2 && flipped<2 &&
               width_ratio>=100 && width_ratio<=4000 && height_ratio>=100 && height_ratio<=4000;
    }
    bool operator==(const DepthRecipe&) const=default;
};
inline uint32_t size_ratio(uint32_t part, uint32_t whole) {
    return whole ? uint32_t((uint64_t(part)*1000+whole/2)/whole) : 0;
}
} // namespace sj3d
