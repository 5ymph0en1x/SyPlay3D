// How a game lays its depth out.
#pragma once

namespace sj3d {

struct DepthLayout {
    bool reversed = false;         // 1 is near, 0 is far
    // The range that things held against the camera have for themselves, in the
    // depth buffer's own values. Equal = there is none.
    float own_from = 0.0f, own_to = 0.0f;

    DepthLayout(bool reversed_ = false, float from = 0.0f, float to = 0.0f)
        : reversed(reversed_), own_from(from), own_to(to) {}
    bool operator==(const DepthLayout&) const = default;
};

}  // namespace sj3d
