#pragma once

#include "apps/leia.h"
#include "core/gpu.h"

namespace sj3d {

struct LeiaError : GpuError { using GpuError::GpuError; };

// Coordinates in physical desktop pixels, including negative monitor origins.
bool matches_panel(LeiaDevice& device, const RECT& place, int width, int height);

class LeiaOutput {
public:
    LeiaOutput(LeiaPtr device, ID3D11DeviceContext* ctx, HWND window, const RECT& place);
    bool connected() const;
    // Called at the game's cadence, after HUD composition. Input eyes are
    // the engine's full-size RGBA8 textures, already encoded in sRGB.
    void update(ID3D11ShaderResourceView* left, ID3D11ShaderResourceView* right);
    // Called at display cadence, including when there was no new game image.
    void present(ID3D11RenderTargetView* target);
    void suspend();
    const Texture& pair() const { return pair_; }

private:
    RECT place_;
    ComPtr<ID3D11DeviceContext> ctx_;
    Texture pair_;
    UINT width_ = 0, height_ = 0;
    LeiaPtr device_; // released before the pair, context and HWND
};

}  // namespace sj3d
