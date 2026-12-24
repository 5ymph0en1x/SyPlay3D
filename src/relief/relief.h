// Runs shaders/relief.hlsl: one picture and its depth in, two eyes out.
#pragma once

#include <array>
#include <memory>
#include "core/depth_layout.h"
#include "core/gpu.h"
#include "core/surface_hints.h"
#include "relief/steady.h"

namespace sj3d {

class AdaptiveRelief;

// Disparities are fractions of the image width.
struct ReliefSettings {
    float relief = 0.015f;          // of the sky, behind the screen
    float convergence_q = 0.025f;   // nearness (near / z) shown at the screen
    // The screen goes where the player looks; `convergence_q` is then its natural place,
    // some four metres away, and `closer` how much nearer the player wants it.
    bool follow = false;
    float closer = 1.0f;
    float soft = 0.010f;            // in front: exact up to here
    float hard = 0.025f;            //           never beyond this
    bool two_layers = true;
    bool economy = false;           // smaller matte, same disparity and convergence
    bool fixed_point = false;       // SyLC's former warp, to compare
    bool regional = false;           // P27 progressive response
    bool audit_power = false;        // small asynchronous spatial samples
    uint32_t excluded_region = 0;    // current sensor mask, or none
    bool bubbles = false;           // experimental surface-local power, admitted originals only
    float scanner_damping = 0;      // [0,1] only attenuates current regional bubbles
    const SurfaceHints* surfaces = nullptr; // borrowed for this render call only
    bool steady = false;            // a still picture's depth, without the camera's tremble
    bool double_exclusion = false;  // received on a certified two-tile pair
};

// Capture time, never the number of Presents. Redrawing a frame must not
// accumulate confidence. A changed colour path starts a separate history.
struct ReliefOriginal {
    uint64_t id = 0;
    double ms = 0;
    unsigned source = 0;
    bool acquired = false;
};

// An eye's picture: written as plain numbers, read as light by the final filter
// through `linear`.
Texture make_eye(ID3D11Device* device, uint32_t width, uint32_t height,
                 ComPtr<ID3D11ShaderResourceView>& linear, bool hdr = false);

class ReliefRenderer {
public:
    // The full traversal is a test reference. Both paths use the same eye compositor.
    enum class EyeSearch { Pruned, Exhaustive };
    ReliefRenderer(ID3D11Device* device, const ShaderLibrary& shaders,
                   EyeSearch search = EyeSearch::Pruned);

    // Optional GPU timestamps bracket setup, disparity, matte and the two eyes.
    using Markers = std::array<ComPtr<ID3D11Query>,6>;
    // Null depth pauses convergence and defaults to identical eyes. The
    // engine may opt into bounded tracking of the current colour only.
    void render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                ID3D11ShaderResourceView* depth, const DepthLayout& layout,
                const ReliefSettings& settings, float elapsed_ms = 0.0f,
                const Markers* markers = nullptr, ReliefOriginal original = {},
                ID3D11ShaderResourceView* tracking_colour = nullptr,
                AdaptiveRelief* inertia = nullptr);
    // The next picture follows nothing: another game.
    void restart() {
        first_ = true;
        missing_ms_ = 0;
        previous_ = {};
        if (steady_) steady_->reset();
    }

    // Test/diagnostic access. Confidence and one-based predecessor on the
    // sampling grid. No CPU readback in the rendering path.
    void prepare_bubbles();
    void prepare_steady() {
        if (!steady_) steady_ = std::make_unique<SteadyDepth>(device_.Get(), library_);
    }
    struct PowerSample {
        uint64_t original=0;
        uint32_t excluded=0;
        // Count and sums of absolute disparities in 1/64 pixel per tile.
        std::array<uint32_t,36> cells{};
    };
    bool read_power(ID3D11DeviceContext* ctx,PowerSample& out);
    const Texture* bubble_tracks() const { return previous_.id ? &tracks_[current_] : nullptr; }

    // One number: the nearness of the screen plane in the last picture.
    ID3D11Buffer* plane() const { return plane_.Get(); }
    // 0 = left, 1 = right. RGBA8; alpha = 1 - the share that was invented.
    const Texture& eye(int index) const { return eye_[index]; }
    // The same eye for a filter that works in linear light.
    ID3D11ShaderResourceView* eye_linear(int index) const {
        return eye_linear_[index].Get();
    }
    const Texture& disparity() const { return disp_; }
    // The depth before anything is compressed: x = relief_px() * (nearness / plane - 1),
    // y = 1 held by the player. Of the depth's own size.
    const Texture& closed() const { return closed_; }
    ID3D11ShaderResourceView* plane_view() const { return plane_srv_.Get(); }
    float relief_px() const { return relief_px_; }
    // The last picture came without a depth: the eyes are the same.
    bool flat() const { return flat_; }
    // 1 = part of what the player holds (DepthLayout::own_from).
    const Texture& held() const { return held_; }
    const Texture& info() const { return info_; }
    // Source colour with foreground spill removed by the matte pass.
    const Texture& own_layer() const { return own_; }

private:
    void resize(uint32_t width, uint32_t height, bool hdr);
    void project(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                 bool fixed_point, const Markers* markers);

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> clear_cs_, gauge_cs_, aim_cs_, close_cs_, disparity_cs_, matte_cs_, eye_cs_, fixed_cs_, openings_cs_;
    ComPtr<ID3D11Buffer> cb_[2];    // one per eye: no update between them
    ComPtr<ID3D11Buffer> flat_cb_;
    ComPtr<ID3D11Buffer> gauges_, plane_;
    ComPtr<ID3D11UnorderedAccessView> gauges_uav_, plane_uav_;
    ComPtr<ID3D11ShaderResourceView> gauges_srv_, plane_srv_;
    struct Meter {
        ComPtr<ID3D11Buffer> cpu;
        uint64_t id=0;
        uint32_t excluded=0;
    };
    std::array<Meter,4> meters_{};
    unsigned meter_write_=0,meter_read_=0;
    ComPtr<ID3D11Buffer> power_;
    ComPtr<ID3D11UnorderedAccessView> power_uav_;
    bool first_ = true;
    bool flat_ = true;
    float relief_px_ = 0;
    float missing_ms_ = 0;
    DepthLayout last_layout_;
    uint32_t last_dw_ = 0, last_dh_ = 0;
    ComPtr<ID3D11ComputeShader> flat_cs_;
    ComPtr<ID3D11ComputeShader> sample_cs_, match_cs_, track_cs_, rows_cs_, columns_cs_;
    ShaderLibrary library_;
    ReliefOriginal previous_;
    std::unique_ptr<SteadyDepth> steady_;
    float scanner_damping_ = 0;
    BubbleConfig experiment_{};
    double start_ms_ = 0;
    std::array<double,12> returned_ms_{};
    uint32_t previous_mask_ = 0;
    unsigned current_ = 0;
    Texture samples_[2], tracks_[2], matches_, rows_, support_;
    Texture surface_hints_;
    uint32_t grid_width_ = 0, grid_height_ = 0;
    void allocate_bubbles(uint32_t w, uint32_t h);
    Texture closed_, held_, disp_, info_, near_, own_, lent_, openings_, eye_[2];
    ComPtr<ID3D11ShaderResourceView> eye_linear_[2];
    bool hdr_ = false;
    uint32_t width_ = 0, height_ = 0;
};

}  // namespace sj3d
