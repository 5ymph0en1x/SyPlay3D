#include "relief/relief.h"

#include <algorithm>
#include <cmath>

namespace sj3d {
namespace {

struct ReliefCB {   // mirrors shaders/relief.hlsl
    int32_t size[2], depth_size[2];
    float relief_px, plane_q0, soft_px, hard_px;
    float eye_sign;
    int32_t reach, reversed, two_layers;
    float step_px;
    int32_t matte_reach;
    float own_from, own_scale;      // own_scale 0 = no such range
    float closer, settle_near, settle_far;
    int32_t first;
};
static_assert(sizeof(ReliefCB) == 80);

constexpr float kStepPixels = 0.75f;
constexpr int kMatteReach = 3;
constexpr int kGauges = 2 * 14 * 8;       // mirrors the shader's
// Something near is made comfortable at once; then the screen goes back without haste.
constexpr float kSettleNearMs = 250.0f, kSettleFarMs = 1000.0f;
constexpr float kMaxDisparity = 0.06f;   // of the width: bounds the search

float bounded(float v, float lo, float hi, float if_nan) {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : if_nan;
}

void size_of(ID3D11ShaderResourceView* view, uint32_t& width, uint32_t& height) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D texture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    width = desc.Width;
    height = desc.Height;
}

}  // namespace

Texture make_eye(ID3D11Device* device, uint32_t width, uint32_t height,
                 ComPtr<ID3D11ShaderResourceView>& linear) {
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    Texture t;
    check(device->CreateTexture2D(&desc, nullptr, &t.tex), "eye texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    check(device->CreateShaderResourceView(t.tex.Get(), &srv, &t.srv), "eye view");
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    linear.Reset();
    check(device->CreateShaderResourceView(t.tex.Get(), &srv, &linear), "eye view");
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav = {};
    uav.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    check(device->CreateUnorderedAccessView(t.tex.Get(), &uav, &t.uav), "eye view");
    return t;
}

ReliefRenderer::ReliefRenderer(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device),
      clear_cs_(shaders.compute(device, "relief.hlsl", "CS_GaugeClear")),
      gauge_cs_(shaders.compute(device, "relief.hlsl", "CS_Gauge")),
      aim_cs_(shaders.compute(device, "relief.hlsl", "CS_Aim")),
      close_cs_(shaders.compute(device, "relief.hlsl", "CS_Close")),
      disparity_cs_(shaders.compute(device, "relief.hlsl", "CS_Disparity")),
      matte_cs_(shaders.compute(device, "relief.hlsl", "CS_Matte")),
      eye_cs_(shaders.compute(device, "relief.hlsl", "CS_Eye")),
      fixed_cs_(shaders.compute(device, "relief.hlsl", "CS_EyeFixedPoint")) {
    const D3D11_BUFFER_DESC desc = {sizeof(ReliefCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    for (auto& cb : cb_)
        check(device->CreateBuffer(&desc, nullptr, &cb), "relief constants");
    const auto list = [&](UINT count, ComPtr<ID3D11Buffer>& buffer,
                          ComPtr<ID3D11UnorderedAccessView>& uav,
                          ComPtr<ID3D11ShaderResourceView>& srv) {
        const D3D11_BUFFER_DESC d = {4 * count, D3D11_USAGE_DEFAULT,
                                     D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE,
                                     0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
        check(device->CreateBuffer(&d, nullptr, &buffer), "relief list");
        check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &uav), "relief list");
        check(device->CreateShaderResourceView(buffer.Get(), nullptr, &srv), "relief list");
    };
    list(kGauges, gauges_, gauges_uav_, gauges_srv_);
    list(1, plane_, plane_uav_, plane_srv_);
}

void ReliefRenderer::resize(uint32_t width, uint32_t height) {
    if (width == width_ && height == height_) return;
    ID3D11Device* d = device_.Get();
    constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    disp_ = make_texture(d, width, height, DXGI_FORMAT_R32_FLOAT, bind);
    held_ = make_texture(d, width, height, DXGI_FORMAT_R8_UNORM, bind);
    info_ = make_texture(d, width, height, DXGI_FORMAT_R8_UINT, bind);
    near_ = make_texture(d, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, bind);
    own_ = make_texture(d, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, bind);
    lent_ = make_texture(d, width, height, DXGI_FORMAT_R32_FLOAT, bind);
    for (int i = 0; i < 2; ++i) eye_[i] = make_eye(d, width, height, eye_linear_[i]);
    width_ = width;
    height_ = height;
}

void ReliefRenderer::render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                            ID3D11ShaderResourceView* depth, const DepthLayout& layout,
                            const ReliefSettings& settings, float elapsed_ms) {
    uint32_t width, height, depth_width, depth_height;
    size_of(color, width, height);
    size_of(depth, depth_width, depth_height);
    resize(width, height);
    D3D11_TEXTURE2D_DESC closed = {};
    if (closed_.tex) closed_.tex->GetDesc(&closed);
    if (closed.Width != depth_width || closed.Height != depth_height)
        closed_ = make_texture(device_.Get(), depth_width, depth_height, DXGI_FORMAT_R32G32_FLOAT,
                               D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);

    const float w = float(width);
    const float relief = bounded(settings.relief, 0.0f, kMaxDisparity, 0.0f);
    const float hard = bounded(settings.hard, 0.0f, kMaxDisparity, 0.0f);
    ReliefCB cb = {};
    cb.size[0] = int32_t(width);
    cb.size[1] = int32_t(height);
    cb.depth_size[0] = int32_t(depth_width);
    cb.depth_size[1] = int32_t(depth_height);
    cb.relief_px = relief * w;
    cb.plane_q0 = bounded(settings.convergence_q, 1e-6f, 1.0f, 0.025f);
    cb.closer = bounded(settings.closer, 0.1f, 10.0f, 1.0f);
    const auto share = [&](float of_ms) {
        return 1.0f - std::exp(-bounded(elapsed_ms, 0.0f, 1e6f, 0.0f) / of_ms);
    };
    cb.settle_near = share(kSettleNearMs);
    cb.settle_far = share(kSettleFarMs);
    cb.first = first_;
    first_ = !settings.follow;
    cb.hard_px = hard * w;
    cb.soft_px = bounded(settings.soft, 0.0f, hard, 0.0f) * w;
    cb.reach = int32_t(std::ceil(0.5f * (std::max)(cb.relief_px, cb.hard_px))) +
               kMatteReach + 2;
    cb.reversed = layout.reversed;
    const float own = layout.own_to - layout.own_from;
    cb.own_from = layout.own_from;
    cb.own_scale = std::isfinite(own) && own > 1e-4f ? 1.0f / own : 0.0f;
    cb.two_layers = settings.two_layers && !settings.fixed_point;
    cb.step_px = kStepPixels;
    cb.matte_reach = kMatteReach;
    for (int i = 0; i < 2; ++i) {
        cb.eye_sign = i == 0 ? 1.0f : -1.0f;
        ctx->UpdateSubresource(cb_[i].Get(), 0, nullptr, &cb, 0, 0);
    }

    UINT gx = (depth_width + 7) / 8, gy = (depth_height + 7) / 8;
    const auto pass = [&](ID3D11ComputeShader* shader,
                          std::initializer_list<ID3D11ShaderResourceView*> in,
                          std::initializer_list<ID3D11UnorderedAccessView*> out) {
        ID3D11UnorderedAccessView* const no_uav[4] = {};
        ID3D11ShaderResourceView* const no_srv[5] = {};
        ctx->CSSetUnorderedAccessViews(0, 4, no_uav, nullptr);
        ctx->CSSetShaderResources(0, 5, no_srv);
        ctx->CSSetShaderResources(0, UINT(in.size()), in.begin());
        ctx->CSSetUnorderedAccessViews(0, UINT(out.size()), out.begin(), nullptr);
        ctx->CSSetShader(shader, nullptr, 0);
        ctx->Dispatch(gx, gy, 1);
    };
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0, 1, cb_[0].GetAddressOf());
    if (settings.follow) {
        const UINT whole_x = gx, whole_y = gy;
        gx = 1;
        gy = (kGauges + 63) / 64;
        pass(clear_cs_.Get(), {}, {gauges_uav_.Get()});
        gx = (depth_width + 31) / 32;
        gy = (depth_height + 31) / 32;
        pass(gauge_cs_.Get(), {depth}, {gauges_uav_.Get()});
        gx = gy = 1;
        pass(aim_cs_.Get(), {gauges_srv_.Get()}, {plane_uav_.Get()});
        gx = whole_x;
        gy = whole_y;
    } else {
        ctx->UpdateSubresource(plane_.Get(), 0, nullptr, &cb.plane_q0, 0, 0);
    }
    pass(close_cs_.Get(), {depth, plane_srv_.Get()}, {closed_.uav.Get()});
    gx = (width + 7) / 8;
    gy = (height + 7) / 8;
    pass(disparity_cs_.Get(), {closed_.srv.Get()}, {disp_.uav.Get(), held_.uav.Get()});
    pass(matte_cs_.Get(), {disp_.srv.Get(), color},
         {near_.uav.Get(), own_.uav.Get(), info_.uav.Get(), lent_.uav.Get()});
    for (int i = 0; i < 2; ++i) {
        ctx->CSSetConstantBuffers(0, 1, cb_[i].GetAddressOf());
        pass(settings.fixed_point ? fixed_cs_.Get() : eye_cs_.Get(),
             {disp_.srv.Get(), info_.srv.Get(), near_.srv.Get(), own_.srv.Get(),
              lent_.srv.Get()},
             {eye_[i].uav.Get()});
    }
    ctx->ClearState();
}

}  // namespace sj3d
