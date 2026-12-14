#pragma once

#include <future>
#include "core/gpu.h"
#include "core/layer_analysis.h"

namespace sj3d {

// All state belongs to one renderer. Only the small sample grid crosses
// the GPU boundary. The worker never owns a resource of the game.
class LayerProbe {
public:
    LayerProbe(ID3D11Device* device,const ShaderLibrary& shaders);
    void reset(LayerChoice initial={});
    std::optional<LayerAnalysis> tick(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* whole,
        ID3D11ShaderResourceView* depth,ID3D11ShaderResourceView* extra,LayerSource source,
        bool reversed,bool sdr,uint64_t id,double now_ms);
    LayerChoice choice() const { return history_.choice(); }
    ID3D11ShaderResourceView* orient(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* depth,bool flip);
private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11ComputeShader> sample_, flip_;
    Texture grid_, aligned_;
    ComPtr<ID3D11Texture2D> staging_;
    std::future<LayerAnalysis> job_;
    LayerHistory history_;
    uint64_t generation_=0, submitted_=0, last_=0;
    double next_=0;
    unsigned probes_=0;
    bool pending_=false, reverse_=false, sdr_=false;
    LayerSource source_=LayerSource::Composite;
    uint32_t width_=0,height_=0;
};

} // namespace sj3d
