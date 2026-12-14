#pragma once

#include "core/depth_layout.h"
#include "core/gpu.h"
#include "relief/nvidia_flow.h"

namespace sj3d {

// Called only for real frames, in capture order. The midpoint must fit
// between refreshes without delaying a newer real frame.
class FrameCadence {
public:
    enum class Action { Skip, Seed, Interpolate };
    Action next(uint64_t id, double time_ms, double refresh_ms);
    void reset() { *this = {}; }
    double delay_ms() const { return previous_gap_ * .5; }
private:
    uint64_t last_id_ = 0;
    double last_time_ = 0, previous_gap_ = 0;
};

// The inputs are the SDR scene (before HUD when available) and raw depth.
// The interpolated pair can go straight into the existing stereo renderer.
class FrameGenerator {
public:
    enum class Backend { Nvidia, LabReference };
    FrameGenerator(ID3D11Device* device, const ShaderLibrary& shaders, Backend backend=Backend::Nvidia);
    void reset() { valid_ = false; }
    // True when a midpoint was submitted. On a cut the GPU substitutes B.
    bool push(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene,
              ID3D11ShaderResourceView* z, DepthLayout layout, bool interpolate);
    const Texture& color() const { return color_; }
    const Texture& depth() const { return depth_; }
    const Texture& cut() const { return cut_; }   // diagnostics only

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> store_, match_, check_cut_, synthesize_, luma_;
    std::unique_ptr<NvidiaFlow> nvidia_;
    ComPtr<ID3D11Buffer> params_;
    Texture previous_, previous_z_, flow_, cut_, color_, depth_;
    DepthLayout layout_;
    uint32_t w_ = 0, h_ = 0, zw_ = 0, zh_ = 0;
    bool valid_ = false;
};

}  // namespace sj3d
