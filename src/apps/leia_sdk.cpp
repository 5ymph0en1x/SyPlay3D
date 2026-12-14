// Native Windows LeiaSR 1.x adapter. This is the only translation unit built
// against the SDK. No SDK code, headers or import libraries enter the game.
#include "apps/leia.h"

#include <sr/weaver/dx11weaver.h>
#include <sr/world/display/display.h>
#include <sr/sense/display/switchablehint.h>

namespace {

class NativeLeia final : public sj3d::LeiaDevice {
    SR::SRContext* context_ = nullptr;
    SR::IDisplayManager* manager_ = nullptr;
    SR::IDX11Weaver1* weaver_ = nullptr;
    SR::SwitchableLensHint* hint_ = nullptr;  // owned by the context
    bool active_ = false;
public:
    bool connect() {
        // Probing the display and waiting for the game must not request 3D.
        context_ = SR::SRContext::create(false, SR::SRContext::NonBlockingClientMode);
        if (!context_) return false;
        manager_ = SR::GetDisplayManagerInstance(*context_);
        return manager_ != nullptr;
    }

    bool display(RECT& desktop) noexcept override try {
        auto* panel = manager_->getPrimaryActiveSRDisplay();
        if (!panel || !panel->isValid()) return false;
        const auto bounds = panel->getLocation();
        desktop = {LONG(bounds.left), LONG(bounds.top), LONG(bounds.right), LONG(bounds.bottom)};
        return !IsRectEmpty(&desktop);
    } catch (...) { return false; }

    bool start(ID3D11DeviceContext* ctx, HWND window) noexcept override try {
        // Fixed lenses can have no hint. Register all senses before initialize.
        try { hint_ = SR::SwitchableLensHint::create(*context_); }
        catch (...) { hint_ = nullptr; }
        const auto result = SR::CreateDX11Weaver(context_, ctx, window, &weaver_);
        if (result != WeaverErrorCode::WeaverSuccess || !weaver_) return false;
        context_->initialize();
        weaver_->setLatencyInFrames(1);
        // Both views bound to the weaver are UNORM containing encoded sRGB.
        weaver_->setShaderSRGBConversion(true, true);
        if (hint_) hint_->disable();
        return true;
    } catch (...) { return false; }

    bool stereo(ID3D11ShaderResourceView* pair, int eye_width, int eye_height) noexcept override try {
        weaver_->setInputViewTexture(pair, eye_width, eye_height, DXGI_FORMAT_R8G8B8A8_UNORM);
        return true;
    } catch (...) { return false; }

    bool lens(bool active) noexcept override try {
        if (hint_ && active != active_) {
            if (active) hint_->enable();
            else hint_->disable();
        }
        active_ = active;
        return true;
    } catch (...) { return false; }

    bool weave() noexcept override try {
        weaver_->weave();
        return true;
    } catch (...) { return false; }

    void release() noexcept override {
        lens(false);
        try { if (weaver_) weaver_->destroy(); } catch (...) {}
        try { if (context_) SR::SRContext::deleteSRContext(context_); } catch (...) {}
        delete this;
    }
};

}  // namespace

extern "C" __declspec(dllexport) sj3d::LeiaDevice* SyPlayOpenLeiaV1() noexcept {
    NativeLeia* device = nullptr;
    try {
        device = new NativeLeia;
        if (device->connect()) return device;
    } catch (...) {}
    if (device) device->release();
    return nullptr;
}
