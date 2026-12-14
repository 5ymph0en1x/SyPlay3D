#include "apps/leia_output.h"

#include <algorithm>

namespace sj3d {

bool matches_panel(LeiaDevice& device, const RECT& place, int width, int height) {
    RECT panel{};
    return width > 0 && height > 0 && place.right - place.left == width &&
           place.bottom - place.top == height && device.display(panel) && EqualRect(&panel, &place);
}

LeiaOutput::LeiaOutput(LeiaPtr device, ID3D11DeviceContext* ctx, HWND window, const RECT& place)
    : place_(place), ctx_(ctx), device_(std::move(device)) {
    if (!device_ || !connected() || !device_->start(ctx, window))
        throw LeiaError("LeiaSR: cannot initialize the DX11 weaver on this display");
}

bool LeiaOutput::connected() const {
    return matches_panel(*device_, place_, place_.right - place_.left, place_.bottom - place_.top);
}

void LeiaOutput::update(ID3D11ShaderResourceView* left, ID3D11ShaderResourceView* right) {
    ID3D11ShaderResourceView* views[] = {left, right};
    ComPtr<ID3D11Texture2D> eyes[2];
    D3D11_TEXTURE2D_DESC desc[2]{};
    for (int i = 0; i < 2; ++i) {
        ComPtr<ID3D11Resource> src;
        views[i]->GetResource(&src);
        check(src.As(&eyes[i]), "LeiaSR eye");
        eyes[i]->GetDesc(&desc[i]);
    }
    const UINT w = desc[0].Width, h = desc[0].Height;
    if (w != desc[1].Width || h != desc[1].Height)
        throw LeiaError("LeiaSR: inconsistent eye sizes");
    // Preserve every source pixel, padding mismatched aspect ratios before
    // weaving. Resizing the result after weaving would break lens alignment.
    const int pw = place_.right - place_.left, ph = place_.bottom - place_.top;
    const UINT ew = std::max(w, UINT(MulDiv(int(h), pw, ph)));
    const UINT eh = std::max(h, UINT(MulDiv(int(w), ph, pw)));
    if (ew > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2 || eh > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION)
        throw LeiaError("LeiaSR: stereo input exceeds D3D11 texture limits");
    ctx_->ClearState();
    if (w != width_ || h != height_) {
        ComPtr<ID3D11Device> gpu;
        ctx_->GetDevice(&gpu);
        auto pair = make_texture(gpu.Get(), ew * 2, eh, DXGI_FORMAT_R8G8B8A8_UNORM,
                                 D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        const float black[4] = {0, 0, 0, 1};
        ctx_->ClearRenderTargetView(pair.rtv.Get(), black);
        if (!device_->stereo(pair.srv.Get(), int(ew), int(eh)))
            throw LeiaError("LeiaSR: stereo input refused");
        pair_ = std::move(pair);
        width_ = w;
        height_ = h;
    }
    for (UINT i = 0; i < 2; ++i)
        ctx_->CopySubresourceRegion(pair_.tex.Get(), 0, i * ew + (ew - w) / 2, (eh - h) / 2,
                                    0, eyes[i].Get(), 0, nullptr);
}

void LeiaOutput::present(ID3D11RenderTargetView* target) {
    if (!pair_.tex || !device_->lens(true)) throw LeiaError("LeiaSR: display not ready");
    const LONG w = place_.right - place_.left, h = place_.bottom - place_.top;
    const D3D11_VIEWPORT viewport = {0, 0, float(w), float(h), 0, 1};
    const RECT scissor = {0, 0, w, h};
    ctx_->OMSetRenderTargets(1, &target, nullptr);
    ctx_->RSSetViewports(1, &viewport);
    ctx_->RSSetScissorRects(1, &scissor);
    const bool success = device_->weave();
    ctx_->ClearState();
    if (!success) throw LeiaError("LeiaSR: weave failed");
}

void LeiaOutput::suspend() {
    if (!device_->lens(false)) throw LeiaError("LeiaSR: cannot release the lens");
}

}  // namespace sj3d
