#include "core/capture.h"

#include <cstring>

namespace sj3d {
namespace {

ComPtr<ID3D11Texture2D> texture_of(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D texture");
    return texture;
}

// 8 bits per channel, red first; empty for a format that has no faithful such form.
std::vector<uint8_t> rgba_of(ID3D11Device* device, ID3D11DeviceContext* ctx,
                             ID3D11Texture2D* texture, ColorSpace space) {
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    std::vector<uint8_t> px;
    // HDR10 keeps its ten bits: what it becomes is decided when it is shown.
    if (space == ColorSpace::Pq)
        return desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM ? read_back(device, ctx, texture)
                                                           : px;
    switch (desc.Format) {
        case DXGI_FORMAT_R8G8B8A8_UNORM:
            return read_back(device, ctx, texture);
        case DXGI_FORMAT_B8G8R8A8_UNORM:
            px = read_back(device, ctx, texture);
            for (size_t i = 0; i < px.size(); i += 4) std::swap(px[i], px[i + 2]);
            return px;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            px = read_back(device, ctx, texture);
            for (size_t i = 0; i < px.size(); i += 4) {
                uint32_t v;
                std::memcpy(&v, &px[i], 4);
                for (int c = 0; c < 3; ++c)
                    px[i + c] = uint8_t((((v >> (10 * c)) & 1023) * 255 + 511) / 1023);
                px[i + 3] = 255;
            }
            return px;
        default:
            return px;
    }
}

}  // namespace

bool capture_frame(ID3D11Device* device, ID3D11DeviceContext* ctx,
                   ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* depth,
                   ID3D11ShaderResourceView* clean, ID3D11ShaderResourceView* layer,
                   const DepthLayout& layout, ColorSpace space, FrameData& out, std::string& err) {
    const auto color_tex = texture_of(color), depth_tex = texture_of(depth);
    D3D11_TEXTURE2D_DESC cd, dd;
    color_tex->GetDesc(&cd);
    depth_tex->GetDesc(&dd);
    if (dd.Format != DXGI_FORMAT_R32_FLOAT) {
        err = "the depth is not in the bridge's format";
        return false;
    }
    FrameData f;
    f.width = cd.Width;
    f.height = cd.Height;
    f.depth_width = dd.Width;
    f.depth_height = dd.Height;
    f.layout = layout;
    f.color_space = space;
    f.rgba = rgba_of(device, ctx, color_tex.Get(), space);
    if (f.rgba.empty()) {
        err = "this game's colour format (HDR?) cannot be captured yet";
        return false;
    }
    if (clean) f.clean = rgba_of(device, ctx, texture_of(clean).Get(), space);
    if (layer) f.layer = rgba_of(device, ctx, texture_of(layer).Get(), ColorSpace::Sdr);
    const auto bytes = read_back(device, ctx, depth_tex.Get());
    f.depth.resize(bytes.size() / 4);
    std::memcpy(f.depth.data(), bytes.data(), bytes.size());
    out = std::move(f);
    return true;
}

FrameTextures upload_frame(ID3D11Device* device, const FrameData& f) {
    FrameTextures t;
    const DXGI_FORMAT format = f.color_space == ColorSpace::Pq ? DXGI_FORMAT_R10G10B10A2_UNORM
                                                              : DXGI_FORMAT_R8G8B8A8_UNORM;
    t.color = make_texture(device, f.width, f.height, format,
                           D3D11_BIND_SHADER_RESOURCE, f.rgba.data(), f.width * 4);
    t.depth = make_texture(device, f.depth_width, f.depth_height, DXGI_FORMAT_R32_FLOAT,
                           D3D11_BIND_SHADER_RESOURCE, f.depth.data(), f.depth_width * 4);
    if (!f.clean.empty())
        t.clean = make_texture(device, f.width, f.height, format,
                               D3D11_BIND_SHADER_RESOURCE, f.clean.data(), f.width * 4);
    if (!f.layer.empty())
        t.layer = make_texture(device, f.width, f.height, DXGI_FORMAT_R8G8B8A8_UNORM,
                               D3D11_BIND_SHADER_RESOURCE, f.layer.data(), f.width * 4);
    return t;
}

}  // namespace sj3d
