// Draws strips of an eye's picture, pixel for pixel, each row with its share of light.
#pragma once

#include "core/gpu.h"
#include "core/sequential.h"

namespace sj3d {

class EyeLight {
public:
    EyeLight(ID3D11Device* device, const ShaderLibrary& shaders);
    // Before the strips of one refresh.
    void begin(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target);
    // `picture` is as wide and as high as the target, or cut.
    void draw(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* picture, int width, const Strip& strip,
              double lit, float linear_gain = 0);

private:
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> cb_;
};

}  // namespace sj3d
