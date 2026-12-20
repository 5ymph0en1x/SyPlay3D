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
    adjustable_ = device_->read_panel(defaults_) && defaults_.valid();
    applied_ = defaults_;
}

LeiaOutput::~LeiaOutput() {
    if (adjustable_ && applied_ != defaults_) device_->write_panel(defaults_);
}

void LeiaOutput::configure(const LeiaTuning& next, const ShaderLibrary& shaders) {
    if (!next.valid()) throw LeiaError("LeiaSR: invalid anti-crosstalk settings");
    if (next == tuning_) return;
    if (next.remap() && !constants_) {
        ComPtr<ID3D11Device> gpu;
        ctx_->GetDevice(&gpu);
        vs_ = shaders.vertex(gpu.Get(), "pack.hlsl", "VS");
        ps_ = shaders.pixel(gpu.Get(), "pack.hlsl", "PS_Leia");
        D3D11_BUFFER_DESC cb{};
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.ByteWidth = 16;
        check(gpu->CreateBuffer(&cb, nullptr, &constants_), "LeiaSR colour settings");
    }
    if (adjustable_) {
        // Never compound multipliers when switching between presets or comparing.
        const LeiaPanel desired{next.mode < 0 ? defaults_.mode : next.mode,
            defaults_.fixed * next.strength, defaults_.dynamic * next.strength,
            defaults_.contrast * next.contrast};
        if (desired != applied_) {
            if (device_->write_panel(desired)) applied_ = desired;
            else {
                // A runtime can lose its optional settings interface. Keep composing.
                device_->write_panel(defaults_);
                adjustable_ = false;
            }
        }
    }
    tuning_ = next;
}

bool LeiaOutput::connected() const {
    return matches_panel(*device_, place_, place_.right - place_.left, place_.bottom - place_.top);
}

void LeiaOutput::update(const Texture& left, const Texture& right) {
    ID3D11ShaderResourceView* views[] = {left.srv.Get(), right.srv.Get()};
    D3D11_TEXTURE2D_DESC desc[2]{};
    left.tex->GetDesc(&desc[0]);
    right.tex->GetDesc(&desc[1]);
    for (auto* view : views) {
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
        view->GetDesc(&srv);
        if (srv.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
            throw LeiaError("LeiaSR: expected an SDR eye with encoded UNORM values");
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
        slot_width_ = ew;
        slot_height_ = eh;
    }
    original_[0] = left.tex;
    original_[1] = right.tex;
    if (!tuning_.remap()) {
        copy_eyes(pair_.tex.Get());
        return;
    }
    // One draw replaces the two copies. No extra permanent full-size target.
    struct Params { UINT width, height; float scale, bias; };
    const float range = 1 - tuning_.lift;
    const Params params{ew, eh, tuning_.squeeze * range,
                        0.5f * (1 - tuning_.squeeze) * range + tuning_.lift};
    static_assert(sizeof(params) == 16);
    ctx_->UpdateSubresource(constants_.Get(), 0, nullptr, &params, 0, 0);
    const D3D11_VIEWPORT viewport{0, 0, float(2 * ew), float(eh), 0, 1};
    ctx_->OMSetRenderTargets(1, pair_.rtv.GetAddressOf(), nullptr);
    ctx_->RSSetViewports(1, &viewport);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_.Get(), nullptr, 0);
    ctx_->PSSetShader(ps_.Get(), nullptr, 0);
    ctx_->PSSetShaderResources(0, 2, views);
    ctx_->PSSetConstantBuffers(1, 1, constants_.GetAddressOf());
    ctx_->Draw(3, 0);
    ctx_->ClearState();
}

void LeiaOutput::copy_eyes(ID3D11Texture2D* target) const {
    for (UINT i = 0; i < 2; ++i)
        ctx_->CopySubresourceRegion(target, 0, i * slot_width_ + (slot_width_ - width_) / 2,
                                    (slot_height_ - height_) / 2, 0, original_[i].Get(), 0, nullptr);
}

ComPtr<ID3D11Texture2D> LeiaOutput::capture() const {
    if (!pair_.tex || !tuning_.remap()) return pair_.tex;
    ComPtr<ID3D11Device> gpu;
    ctx_->GetDevice(&gpu);
    auto raw = make_texture(gpu.Get(), slot_width_ * 2, slot_height_, DXGI_FORMAT_R8G8B8A8_UNORM,
                            D3D11_BIND_RENDER_TARGET);
    const float black[4] = {0, 0, 0, 1};
    ctx_->ClearRenderTargetView(raw.rtv.Get(), black);
    copy_eyes(raw.tex.Get());
    return raw.tex;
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
