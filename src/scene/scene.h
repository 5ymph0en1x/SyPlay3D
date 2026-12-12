// The test game's picture, and its two true eyes. See shaders/scene.hlsl.
#pragma once

#include "core/gpu.h"

namespace sj3d {

struct SceneView {
    float eye_offset = 0.0f;     // metres; the game itself renders at 0
    float screen_depth = 4.0f;   // metres
    float time = 0.0f;
    bool reversed = false;
    bool hud = false;
    bool weapon = false;
    bool only_floor = false;
    // What a game that smooths its edges over time does to its pictures (pixels).
    float spread = 1.0f;
    float jitter_x = 0.0f, jitter_y = 0.0f;
};

class Scene {
public:
    static constexpr float kNear = 0.1f;
    static constexpr float kFocal = 0.9f;

    Scene(ID3D11Device* device, const ShaderLibrary& shaders);
    void render(ID3D11DeviceContext* ctx, uint32_t width, uint32_t height,
                const SceneView& view);

    const Texture& color() const { return color_; }
    const Texture& depth() const { return depth_; }

    // Distance between the two eyes that gives the sky the disparity
    // `relief` (a fraction of the image width), and the nearness of a plane:
    // what links the true cameras to ReliefSettings.
    static float baseline_for(float relief, float screen_depth) {
        return relief * screen_depth / kFocal;
    }
    static float nearness_of(float depth) { return kNear / depth; }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> cb_;
    Texture color_, depth_;
    uint32_t width_ = 0, height_ = 0;
};

}  // namespace sj3d
