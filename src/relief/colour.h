// Runs shaders/colour.hlsl: the SDR shoulder and linear scRGB output.
#pragma once

#include "core/color_space.h"
#include "core/gpu.h"

namespace sj3d {

struct HdrSettings {
    float white = 203.0f;       // cd/m2: what the game calls paper white (BT.2408)
    float peak = 1000.0f;       // cd/m2: its brightest light
};

class ColourConverter {
public:
    ColourConverter(ID3D11Device* device, const ShaderLibrary& shaders);
    void prepare_scrgb(const ShaderLibrary& shaders) {
        if (!linear_) linear_ = shaders.compute(device_.Get(), "colour.hlsl", "CS_ToScRgb");
    }

    // The same view when there is nothing to convert. `which` (0 or 1) tells apart the
    // two pictures that are needed at once: with and without the interface.
    ID3D11ShaderResourceView* to_sdr(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                                     ColorSpace space, const HdrSettings& settings, int which);

    // SDR input here is an eye's linear SRV. Its reference white comes from Windows.
    ID3D11ShaderResourceView* to_scrgb(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                                      ColorSpace space, float white, int which);

private:
    ID3D11ShaderResourceView* convert(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                                     ColorSpace space, const HdrSettings& settings, int which, bool linear);
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> shader_, linear_;
    ComPtr<ID3D11Buffer> cb_;
    Texture out_[2];
};

}  // namespace sj3d
