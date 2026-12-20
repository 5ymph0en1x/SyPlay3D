#include "apps/eye_light.h"

namespace sj3d {

namespace {
struct StripCB {   // mirrors shaders/sequential.hlsl
    float first, per_row, reach, linear_gain;
};
}  // namespace

EyeLight::EyeLight(ID3D11Device* device, const ShaderLibrary& shaders)
    : vs_(shaders.vertex(device, "sequential.hlsl", "VS")), ps_(shaders.pixel(device, "sequential.hlsl", "PS")) {
    D3D11_BUFFER_DESC d = {};
    d.ByteWidth = sizeof(StripCB);
    d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    check(device->CreateBuffer(&d, nullptr, &cb_), "eye light constants");
}

void EyeLight::begin(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target) {
    ctx->OMSetRenderTargets(1, &target, nullptr);
    ctx->IASetInputLayout(nullptr);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(vs_.Get(), nullptr, 0);
    ctx->PSSetShader(ps_.Get(), nullptr, 0);
    ctx->PSSetConstantBuffers(0, 1, cb_.GetAddressOf());
}

void EyeLight::draw(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* picture, int width, const Strip& strip,
                    double lit, float linear_gain) {
    D3D11_MAPPED_SUBRESOURCE map = {};
    if (FAILED(ctx->Map(cb_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map))) return;
    *static_cast<StripCB*>(map.pData) = {float(strip.first), float(strip.per_row), float(reach_of(lit)), linear_gain};
    ctx->Unmap(cb_.Get(), 0);
    const D3D11_VIEWPORT rows = {0, float(strip.top), float(width), float(strip.bottom - strip.top), 0, 1};
    ctx->RSSetViewports(1, &rows);
    ctx->PSSetShaderResources(0, 1, &picture);
    ctx->Draw(3, 0);
}

}  // namespace sj3d
