// Runs shaders/interface_lift.hlsl: the interface of a game that draws its own two views
// and blends it straight over them, from the picture with it and the one without it
// (Extra::Clean). What comes out is what InterfaceOver::layer wants.
#pragma once

#include "core/gpu.h"

namespace sj3d {

class InterfaceLift {
public:
    InterfaceLift(ID3D11Device* device, const ShaderLibrary& shaders);

    // The interface alone: its colour weighed by its opacity, and its opacity, encoded as
    // the two pictures are; nothing at all where they are the same but for rounding.
    // `full` and `under` as the bridge gives them (plain numbers, ten bits or eight).
    // Laid back over `under` it gives `full`, to about one step of them. Null when one is
    // missing or they are not of one size. Valid until the next call.
    ID3D11ShaderResourceView* layer(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* full,
                                    ID3D11ShaderResourceView* under);

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> cs_, measure_cs_;
    ComPtr<ID3D11Buffer> cb_;
    ComPtr<ID3D11SamplerState> smooth_;
    // What changed, place by place, then by places of two, of four... to the whole.
    struct Measures {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11UnorderedAccessView> uav;
    } measures_[3];
    uint32_t across_ = 0, down_ = 0;    // places
    int tile_ = 1;
    Texture layer_;
    uint32_t width_ = 0, height_ = 0;
};

}  // namespace sj3d
