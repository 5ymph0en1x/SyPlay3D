// Native Windows LeiaSR 1.x adapter. This is the only translation unit built
// against the SDK. No SDK code, headers or import libraries enter the game.
#include "apps/leia.h"

#include <sr/weaver/dx11weaver.h>
#include <sr/world/display/display.h>
#include <sr/sense/display/switchablehint.h>

// Optional 1.x interface described by oneup03 (leiasr-integration A.11)
// and SR-lib, SR.hpp (api_expansion). The public DX11 weaver in 1.36.2
// exposes query<T> but omits this declaration. Keep the SDK name, virtual
// base and method order confined to the vendor adapter.
#if __has_include(<sr/weaver/IWeaverSettings.h>)
#include <sr/weaver/IWeaverSettings.h>
#else
namespace SR {
class IWeaverSettings1 : virtual IQueryInterface {
protected:
    IWeaverSettings1() = default;
    virtual ~IWeaverSettings1() = default;
public:
    virtual void setContrast(float) = 0;
    virtual float getContrast() const = 0;
    virtual void setACTMode(WeaverACTMode) = 0;
    virtual WeaverACTMode getACTMode() const = 0;
    virtual void setCrosstalkStaticFactor(float) = 0;
    virtual float getCrosstalkStaticFactor() const = 0;
    virtual void setCrosstalkDynamicFactor(float) = 0;
    virtual float getCrosstalkDynamicFactor() const = 0;
};
}
#endif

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
        // Both views bound to the weaver are UNORM containing encoded sRGB.
        weaver_->setShaderSRGBConversion(true, true);
        context_->initialize();
        weaver_->setLatencyInFrames(1);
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

    bool read_panel(sj3d::LeiaPanel& values) noexcept override try {
        auto* panel = weaver_->query<SR::IWeaverSettings1>();
        if (!panel) return false;
        values = {int(panel->getACTMode()), panel->getCrosstalkStaticFactor(),
                  panel->getCrosstalkDynamicFactor(), panel->getContrast()};
        return true;
    } catch (...) { return false; }

    bool write_panel(const sj3d::LeiaPanel& values) noexcept override try {
        auto* panel = weaver_->query<SR::IWeaverSettings1>();
        if (!panel) return false;
        panel->setACTMode(WeaverACTMode(values.mode));
        panel->setCrosstalkStaticFactor(values.fixed);
        panel->setCrosstalkDynamicFactor(values.dynamic);
        panel->setContrast(values.contrast);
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

extern "C" __declspec(dllexport) sj3d::LeiaDevice* SyPlayOpenLeiaV2() noexcept {
    NativeLeia* device = nullptr;
    try {
        device = new NativeLeia;
        if (device->connect()) return device;
    } catch (...) {}
    if (device) device->release();
    return nullptr;
}
