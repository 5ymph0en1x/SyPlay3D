#include "relief/interface.h"

#include <algorithm>
#include <cmath>

namespace sj3d {
namespace {

struct InterfaceCB {   // mirrors shaders/interface.hlsl
    int32_t size[2];
    float base_px, margin_px, limit_px;
    float eye_sign, settle;
    int32_t first;
    int32_t sight[2];
    float settle_sight;
    int32_t first_markers;
    float curve[2], settle_marker_near, settle_marker_far;
    int32_t linear_hud, hdr, pad[2];
};
static_assert(sizeof(InterfaceCB) == 80);

constexpr int kCounts = 2 * 64 + 1;
constexpr UINT kMarkers = 4;
constexpr float kSettleMs = 250.0f;
// The scene changes at once under the sight: so must the sight, or it is seen twice
// for as long as it takes. Just slow enough not to flicker along an edge.
constexpr float kSettleSightMs = 40.0f;

}  // namespace

InterfaceLayer::InterfaceLayer(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device),
      share_cs_(shaders.compute(device, "interface.hlsl", "CS_Share")),
      known_cs_(shaders.compute(device, "interface.hlsl", "CS_Known")),
      under_cs_(shaders.compute(device, "interface.hlsl", "CS_Under")),
      lift_(shaders.compute(device, "interface.hlsl", "CS_Lift")),
      sort_(shaders.compute(device, "interface.hlsl", "CS_Sort")),
      clear_(shaders.compute(device, "interface.hlsl", "CS_Clear")),
      measure_(shaders.compute(device, "interface.hlsl", "CS_Measure")),
      settle_(shaders.compute(device, "interface.hlsl", "CS_Settle")),
      lay_(shaders.compute(device, "interface.hlsl", "CS_Lay")),
      find_(shaders.compute(device, "markers.hlsl", "CS_Find")),
      track_(shaders.compute(device, "markers.hlsl", "CS_Track")),
      mask_(shaders.compute(device, "markers.hlsl", "CS_Mask")),
      lay_marked_(shaders.compute(device, "markers.hlsl", "CS_LayMarked")) {
    const D3D11_BUFFER_DESC desc = {sizeof(InterfaceCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    for (auto& cb : cb_)
        check(device->CreateBuffer(&desc, nullptr, &cb), "interface constants");
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler, &smooth_), "interface sampler");
    const auto list = [&](UINT stride, UINT count, ComPtr<ID3D11Buffer>& buffer,
                          ComPtr<ID3D11UnorderedAccessView>& uav,
                          ComPtr<ID3D11ShaderResourceView>& srv) {
        const D3D11_BUFFER_DESC d = {
            stride * count, D3D11_USAGE_DEFAULT,
            D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0,
            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride};
        check(device->CreateBuffer(&d, nullptr, &buffer), "interface list");
        check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &uav), "interface list");
        check(device->CreateShaderResourceView(buffer.Get(), nullptr, &srv), "interface list");
    };
    list(4, kCounts, counts_, counts_uav_, counts_srv_);
    list(8, 1, chosen_, chosen_uav_, chosen_srv_);
    list(4, 1, solid_, solid_uav_, solid_srv_);
    list(4, 16 * 8, candidates_, candidates_uav_, candidates_srv_);
    list(16, kMarkers, markers_, markers_uav_, markers_srv_);
}

void InterfaceLayer::resize(uint32_t width, uint32_t height, bool hdr) {
    if (width == width_ && height == height_ && hdr == hdr_) return;
    hdr_ = hdr;
    const auto format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    layer_ = make_texture(device_.Get(), width, height, format,
                          D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    sight_ = make_texture(device_.Get(), width, height, DXGI_FORMAT_R8_UNORM,
                          D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    for (int i = 0; i < 2; ++i)
        eye_[i] = make_eye(device_.Get(), width, height, eye_linear_[i], hdr);
    known_ = under_ = {};
    alone_.Reset();
    solid_known_ = tracking_ = false;
    width_ = width;
    height_ = height;
    first_ = true;
}

void InterfaceLayer::pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* shader,
                          std::initializer_list<ID3D11ShaderResourceView*> in,
                          ID3D11UnorderedAccessView* out, UINT gx, UINT gy, UINT gz) {
    ID3D11UnorderedAccessView* const no_uav = nullptr;
    ID3D11ShaderResourceView* const no_srv[5] = {};
    ctx->CSSetUnorderedAccessViews(0, 1, &no_uav, nullptr);
    ctx->CSSetShaderResources(0, 5, no_srv);
    ctx->CSSetShaderResources(0, UINT(in.size()), in.begin());
    ctx->CSSetUnorderedAccessViews(0, 1, &out, nullptr);
    ctx->CSSetShader(shader, nullptr, 0);
    ctx->Dispatch(gx, gy, gz);
}

ID3D11ShaderResourceView* InterfaceLayer::under(ID3D11DeviceContext* ctx,
                                                ID3D11ShaderResourceView* whole,
                                                ID3D11ShaderResourceView* alone,
                                                const InterfaceSettings& settings) {
    ComPtr<ID3D11Resource> resource;
    whole->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D texture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    resize(desc.Width, desc.Height, desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (!known_.tex) {
        D3D11_TEXTURE2D_DESC d = {};
        d.Width = width_;
        d.Height = height_;
        d.ArraySize = 1;                // and every smaller copy
        d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        d.SampleDesc.Count = 1;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS |
                      D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        check(device_->CreateTexture2D(&d, nullptr, &known_.tex), "the known texture");
        check(device_->CreateShaderResourceView(known_.tex.Get(), nullptr, &known_.srv),
              "the known texture");
        check(device_->CreateUnorderedAccessView(known_.tex.Get(), nullptr, &known_.uav),
              "the known texture");
        under_ = make_texture(device_.Get(), width_, height_, hdr_ ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM,
                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    }
    InterfaceCB cb = {};
    cb.size[0] = int32_t(width_);
    cb.size[1] = int32_t(height_);
    cb.curve[0] = std::clamp(settings.curve_x, -0.3f, 0.3f);
    cb.curve[1] = std::clamp(settings.curve_y, -0.3f, 0.3f);
    ctx->UpdateSubresource(cb_[0].Get(), 0, nullptr, &cb, 0, 0);
    const UINT gx = (width_ + 7) / 8, gy = (height_ + 7) / 8;
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0, 1, cb_[0].GetAddressOf());
    ctx->CSSetSamplers(0, 1, smooth_.GetAddressOf());
    const UINT none[4] = {};
    ctx->ClearUnorderedAccessViewUint(solid_uav_.Get(), none);
    solid_known_ = true;
    alone_ = settings.markers ? alone : nullptr;
    pass(ctx, share_cs_.Get(), {whole, alone}, solid_uav_.Get(), (width_ + 31) / 32,
         (height_ + 31) / 32);
    pass(ctx, known_cs_.Get(), {whole, alone}, known_.uav.Get(), gx, gy);
    ID3D11UnorderedAccessView* const no_uav = nullptr;
    ctx->CSSetUnorderedAccessViews(0, 1, &no_uav, nullptr);
    ctx->GenerateMips(known_.srv.Get());
    pass(ctx, under_cs_.Get(), {whole, known_.srv.Get()}, under_.uav.Get(), gx, gy);
    ctx->ClearState();
    return under_.srv.Get();
}

void InterfaceLayer::render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                            ID3D11ShaderResourceView* clean, const ReliefRenderer& relief,
                            const InterfaceSettings& settings, float elapsed_ms) {
    D3D11_TEXTURE2D_DESC desc;
    relief.eye(0).tex->GetDesc(&desc);
    resize(desc.Width, desc.Height, desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);

    InterfaceCB cb = {};
    const float w = float(width_);
    const float limit = std::clamp(settings.limit, 0.001f, 0.06f);
    cb.size[0] = int32_t(width_);
    cb.size[1] = int32_t(height_);
    cb.limit_px = limit * w;
    cb.base_px = std::clamp(settings.depth, -limit, limit) * w;
    cb.margin_px = settings.margin * w;
    const auto share = [&](float of_ms) {
        return 1.0f - std::exp(-(std::max)(elapsed_ms, 0.0f) / of_ms);
    };
    cb.settle = share(kSettleMs);
    cb.settle_sight = share(kSettleSightMs);
    cb.curve[0] = std::clamp(settings.curve_x, -0.3f, 0.3f);
    cb.curve[1] = std::clamp(settings.curve_y, -0.3f, 0.3f);
    cb.settle_marker_near = share(105.0f);
    cb.settle_marker_far = share(280.0f);
    cb.first_markers = first_ || !tracking_;
    cb.hdr = hdr_;
    cb.linear_hud = !hdr_ && settings.linear_hud && !solid_known_;
    tracking_ = settings.follow && settings.markers && alone_ && height_ >= 540 &&
                width_ <= 8192 && height_ <= 8192;
    cb.sight[0] = int32_t(std::lround(2.0f * settings.sight_x * w)) - 1;
    cb.sight[1] = int32_t(std::lround(2.0f * settings.sight_y * float(height_))) - 1;
    cb.first = first_;
    first_ = false;
    for (int i = 0; i < 2; ++i) {
        cb.eye_sign = i == 0 ? 1.0f : -1.0f;
        ctx->UpdateSubresource(cb_[i].Get(), 0, nullptr, &cb, 0, 0);
    }

    const UINT gx = (width_ + 7) / 8, gy = (height_ + 7) / 8;
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0, 1, cb_[0].GetAddressOf());
    pass(ctx, lift_.Get(), {whole, clean}, layer_.uav.Get(), gx, gy);
    pass(ctx, sort_.Get(), {layer_.srv.Get()}, sight_.uav.Get(), gx, gy);
    if (tracking_) {
        // All decisions stay on the card. Only the neighbourhoods of the
        // selected icons need a new mask.
        const UINT none[4] = {};
        ctx->ClearUnorderedAccessViewUint(candidates_uav_.Get(), none);
        ctx->CSSetSamplers(0, 1, smooth_.GetAddressOf());
        pass(ctx, find_.Get(), {solid_srv_.Get(), alone_.Get()}, candidates_uav_.Get(),
             gx, gy);
        pass(ctx, track_.Get(), {candidates_srv_.Get(), relief.disparity().srv.Get(),
                                nullptr, relief.held().srv.Get()}, markers_uav_.Get(), 1, 1);
        const UINT groups = (height_ / 14 + 16 + 7) / 8;
        pass(ctx, mask_.Get(), {layer_.srv.Get(), alone_.Get(), markers_srv_.Get()},
             sight_.uav.Get(), groups, groups, kMarkers);
    }
    alone_.Reset();
    if (settings.follow) {
        pass(ctx, clear_.Get(), {}, counts_uav_.Get(), 1, (kCounts + 63) / 64);
        pass(ctx, measure_.Get(),
             {layer_.srv.Get(), relief.disparity().srv.Get(), sight_.srv.Get(),
              relief.held().srv.Get()},
             counts_uav_.Get(), (width_ + 15) / 16, (height_ + 15) / 16);
        const UINT none[4] = {};
        if (!solid_known_) ctx->ClearUnorderedAccessViewUint(solid_uav_.Get(), none);
        pass(ctx, settle_.Get(), {counts_srv_.Get(), solid_srv_.Get()}, chosen_uav_.Get(), 1, 1);
    } else {
        const float fixed[2] = {cb.base_px, cb.base_px};
        ctx->UpdateSubresource(chosen_.Get(), 0, nullptr, fixed, 0, 0);
    }
    for (int i = 0; i < 2; ++i) {
        ctx->CSSetConstantBuffers(0, 1, cb_[i].GetAddressOf());
        pass(ctx, tracking_ ? lay_marked_.Get() : lay_.Get(),
             {layer_.srv.Get(), relief.eye(i).srv.Get(), sight_.srv.Get(), chosen_srv_.Get(),
              tracking_ ? markers_srv_.Get() : nullptr},
             eye_[i].uav.Get(), gx, gy);
    }
    solid_known_ = false;
    ctx->ClearState();
}

}  // namespace sj3d
