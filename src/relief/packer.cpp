#include "relief/packer.h"

namespace sj3d {
namespace {

struct PackCB {   // mirrors shaders/pack.hlsl
    Rect eye[2];
    int32_t source[2];
    int32_t anaglyph, pad;
};
static_assert(sizeof(PackCB) == 48);

}  // namespace

Packer::Packer(ID3D11Device* device, const ShaderLibrary& shaders)
    : vs_(shaders.vertex(device, "pack.hlsl", "VS")),
      ps_(shaders.pixel(device, "pack.hlsl", "PS")) {
    const D3D11_BUFFER_DESC desc = {sizeof(PackCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&desc, nullptr, &cb_), "packing constants");
}

void Packer::render(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target,
                    Signal signal, ID3D11ShaderResourceView* left,
                    ID3D11ShaderResourceView* right, const SignalLayout* desktop) {
    ComPtr<ID3D11Resource> resource;
    left->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D eye");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);

    const SignalLayout& layout = desktop ? *desktop : layout_of(signal);
    const double aspect = double(desc.Width) / desc.Height;
    const PackCB cb = {{fit_content(layout.eye[0], aspect),
                        fit_content(layout.eye[1], aspect)},
                       {int32_t(desc.Width), int32_t(desc.Height)},
                       signal == Signal::Anaglyph && left != right,
                       0};
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    const D3D11_VIEWPORT vp = {0, 0, float(layout.width), float(layout.height), 0, 1};
    ID3D11ShaderResourceView* eyes[2] = {left, right};
    ctx->ClearState();
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->RSSetViewports(1, &vp);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ctx->PSSetShaderResources(0, 2, eyes);
    ctx->Draw(3, 0);
    ctx->ClearState();
}

}  // namespace sj3d
