#pragma once

#include "apps/leia.h"
#include "core/gpu.h"

namespace sj3d {

struct LeiaError : GpuError { using GpuError::GpuError; };

struct LeiaTuning {
    int mode = -1; // panel default, off, static, dynamic
    float strength = 1, contrast = 1; // multipliers of the panel calibration
    float squeeze = 1, lift = 0;      // SDR composition, independent of panel settings
    bool remap() const { return squeeze != 1 || lift != 0; }
    bool valid() const {
        return mode >= -1 && mode <= 2 && strength >= 0 && strength <= 3 &&
               contrast >= 0.5f && contrast <= 1 && squeeze >= 0.7f && squeeze <= 1 &&
               lift >= 0 && lift <= 0.1f;
    }
    bool operator==(const LeiaTuning&) const = default;
};

// Coordinates in physical desktop pixels, including negative monitor origins.
bool matches_panel(LeiaDevice& device, const RECT& place, int width, int height);

class LeiaOutput {
public:
    LeiaOutput(LeiaPtr device, ID3D11DeviceContext* ctx, HWND window, const RECT& place);
    ~LeiaOutput();
    bool connected() const;
    bool adjustable() const { return adjustable_; }
    const LeiaPanel& defaults() const { return defaults_; }
    const LeiaPanel& applied() const { return applied_; }
    const LeiaTuning& tuning() const { return tuning_; }
    void configure(const LeiaTuning& next, const ShaderLibrary& shaders);
    // Called at the game's cadence, after HUD composition. Input eyes are
    // the engine's full-size RGBA8 textures, already encoded in sRGB.
    void update(const Texture& left, const Texture& right);
    // Screenshots preserve the original eyes, even when the panel needs compensation.
    ComPtr<ID3D11Texture2D> capture() const;
    // Called at display cadence, including when there was no new game image.
    void present(ID3D11RenderTargetView* target);
    void suspend();
    const Texture& pair() const { return pair_; }

private:
    RECT place_;
    ComPtr<ID3D11DeviceContext> ctx_;
    Texture pair_;
    ComPtr<ID3D11Texture2D> original_[2];
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11Buffer> constants_;
    LeiaTuning tuning_;
    LeiaPanel defaults_, applied_;
    bool adjustable_ = false;
    void copy_eyes(ID3D11Texture2D* target) const;
    UINT width_ = 0, height_ = 0;
    UINT slot_width_ = 0, slot_height_ = 0;
    LeiaPtr device_; // released before the pair, context and HWND
};

}  // namespace sj3d
