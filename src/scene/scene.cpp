#include "scene/scene.h"

namespace sj3d {
namespace {

struct SceneCB {   // mirrors shaders/scene.hlsl
    float size[2];
    float focal, near_plane;
    float eye_offset, screen_depth, time;
    int32_t reversed, hud, weapon, only_floor;
    float spread, jitter[2], pad[2];
};
static_assert(sizeof(SceneCB) == 64);

}  // namespace

Scene::Scene(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device),
      vs_(shaders.vertex(device, "scene.hlsl", "VS")),
      ps_(shaders.pixel(device, "scene.hlsl", "PS")) {
    const D3D11_BUFFER_DESC desc = {sizeof(SceneCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&desc, nullptr, &cb_), "scene constants");
}

void Scene::render(ID3D11DeviceContext* ctx, uint32_t width, uint32_t height,
                   const SceneView& view) {
    if (width != width_ || height != height_) {
        constexpr UINT bind = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        color_ = make_texture(device_.Get(), width, height,
                              DXGI_FORMAT_R8G8B8A8_UNORM, bind);
        depth_ = make_texture(device_.Get(), width, height, DXGI_FORMAT_R32_FLOAT,
                              bind);
        width_ = width;
        height_ = height;
    }
    const SceneCB cb = {{float(width), float(height)},
                        kFocal,
                        kNear,
                        view.eye_offset,
                        view.screen_depth,
                        view.time,
                        view.reversed,
                        view.hud,
                        view.weapon,
                        view.only_floor,
                        view.spread,
                        {view.jitter_x, view.jitter_y},
                        {}};
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ID3D11RenderTargetView* targets[2] = {color_.rtv.Get(), depth_.rtv.Get()};
    const D3D11_VIEWPORT vp = {0, 0, float(width), float(height), 0, 1};
    ctx->ClearState();
    ctx->OMSetRenderTargets(2, targets, nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx->Draw(3, 0);
    ctx->ClearState();
}

}  // namespace sj3d
