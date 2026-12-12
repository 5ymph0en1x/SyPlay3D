// Lays two eyes out in one of the projector's signals (shaders/pack.hlsl).
#pragma once

#include "core/gpu.h"
#include "core/layout.h"

namespace sj3d {

class Packer {
public:
    Packer(ID3D11Device* device, const ShaderLibrary& shaders);

    // `target` is an sRGB view of layout_of(signal)'s size; the eyes are sRGB
    // views too, of any size and shape.
    void render(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target,
                Signal signal, ID3D11ShaderResourceView* left,
                ID3D11ShaderResourceView* right);

private:
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> cb_;
};

}  // namespace sj3d
