// Runs shaders/relief.hlsl: one picture and its depth in, two eyes out.
#pragma once

#include "core/depth_layout.h"
#include "core/gpu.h"

namespace sj3d {

// Disparities are fractions of the image width.
struct ReliefSettings {
    float relief = 0.015f;          // of the sky, behind the screen
    float convergence_q = 0.025f;   // nearness (near / z) shown at the screen
    // The screen goes where the player looks; `convergence_q` is then its natural place,
    // some four metres away, and `closer` how much nearer the player wants it.
    bool follow = false;
    float closer = 1.0f;
    float soft = 0.010f;            // in front: exact up to here
    float hard = 0.025f;            //           never beyond this
    bool two_layers = true;
    bool fixed_point = false;       // SyLC's former warp, to compare
};

// An eye's picture: written as plain numbers, read as light by the final filter
// through `linear`.
Texture make_eye(ID3D11Device* device, uint32_t width, uint32_t height,
                 ComPtr<ID3D11ShaderResourceView>& linear);

class ReliefRenderer {
public:
    ReliefRenderer(ID3D11Device* device, const ShaderLibrary& shaders);

    // Throws GpuError only when a texture cannot be made.
    void render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                ID3D11ShaderResourceView* depth, const DepthLayout& layout,
                const ReliefSettings& settings, float elapsed_ms = 0.0f);
    // The next picture follows nothing: another game.
    void restart() { first_ = true; }

    // One number: the nearness of the screen plane in the last picture.
    ID3D11Buffer* plane() const { return plane_.Get(); }
    // 0 = left, 1 = right. RGBA8; alpha = 1 - the share that was invented.
    const Texture& eye(int index) const { return eye_[index]; }
    // The same eye for a filter that works in linear light.
    ID3D11ShaderResourceView* eye_linear(int index) const {
        return eye_linear_[index].Get();
    }
    const Texture& disparity() const { return disp_; }
    // 1 = part of what the player holds (DepthLayout::own_from).
    const Texture& held() const { return held_; }
    const Texture& info() const { return info_; }

private:
    void resize(uint32_t width, uint32_t height);

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> clear_cs_, gauge_cs_, aim_cs_, close_cs_, disparity_cs_, matte_cs_, eye_cs_, fixed_cs_;
    ComPtr<ID3D11Buffer> cb_[2];    // one per eye: no update between them
    ComPtr<ID3D11Buffer> gauges_, plane_;
    ComPtr<ID3D11UnorderedAccessView> gauges_uav_, plane_uav_;
    ComPtr<ID3D11ShaderResourceView> gauges_srv_, plane_srv_;
    bool first_ = true;
    Texture closed_, held_, disp_, info_, near_, own_, lent_, eye_[2];
    ComPtr<ID3D11ShaderResourceView> eye_linear_[2];
    uint32_t width_ = 0, height_ = 0;
};

}  // namespace sj3d
