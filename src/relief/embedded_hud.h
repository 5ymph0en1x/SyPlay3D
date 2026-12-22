#pragma once

#include "core/hud_map.h"
#include "relief/hud_text.h"
#include "relief/relief.h"
#include <initializer_list>
#include <memory>
#include <optional>

namespace sj3d {

// For games that only publish a composited picture. Run before interpolation
// and restore after stereo projection. The original bridge slot stays intact.
class EmbeddedHud {
public:
    EmbeddedHud(ID3D11Device* device, const ShaderLibrary& shaders);
    ID3D11ShaderResourceView* separate(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                                     ID3D11ShaderResourceView* depth, bool reversed, uint64_t id);
    void restore(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole, const ReliefRenderer& eyes);
    // A picture shown flat. Only follow what stays still: nothing is removed.
    void observe(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole, uint64_t id);
    void reset() { ready_ = pending_ = known_ = false; if (text_) text_->reset(); }
    void set_text_assist(bool enable,const ShaderLibrary& shaders,bool windows=true);
    std::string text_status() const;
    unsigned text_readings() const { return text_ ? text_->readings() : 0; }
    UINT text_sample() const { return text_count_; }
    // Applied to the next picture. Kept until the size of the picture changes.
    void load_map(const HudMap& map);
    // Asks for a copy, then returns it when it is there. Never waits.
    std::optional<HudMap> take_map(ID3D11DeviceContext* ctx);
    // At most one asynchronous 16-byte sample per journal interval.
    std::optional<UINT> sample(ID3D11DeviceContext* ctx);
    UINT stationary_sample() const { return stationary_count_; }
    // Recognised because the depth behind them changed and they did not.
    UINT solid_sample() const { return solid_count_; }
    uint64_t sample_id() const { return sample_id_; }
    const Texture& scene() const { return scene_; }

private:
    friend class HudText;
    std::unique_ptr<HudText> text_;
    bool text_enabled_=false;
    std::string text_error_;
    UINT text_count_=0;
    size_t cell(UINT tile_x, UINT tile_y) const;
    void fit(ID3D11ShaderResourceView* whole, uint64_t id);
    ID3D11ShaderResourceView* scan(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                                   ID3D11ShaderResourceView* depth);
    static void pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* cs, UINT x, UINT y,
                     std::initializer_list<ID3D11ShaderResourceView*> inputs,
                     std::initializer_list<ID3D11UnorderedAccessView*> outputs);
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> guide_cs_, scan_, regions_, join_, remove_, restore_,
        compare_, learn_, gather_, shape_;
    ComPtr<ID3D11Buffer> params_;
    Texture guide_, evidence_[2], region_, labels_, scene_, count_, positions_,
        ink_, behind_, anchors_, near_, solid_, shift_, map_[2];
    ComPtr<ID3D11Texture2D> map_copy_;
    std::optional<HudMap> loaded_;      // to send to the card
    UINT mapped_ = 0;
    bool copying_ = false;
    UINT stationary_count_ = 0, solid_count_ = 0, tick_ = 0;
    ComPtr<ID3D11Texture2D> staging_;
    bool hdr_ = false;
    UINT width_ = 0, height_ = 0, zw_ = 0, zh_ = 0, previous_ = 0;
    // ready: the scene of picture id_ was rebuilt. known: there is a past to compare with.
    bool ready_ = false, reversed_ = false, pending_ = false, known_ = false;
    uint64_t id_ = 0, sample_id_ = 0;
};

}  // namespace sj3d
