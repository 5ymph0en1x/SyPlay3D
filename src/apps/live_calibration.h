#pragma once

#include <array>
#include <future>

#include "bridge/consumer.h"
#include "core/autocalibrate.h"
#include "core/gpu.h"

namespace sj3d {

enum class CalibrationPhase { Waiting, Scenes, Hud, NoDepth, Applied, Inconclusive, Loaded, Error };

struct CalibrationProgress {
    static constexpr int goal = 16, limit = 60;
    CalibrationPhase phase = CalibrationPhase::Waiting;
    int scenes = 0, hud = 0, pictures = 0;
    bool operator==(const CalibrationProgress&) const = default;
    static bool complete(const Calibration& r) {
        return r.pictures >= limit || (r.scenes >= goal && (!r.layers || r.sight_frames >= goal));
    }
    bool done() const {
        return phase == CalibrationPhase::Applied || phase == CalibrationPhase::Inconclusive ||
               phase == CalibrationPhase::Loaded || phase == CalibrationPhase::Error;
    }
    std::string message() const;
};

// One frame in flight, scheduled after Present. Only the render thread
// touches the immediate context. The worker reads mapped staging memory.
class LiveCalibration {
public:
    LiveCalibration(const Gpu& gpu, std::filesystem::path destination);
    ~LiveCalibration();
    // Call until a final result is returned. A null frame polls pending work.
    std::optional<Calibration> tick(const BridgeFrame* frame, double now_ms);
    // Called instead of tick while the game draws its own two views: they come without
    // depth and miss nothing. What was gathered stays, the wait for depth begins again.
    void rest();
    // Read on the render thread only. The worker publishes via the future.
    const CalibrationProgress& progress() const { return progress_; }

private:
    struct Copy {
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC desc{};
        D3D11_MAPPED_SUBRESOURCE map{};
        void submit(const Gpu& gpu, ID3D11ShaderResourceView* view);
        void read(void* output) const;
        void colour(std::vector<uint8_t>& out, ColorSpace space) const;
    };
    CalibrationPhase collecting(double now_ms) const;
    void release_maps();
    Calibration analyse();

    Gpu gpu_;
    std::filesystem::path destination_;
    AutoCalibrate bench_;
    std::array<Copy,3> copies_;
    bool layer_ = false, pending_ = false;
    FrameInfo info_;
    double next_ = 0;
    double flat_since_ = -1;
    CalibrationProgress progress_;
    std::future<Calibration> job_;
};

}  // namespace sj3d
