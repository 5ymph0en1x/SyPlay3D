#pragma once

#include "apps/live_calibration.h"

namespace sj3d {

// What the sensor says about the depth, besides the calibration itself.
enum class DepthHint { None, Searching, Intermittent };
DepthHint depth_hint(const std::string& code, bool intermittent);
std::wstring calibration_caption(const CalibrationProgress& progress, bool french,
                                 DepthHint hint = DepthHint::None);

// Drawn at screen depth into both finished eyes, never into a game or analysis texture.
class CalibrationDisplay {
public:
    void set(const CalibrationProgress& progress, bool french, DepthHint hint = DepthHint::None);
    void clear();
    void draw(const Gpu& gpu, const Texture& left, const Texture& right, double now_ms);
private:
    std::optional<CalibrationProgress> state_;
    bool french_ = false;
    DepthHint hint_ = DepthHint::None;
    double first_ms_ = -1;
    ComPtr<ID3D11Texture2D> card_;
    bool linear_ = false;
    UINT width_ = 0, height_ = 0;
};

}  // namespace sj3d
