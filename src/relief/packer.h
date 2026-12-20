// Lays two eyes out in one of the projector's signals (shaders/pack.hlsl).
#pragma once

#include "core/gpu.h"
#include "core/layout.h"

namespace sj3d {

class Packer {
public:
    Packer(ID3D11Device* device, const ShaderLibrary& shaders);

    // Both eyes and target use sRGB views. The target follows the signal's
    // fixed layout unless desktop capture supplies the actual monitor geometry.
    void render(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target,
                Signal signal, ID3D11ShaderResourceView* left,
                ID3D11ShaderResourceView* right, const SignalLayout* desktop = nullptr);

private:
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> cb_;
};

}  // namespace sj3d
