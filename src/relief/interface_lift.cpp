#include "relief/interface_lift.h"

#include <algorithm>

namespace sj3d {
namespace {

struct InterfaceLiftCB {   // mirrors shaders/interface_lift.hlsl
    int32_t size[2];
    float noise;
    int32_t tile;
};
static_assert(sizeof(InterfaceLiftCB) == 16);

D3D11_TEXTURE2D_DESC shape(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D picture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    return desc;
}

// One step of a picture's numbers.
float step_of(ID3D11ShaderResourceView* view) {
    D3D11_SHADER_RESOURCE_VIEW_DESC desc;
    view->GetDesc(&desc);
    switch (desc.Format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return 1.0f / 255.0f;
    default:
        return 1.0f / 1023.0f;
    }
}

}  // namespace

InterfaceLift::InterfaceLift(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device), cs_(shaders.compute(device, "interface_lift.hlsl", "CS_InterfaceLift")),
      measure_cs_(shaders.compute(device, "interface_lift.hlsl", "CS_LiftMeasure")) {
    const D3D11_BUFFER_DESC desc = {sizeof(InterfaceLiftCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&desc, nullptr, &cb_), "interface lift constants");
    D3D11_SAMPLER_DESC smooth{};
    smooth.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    smooth.AddressU = smooth.AddressV = smooth.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smooth.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&smooth, &smooth_), "interface lift sampler");
}

ID3D11ShaderResourceView* InterfaceLift::layer(ID3D11DeviceContext* ctx,
                                               ID3D11ShaderResourceView* full,
                                               ID3D11ShaderResourceView* under) {
    if (!full || !under) return nullptr;
    const D3D11_TEXTURE2D_DESC desc = shape(full), other = shape(under);
    if (desc.Width != other.Width || desc.Height != other.Height) return nullptr;
    if (desc.Width != width_ || desc.Height != height_) {
        // Sixteen bits: a faint colour weighed by a faint opacity keeps its steps.
        layer_ = make_texture(device_.Get(), desc.Width, desc.Height,
                              DXGI_FORMAT_R16G16B16A16_UNORM,
                              D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        // A hundred and eighty places down a picture, whatever its size.
        tile_ = int((std::max)((desc.Height + 179) / 180, 1u));
        across_ = (desc.Width + tile_ - 1) / tile_;
        down_ = (desc.Height + tile_ - 1) / tile_;
        // How much a place varies is a small difference of two means: sixteen bits lose it
        // in a place with few pixels. They serve where the card cannot average more.
        constexpr UINT kNeeds = D3D11_FORMAT_SUPPORT_MIP_AUTOGEN | D3D11_FORMAT_SUPPORT_SHADER_SAMPLE |
                                D3D11_FORMAT_SUPPORT_TYPED_UNORDERED_ACCESS_VIEW;
        UINT can = 0;
        const bool fine = SUCCEEDED(device_->CheckFormatSupport(DXGI_FORMAT_R32G32B32A32_FLOAT, &can)) &&
                          (can & kNeeds) == kNeeds;
        const D3D11_TEXTURE2D_DESC places = {across_, down_, 0, 1,
            fine ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R16G16B16A16_UNORM,
            {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS |
            D3D11_BIND_RENDER_TARGET, 0, D3D11_RESOURCE_MISC_GENERATE_MIPS};
        for (Measures& m : measures_) {
            m = {};
            check(device_->CreateTexture2D(&places, nullptr, &m.texture), "interface lift measures");
            check(device_->CreateShaderResourceView(m.texture.Get(), nullptr, &m.srv), "measures, read");
            check(device_->CreateUnorderedAccessView(m.texture.Get(), nullptr, &m.uav), "measures, written");
        }
        width_ = desc.Width;
        height_ = desc.Height;
    }
    InterfaceLiftCB cb{};
    cb.size[0] = int32_t(desc.Width);
    cb.size[1] = int32_t(desc.Height);
    // One step apart is rounding, two are not.
    cb.noise = 1.5f * (std::max)(step_of(full), step_of(under));
    cb.tile = tile_;
    ctx->ClearState();
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx->CSSetSamplers(0, 1, smooth_.GetAddressOf());
    ID3D11ShaderResourceView* const read[] = {full, under};
    ctx->CSSetShaderResources(0, 2, read);
    ID3D11UnorderedAccessView* const measured[] = {measures_[0].uav.Get(), measures_[1].uav.Get(),
                                                 measures_[2].uav.Get()};
    ctx->CSSetUnorderedAccessViews(0, 3, measured, nullptr);
    ctx->CSSetShader(measure_cs_.Get(), nullptr, 0);
    ctx->Dispatch((across_ + 3) / 4, (down_ + 3) / 4, 1);
    ID3D11UnorderedAccessView* const written[] = {layer_.uav.Get(), nullptr, nullptr};
    ctx->CSSetUnorderedAccessViews(0, 3, written, nullptr);
    ID3D11ShaderResourceView* const levels[] = {measures_[0].srv.Get(), measures_[1].srv.Get(),
                                                measures_[2].srv.Get()};
    for (ID3D11ShaderResourceView* m : levels) ctx->GenerateMips(m);
    ctx->CSSetShaderResources(2, 3, levels);
    ctx->CSSetShader(cs_.Get(), nullptr, 0);
    ctx->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
    ctx->ClearState();
    return layer_.srv.Get();
}

}  // namespace sj3d
