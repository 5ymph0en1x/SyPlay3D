#pragma once
#include <d3d12.h>
#include <wrl/client.h>
#include "bridge/geometry_log.h"
#include "bridge/motion_channel.h"
#include "bridge/surface_channel.h"
#include "core/surface_memory.h"

namespace sj3d {

// Separate descriptors, readbacks and log. No diagnostic owns a game
// texture or makes the publishing path acquire a slot or wait for a fence.
class Signals12 {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    struct Slot {
        Ptr<ID3D12Resource> output,readback;
        uint64_t fence=0;
        SignalFrame frame{};
        bool rejected=false,detail=false,awaiting_colour=false;
    };
    static constexpr unsigned capacity=4;
    Slot slots_[capacity];
    unsigned first_=0,used_=0;
    uint64_t last_probe_=0;
    struct Decision { uint64_t fence=0; MotionProof proof{}; };
    Decision decisions_[capacity]{};
    Ptr<ID3D12RootSignature> root_;
    Ptr<ID3D12DescriptorHeap> heap_;
    Ptr<ID3D12PipelineState> normal_,msaa_;
    Ptr<ID3D12PipelineState> energy_,select_,gather_,gather_msaa_;
    bool aurea_=false;
    SignalHistory history_;
    uint64_t measured_=0;
    DepthSignals latest_{};
    SignalLog log_;
    MotionChannel motion_;
    SurfaceChannel surfaces_;
    BubbleChannel bubbles_;
    LabReceiver lab_;
    BubblePulse pending_{};
    LONG64 producer_id_=0;
    uint32_t attached_=0;
    uint64_t retry_=0;
    void receive_bubbles(uint32_t generation);
    SurfaceMemory memory_;
    SurfaceHints hints_{};
    bool recording_surfaces_=false;

public:
    bool open(ID3D12Device* device,LONG64 id);
    void carry(bool on) { history_.carry(on); }
    bool can_watch() const { return used_+1<capacity; }
    bool ready() const { return history_.ready(); }
    bool continuous() const { return history_.continuous(); }
    bool mapped(uint64_t token) const { return history_.mapped(token); }
    bool believes(uint64_t resource,bool reversed) const { return history_.believes(resource,reversed); }
    MotionProof proof(uint64_t fence) const {
        const auto& d=decisions_[fence%capacity];
        return d.fence==fence ? d.proof : MotionProof{};
    }
    bool record(ID3D12Device* device,ID3D12GraphicsCommandList* list,SignalFrame frame,
                ID3D12Resource* colour,ID3D12Resource* snapshot,ID3D12Resource* layer,
                bool common_colour,bool read_layer);
    void submitted(uint64_t fence);
    void reject(uint64_t fence);
    void collect(uint64_t done);
    std::optional<DepthSignals> observation(uint64_t fence,uint64_t token) const {
        if (fence && measured_==fence && latest_.token==token) return latest_;
        return {};
    }
    void flush();
};

} // namespace sj3d
