#pragma once

#include "apps/live_calibration.h"

namespace sj3d {

// Drawn at screen depth into both finished eyes, never into a game or analysis texture.
class CalibrationDisplay {
public:
    void set(const CalibrationProgress& progress, bool french);
    void clear();
    void draw(const Gpu& gpu, const Texture& left, const Texture& right, double now_ms);
private:
    std::optional<CalibrationProgress> state_;
    bool french_ = false;
    double first_ms_ = -1;
    ComPtr<ID3D11Texture2D> card_;
    UINT width_ = 0, height_ = 0;
};

}  // namespace sj3d
