// Runs shaders/steady.hlsl: the depth of a picture that does not move, without the
// tremble of the game's camera.
#pragma once

#include "core/gpu.h"

namespace sj3d {

class SteadyDepth {
public:
    SteadyDepth(ID3D11Device* device, const ShaderLibrary& shaders);

    // The depth to use for this original, in the units of the one given. The same
    // original shown again gives the same answer and teaches nothing.
    ID3D11ShaderResourceView* process(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* depth,
                                      ID3D11ShaderResourceView* colour, bool reversed,
                                      uint64_t id, double ms, uint32_t excluded = 0);
    void reset() { last_ = 0; }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> cs_;
    ComPtr<ID3D11Buffer> cb_;
    Texture out_, state_[2], sides_[2];
    unsigned current_ = 0;
    uint64_t last_ = 0;
    double last_ms_ = 0;
    bool reversed_ = false, hdr_ = false;
    uint32_t width_ = 0, height_ = 0, colour_width_ = 0, colour_height_ = 0;
};

}  // namespace sj3d
