// Runs shaders/interface.hlsl: the game's interface over the two eyes, as the
// subtitles of a film.
#pragma once

#include <initializer_list>

#include "core/gpu.h"
#include "relief/markers.h"
#include "relief/relief.h"

namespace sj3d {

// Disparities are fractions of the image width, positive in front of the screen.
struct InterfaceSettings {
    float depth = 0.0f;            // when nothing is in its way
    float margin = 0.002f;         // in front of what it covers
    float limit = 0.020f;          // never further out
    bool follow = true;            // false: always at `depth`, the sight too
    // Where the game has its sight, as fractions of the picture.
    float sight_x = 0.5f, sight_y = 0.5f;
    // How a game bends an interface it draws apart: across, then up and down.
    float curve_x = 0.0f, curve_y = 0.0f;
    // The small things a game pins on its world each go on what they cover (markers.h).
    // Only for a game that gives its interface alone.
    bool markers = true;
    // One picture alone has no motion to judge by: every small island is in the scene.
    bool at_once = false;
    bool linear_hud = false;       // paired clean + final images blended in linear light
};

class InterfaceLayer {
public:
    InterfaceLayer(ID3D11Device* device, const ShaderLibrary& shaders);

    // For a game that gives its interface alone, as a layer of the picture's size: the
    // picture as it would be without it. Valid until the next call.
    ID3D11ShaderResourceView* under(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                                    ID3D11ShaderResourceView* alone,
                                    const InterfaceSettings& settings = {});

    // `whole` is the picture as the game shows it, `clean` the same without its
    // interface; `relief` has just rendered the clean one. `elapsed_ms` since the
    // last picture: the depth moves smoothly, not at once.
    void render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                ID3D11ShaderResourceView* clean, const ReliefRenderer& relief,
                const InterfaceSettings& settings, float elapsed_ms);

    const Texture& eye(int index) const { return eye_[index]; }
    ID3D11ShaderResourceView* eye_linear(int index) const { return eye_linear_[index].Get(); }
    const Texture& layer() const { return layer_; }
    // The kind of every pixel as it was laid: 0 the sheet, 1 the sight, in between what is
    // pinned on the world.
    const Texture& sight() const { return tracking_ ? markers_.kinds() : sight_; }
    // The followed islands (InterfaceMarkers::kMarkers of Marker) and what the card keeps
    // between pictures, for tests; null when nothing is followed.
    ID3D11Buffer* markers() const { return tracking_ ? markers_.records() : nullptr; }
    ID3D11Buffer* marker_numbers() const { return tracking_ ? markers_.numbers() : nullptr; }
    // Never waits: the newest counts the card has finished, false when none is new.
    bool read_markers(ID3D11DeviceContext* ctx, MarkerCounts& out) { return markers_.read(ctx, out); }
    // Two numbers, in pixels: the interface's disparity and the sight's.
    ID3D11Buffer* chosen() const { return chosen_.Get(); }
    // The next picture follows nothing: another game, another scene.
    void restart() { first_ = true; }

private:
    void resize(uint32_t width, uint32_t height, bool hdr);

    ComPtr<ID3D11Device> device_;
    void pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* shader,
              std::initializer_list<ID3D11ShaderResourceView*> in,
              ID3D11UnorderedAccessView* out, UINT gx, UINT gy, UINT gz = 1);

    ComPtr<ID3D11ComputeShader> share_cs_, known_cs_, under_cs_;
    ComPtr<ID3D11SamplerState> smooth_;
    Texture known_, under_;         // only made for a game that needs them
    ComPtr<ID3D11ComputeShader> lift_, sort_, clear_, measure_, settle_, lay_;
    ComPtr<ID3D11ComputeShader> lay_markers_;
    ComPtr<ID3D11ShaderResourceView> alone_;   // from under() until render() only
    InterfaceMarkers markers_;
    bool tracking_ = false;
    ComPtr<ID3D11Buffer> cb_[2], counts_, chosen_, solid_;
    ComPtr<ID3D11UnorderedAccessView> counts_uav_, chosen_uav_, solid_uav_;
    ComPtr<ID3D11ShaderResourceView> counts_srv_, chosen_srv_, solid_srv_;
    bool solid_known_ = false;      // under() has just looked at this picture
    Texture layer_, sight_, eye_[2];
    ComPtr<ID3D11ShaderResourceView> eye_linear_[2];
    bool hdr_ = false;
    uint32_t width_ = 0, height_ = 0;
    bool first_ = true;
};

}  // namespace sj3d
