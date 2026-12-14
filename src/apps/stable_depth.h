#pragma once

#include <cstdint>

namespace sj3d {

// Count only fresh originals with depth that reached Present. A busy splash
// screen, a static last frame and interpolated frames cannot certify a mode.
class StableDepth {
public:
    bool observe(uint64_t id, double ms, bool depth) {
        if (reported_) return false;
        if (!depth || ms < last_ms_ || ms - last_ms_ > 1000 || id < last_id_) count_ = 0;
        if (!depth || !id || id == last_id_) return false;
        if (!count_) start_ms_ = ms;
        last_ms_ = ms;
        last_id_ = id;
        if (++count_ < 60 || ms - start_ms_ < 5000) return false;
        reported_ = true;
        return true;
    }

private:
    uint64_t last_id_ = 0;
    unsigned count_ = 0;
    double start_ms_ = 0, last_ms_ = 0;
    bool reported_ = false;
};

}  // namespace sj3d
