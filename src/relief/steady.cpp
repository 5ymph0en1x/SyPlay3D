#include "relief/steady.h"

namespace sj3d {
namespace {

struct SteadyCB {   // mirrors shaders/steady.hlsl
    int32_t size[2], colour_size[2];
    int32_t reversed, first;
    uint32_t excluded;
    int32_t hdr;
};
static_assert(sizeof(SteadyCB) == 32);

// Longer without an original, and what was known is of another picture.
constexpr double kForgetMs = 250.0;

D3D11_TEXTURE2D_DESC shape(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "steady depth: a 2D texture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    return desc;
}

}  // namespace

SteadyDepth::SteadyDepth(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device), cs_(shaders.compute(device, "steady.hlsl", "CS_Steady")) {
    const D3D11_BUFFER_DESC desc = {sizeof(SteadyCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&desc, nullptr, &cb_), "steady depth constants");
}

ID3D11ShaderResourceView* SteadyDepth::process(ID3D11DeviceContext* ctx,
                                               ID3D11ShaderResourceView* depth,
                                               ID3D11ShaderResourceView* colour, bool reversed,
                                               uint64_t id, double ms, uint32_t excluded) {
    const auto d = shape(depth), c = shape(colour);
    const bool hdr = c.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    const bool alike = hdr == hdr_ && d.Width == width_ && d.Height == height_ && c.Width == colour_width_ &&
                       c.Height == colour_height_ && reversed == reversed_;
    if (alike && last_ && id == last_ && ms == last_ms_) return out_.srv.Get();
    if (d.Width != width_ || d.Height != height_) {
        constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        out_ = make_texture(device_.Get(), d.Width, d.Height, DXGI_FORMAT_R32_FLOAT, bind);
        for (auto& s : sides_)
            s = make_texture(device_.Get(), d.Width, d.Height, DXGI_FORMAT_R16_UINT, bind);
        for (auto& s : state_)
            s = make_texture(device_.Get(), d.Width, d.Height, DXGI_FORMAT_R32G32_UINT, bind);
    }
    const double gap = ms - last_ms_;
    SteadyCB cb = {{int32_t(d.Width), int32_t(d.Height)}, {int32_t(c.Width), int32_t(c.Height)},
                   reversed, !(alike && last_ && id > last_ && gap > 0 && gap <= kForgetMs),
                   excluded, hdr};
    hdr_ = hdr;
    width_ = d.Width;
    height_ = d.Height;
    colour_width_ = c.Width;
    colour_height_ = c.Height;
    reversed_ = reversed;
    last_ = id;
    last_ms_ = ms;

    const unsigned next = current_ ^ 1u;
    ctx->ClearState();
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ctx->CSSetConstantBuffers(0, 1, cb_.GetAddressOf());
    ID3D11ShaderResourceView* in[] = {depth, colour, state_[current_].srv.Get(),
                                      sides_[current_].srv.Get()};
    ID3D11UnorderedAccessView* out[] = {out_.uav.Get(), state_[next].uav.Get(),
                                        sides_[next].uav.Get()};
    ctx->CSSetShaderResources(0, 4, in);
    ctx->CSSetUnorderedAccessViews(0, 3, out, nullptr);
    ctx->CSSetShader(cs_.Get(), nullptr, 0);
    ctx->Dispatch((d.Width + 7) / 8, (d.Height + 7) / 8, 1);
    ctx->ClearState();
    current_ = next;
    return out_.srv.Get();
}

}  // namespace sj3d
