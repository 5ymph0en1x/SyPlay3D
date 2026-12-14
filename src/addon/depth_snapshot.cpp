#include "addon/depth_snapshot.h"
#include "bridge/depth_copy.h"

#include <cstdio>

namespace sj3d {
namespace {

struct Family {
    DXGI_FORMAT typeless, readable;   // readable = its depth alone
};

Family family_of(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R32_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT:
        case DXGI_FORMAT_R32_FLOAT:
            return {DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_R32_FLOAT};
        case DXGI_FORMAT_R32G8X24_TYPELESS:
        case DXGI_FORMAT_D32_FLOAT_S8X24_UINT:
            return {DXGI_FORMAT_R32G8X24_TYPELESS, DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS};
        case DXGI_FORMAT_R24G8_TYPELESS:
        case DXGI_FORMAT_D24_UNORM_S8_UINT:
            return {DXGI_FORMAT_R24G8_TYPELESS, DXGI_FORMAT_R24_UNORM_X8_TYPELESS};
        case DXGI_FORMAT_R16_TYPELESS:
        case DXGI_FORMAT_D16_UNORM:
            return {DXGI_FORMAT_R16_TYPELESS, DXGI_FORMAT_R16_UNORM};
        default:
            return {DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_UNKNOWN};
    }
}

}  // namespace

bool DepthSnapshot::take(ID3D11Device* device, ID3D11DeviceContext* ctx,
                         ID3D11Texture2D* depth, std::string& err) {
    char text[160];
    D3D11_TEXTURE2D_DESC theirs;
    depth->GetDesc(&theirs);
    const Family family = family_of(theirs.Format);
    if (family.typeless == DXGI_FORMAT_UNKNOWN || !depth_samples(theirs.SampleDesc.Count)) {
        std::snprintf(text, sizeof text,
                      "the scene's depth cannot be read: format %d, %u samples per pixel",
                      int(theirs.Format), theirs.SampleDesc.Count);
        err = text;
        return false;
    }
    D3D11_TEXTURE2D_DESC ours = {};
    const auto fits = [&](const Copy& c) {
        if (!c.texture) return false;
        c.texture->GetDesc(&ours);
        return ours.Width == theirs.Width && ours.Height == theirs.Height &&
               ours.Format == family.typeless &&
               ours.SampleDesc.Count == theirs.SampleDesc.Count &&
               ours.SampleDesc.Quality == theirs.SampleDesc.Quality;
    };
    if (!fits(copies_[last_])) last_ = 1 - last_;
    Copy& copy = copies_[last_];
    if (!fits(copy)) {
        copy = {};
        ours = {};
        ours.Width = theirs.Width;
        ours.Height = theirs.Height;
        ours.MipLevels = ours.ArraySize = 1;
        ours.SampleDesc = theirs.SampleDesc;
        ours.Format = family.typeless;
        ours.Usage = D3D11_USAGE_DEFAULT;
        ours.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = family.readable;
        if (ours.SampleDesc.Count > 1) {
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DMS;
        } else {
            view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            view.Texture2D.MipLevels = 1;
        }
        HRESULT hr = device->CreateTexture2D(&ours, nullptr, &copy.texture);
        if (SUCCEEDED(hr))
            hr = device->CreateShaderResourceView(copy.texture.Get(), &view, &copy.view);
        if (FAILED(hr)) {
            copy = {};
            std::snprintf(text, sizeof text, "the depth's copy could not be made (0x%08lX)",
                          static_cast<unsigned long>(hr));
            err = text;
            return false;
        }
    }
    ctx->CopySubresourceRegion(copy.texture.Get(), 0, 0, 0, 0, depth, 0, nullptr);
    return true;
}

void DepthSnapshot::drop() {
    for (Copy& c : copies_) c = {};
}

bool PictureCopy::take(ID3D11Device* device, ID3D11DeviceContext* ctx,
                       ID3D11Texture2D* picture) {
    D3D11_TEXTURE2D_DESC theirs, ours = {};
    picture->GetDesc(&theirs);
    if (theirs.SampleDesc.Count != 1) return false;
    if (copy_) copy_->GetDesc(&ours);
    if (ours.Width != theirs.Width || ours.Height != theirs.Height ||
        ours.Format != theirs.Format) {
        copy_.Reset();
        ours = {};
        ours.Width = theirs.Width;
        ours.Height = theirs.Height;
        ours.MipLevels = ours.ArraySize = 1;
        ours.SampleDesc.Count = 1;
        ours.Format = theirs.Format;
        ours.Usage = D3D11_USAGE_DEFAULT;
        ours.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(device->CreateTexture2D(&ours, nullptr, &copy_))) return false;
    }
    ctx->CopySubresourceRegion(copy_.Get(), 0, 0, 0, 0, picture, 0, nullptr);
    return true;
}

}  // namespace sj3d
