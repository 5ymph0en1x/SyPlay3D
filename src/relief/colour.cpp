#include "relief/colour.h"

#include <algorithm>

namespace sj3d {
namespace {

struct ColourCB {   // mirrors shaders/colour.hlsl
    int32_t size[2], space;
    float white, peak, pad[3];
};
static_assert(sizeof(ColourCB) == 32);

}  // namespace

ColourConverter::ColourConverter(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device), shader_(shaders.compute(device, "colour.hlsl", "CS_ToSdr")) {
    const D3D11_BUFFER_DESC desc = {sizeof(ColourCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&desc, nullptr, &cb_), "colour constants");
}

ID3D11ShaderResourceView* ColourConverter::to_sdr(ID3D11DeviceContext* ctx,
                                                  ID3D11ShaderResourceView* color,
                                                  ColorSpace space, const HdrSettings& settings,
                                                  int which) {
    if (space == ColorSpace::Sdr || !color) return color;
    return convert(ctx, color, space, settings, which, false);
}

ID3D11ShaderResourceView* ColourConverter::to_scrgb(ID3D11DeviceContext* ctx,
    ID3D11ShaderResourceView* color, ColorSpace space, float white, int which) {
    if (space == ColorSpace::ScRgb || !color) return color;
    if (!linear_) prepare_scrgb(ShaderLibrary());
    return convert(ctx, color, space, HdrSettings{white}, which, true);
}

ID3D11ShaderResourceView* ColourConverter::convert(ID3D11DeviceContext* ctx,
    ID3D11ShaderResourceView* color, ColorSpace space, const HdrSettings& settings, int which, bool linear) {
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    color->GetResource(&resource);
    check(resource.As(&texture), "a 2D texture");
    D3D11_TEXTURE2D_DESC desc, ours = {};
    texture->GetDesc(&desc);
    Texture& out = out_[which];
    if (out.tex) out.tex->GetDesc(&ours);
    const auto format = linear ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    if (ours.Format != format || ours.Width != desc.Width || ours.Height != desc.Height)
        out = make_texture(device_.Get(), desc.Width, desc.Height, format,
                           D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
    ColourCB cb = {};
    cb.size[0] = int32_t(desc.Width);
    cb.size[1] = int32_t(desc.Height);
    cb.space = int32_t(space);
    cb.white = std::clamp(settings.white, 50.0f, 4000.0f);
    cb.peak = std::clamp(settings.peak, cb.white, 10000.0f);
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx->ClearState();
    ctx->CSSetShader(linear ? linear_.Get() : shader_.Get(), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx->CSSetShaderResources(0, 1, &color);
    ctx->CSSetUnorderedAccessViews(0, 1, out.uav.GetAddressOf(), nullptr);
    ctx->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
    ctx->ClearState();
    return out.srv.Get();
}

}  // namespace sj3d
