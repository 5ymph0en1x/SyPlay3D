#pragma once

#include "relief/relief.h"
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
    void reset() { ready_ = pending_ = false; }
    // At most one asynchronous 8-byte sample per journal interval.
    std::optional<UINT> sample(ID3D11DeviceContext* ctx);
    UINT stationary_sample() const { return stationary_count_; }
    uint64_t sample_id() const { return sample_id_; }
    const Texture& scene() const { return scene_; }

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> scan_, regions_, join_, remove_, restore_;
    ComPtr<ID3D11Buffer> params_;
    Texture evidence_[2], region_, labels_, scene_, count_, positions_;
    UINT stationary_count_ = 0;
    ComPtr<ID3D11Texture2D> staging_;
    UINT width_ = 0, height_ = 0, zw_ = 0, zh_ = 0, previous_ = 0;
    bool ready_ = false, reversed_ = false, pending_ = false;
    uint64_t id_ = 0, sample_id_ = 0;
};

}  // namespace sj3d
