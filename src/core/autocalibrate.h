// AutoCalibrate sees pixels, never the executable name or a reference profile.
#pragma once

#include <memory>

#include "core/frame_file.h"
#include "core/layer_analysis.h"
#include "core/profile.h"

namespace sj3d {

struct Calibration {
    Profile learned;
    int pictures = 0, opaque = 0, flat = 0, duplicates = 0, scenes = 0;
    int reversed = 0, layers = 0, clean = 0;
    LayerVotes flip_y, linear;
    int fitted = 0, checked = 0, confirmed = 0, markers = 0;
    std::vector<int> validation_frames;  // 1-based positions for a later comparison
    float alignment = 0, uncorrected = 0;
    int sight_frames = 0, sight_pixels = 0;
    float near_low = 0, near_high = 0;
    int hdr_frames = 0;
    float highlight = 0;
    bool usable() const { return learned.sight_y || learned.curve_y || learned.convergence; }
};

class AutoCalibrate {
public:
    AutoCalibrate();
    ~AutoCalibrate();
    // No image retained. Feed a single game in chronological order.
    void observe(const FrameData& frame);
    Calibration result() const;
    static float alignment(const FrameData& frame, float curve_x, float curve_y);

private:
    struct State;
    std::unique_ptr<State> state_;
};

std::filesystem::path calibration_path(const std::string& executable);
// Apply measured fields only. Leave preference keys to the supplied profile.
void overlay_calibration(Profile& base, const Profile& measured);
std::string calibration_report(const Calibration& result);
// Atomic replacement of a generated file only. Never save a failed calibration.
void save_calibration(const std::filesystem::path& path, const Calibration& result);

// An older Local profile can acquire missing layer decisions without a
// second full calibration. Collect only small, already available probes.
class LayerReview {
public:
    explicit LayerReview(const std::filesystem::path& path);
    bool observe(const LayerAnalysis& a);
    bool save_missing() const;
private:
    static constexpr size_t goal=16;
    std::filesystem::path path_;
    std::filesystem::file_time_type stamp_;
    std::vector<uint64_t> seen_;
    LayerVotes depth_, blend_;
};

}  // namespace sj3d
