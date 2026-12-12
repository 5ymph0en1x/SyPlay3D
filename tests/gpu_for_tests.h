#pragma once

#include "core/gpu.h"

namespace sj3d::test {

inline bool& use_warp() {
    static bool warp = false;
    return warp;
}
inline Gpu new_gpu() { return make_gpu(use_warp()); }
// One device for the tests that do not need their own.
inline Gpu& gpu() {
    static Gpu shared = new_gpu();
    return shared;
}

}  // namespace sj3d::test
