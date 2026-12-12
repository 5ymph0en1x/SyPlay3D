// Runs shaders/colour.hlsl: everything after it works on ordinary colours.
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

    // The same view when there is nothing to convert. `which` (0 or 1) tells apart the
    // two pictures that are needed at once: with and without the interface.
    ID3D11ShaderResourceView* to_sdr(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                                     ColorSpace space, const HdrSettings& settings, int which);

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> shader_;
    ComPtr<ID3D11Buffer> cb_;
    Texture out_[2];
};

}  // namespace sj3d
