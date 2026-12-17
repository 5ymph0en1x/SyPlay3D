#pragma once

#include <memory>
#include "relief/relief.h"

namespace sj3d {

// Single-device, current-frame pass. No history or authority over depth.
class CudaGap {
public:
    CudaGap(ID3D11Device* device, const ShaderLibrary& shaders);
    ~CudaGap();
    CudaGap(const CudaGap&) = delete;
    CudaGap& operator=(const CudaGap&) = delete;

    // Run before HUD composition. The caller must discard this instance on
    // a driver error. Until the last dispatch both eyes remain untouched.
    void process(ID3D11DeviceContext* ctx, const ReliefRenderer& eyes,
                 const ReliefSettings& settings, ID3D11ShaderResourceView* mask = nullptr);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sj3d
