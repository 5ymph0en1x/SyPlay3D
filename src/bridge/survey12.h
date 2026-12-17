#pragma once

#include <d3d12.h>
#include <wrl/client.h>
#include "bridge/corner_observer.h"
#include "bridge/scout_channel.h"
#include "bridge/witness_worker.h"
#include "core/layer_analysis.h"
#include "core/depth_signals.h"

namespace sj3d {

struct DepthFamily {
    DXGI_FORMAT typeless, readable;             // readable = its depth alone
};
inline DepthFamily family_of(DXGI_FORMAT format) {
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

struct DepthProbe12 {
    uint64_t token=0;   // opaque and unique to a resource, capture point and Z convention
    ID3D12Resource* resource=nullptr;
    D3D12_RESOURCE_STATES state=D3D12_RESOURCE_STATE_COMMON;
    bool reversed=false;
};
struct DepthResult12 {
    uint64_t token=0;
    LayerAnalysis geometry;
    std::optional<DepthSignals> signals;
};

// A single asynchronous measurement at a time. Never expose a trial depth to
// either eye, never hold on to the swap chain, never wait on a GPU fence.
class Survey12 {
public:
    bool record(ID3D12Device* device, ID3D12GraphicsCommandList* list, const DepthProbe12& probe,
                ID3D12Resource* colour, ID3D12Resource* alpha, ID3D12Resource* ready_depth,
                bool separate_colour_copy=false, ColorSpace space=ColorSpace::Sdr);
    void submitted(uint64_t fence) { pending_=fence; }
    void discard_completed(uint64_t fence) {
        if (pending_==fence) { pending_=0; source_.Reset(); }
    }
    bool pending() const { return pending_!=0; }
    uint64_t pending_fence() const { return pending_; }
    // The same grid also goes to `witnesses`, when it has nothing else to do.
    std::optional<DepthResult12> poll(ID3D12Fence* fence,WitnessWorker* witnesses=nullptr);
    CornerSample inspect_corner(CornerObserver& observer,const DepthSignals& signal,bool blocked,
                                ProbeChannel* output,ProbeTag tag);
    // The grid of the last poll, for whoever asks. Before inspect_corner.
    void scout(ScoutChannel& output,ProbeTag tag) const;

private:
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    bool init(ID3D12Device* device);
    Ptr<ID3D12RootSignature> root_;
    Ptr<ID3D12PipelineState> shader_,msaa_;
    Ptr<ID3D12DescriptorHeap> heap_;
    Ptr<ID3D12Resource> grid_,readback_,scratch_,source_;
    uint64_t pending_=0,token_=0;
    bool completed_=false;
    bool disabled_=false,reversed_=false,alpha_=false;
};
} // namespace sj3d
