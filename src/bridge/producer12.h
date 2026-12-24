// The game's end of the bridge, Direct3D 12. Same promises as the Direct3D 11 one.
//
// Each source is copied on its own queue. When the queues differ only a
// private queue waits for both copies and publishes the pair.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <vector>
#include <memory>
#include "bridge/signals12.h"

#include "bridge/producer_base.h"
#include "bridge/survey12.h"
#include "bridge/route_trace.h"

namespace sj3d {

// Written on the game's list after a private snapshot. The value identifies
// a recording, so a replay must never use it as proof of a new submission.
struct Stamp12 {
    ID3D12Resource* buffer=nullptr;
    uint64_t expected=0;
};
class StampWriter12 {
public:
    uint64_t record(ID3D12Device* device,ID3D12GraphicsCommandList* list,
                    Microsoft::WRL::ComPtr<ID3D12Resource>& marker);
private:
    Microsoft::WRL::ComPtr<ID3D12Resource> digits_;
    uint64_t serial_=0;
};

class BridgeProducer12 : public ProducerBase {
public:
    BridgeProducer12() = default;
    ~BridgeProducer12();

    bool open(ID3D12Device* device, const std::wstring& name, std::string& err);
    void close();               // after finish()
    // Waits for the card to be done with our copies, one second at most: Direct3D 12
    // does not keep alive what a list still uses. Also needed before the game gives
    // its swap chain another size.
    void finish();

    // Also gives back, when the card is done with them, the textures of former sizes.
    bool wanted() {
        tidy();
        return ProducerBase::wanted();
    }

    // A texture of the game and the state it is in, where it is put back.
    struct Picture {
        ID3D12Resource* resource = nullptr;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
    };
    // As BridgeProducer::publish(). `depth` is the depth buffer itself, `extra` what
    // tells the interface apart, of the size of the picture. A layer is only read: its
    // state must let a shader do so. `empty_alpha` is its alpha where there is nothing.
    Publish publish(ID3D12CommandQueue* queue, const Picture& color, const Picture& depth,
                    const FrameInfo& info, Extra kind = Extra::None, const Picture& extra = {},
                    float empty_alpha = 0, const DepthProbe12& probe = {},
                    ID3D12CommandQueue* depth_queue = nullptr,Stamp12 stamp = {},
                    bool probe_only = false,SignalOrigin origin = {},uint64_t receipt_token=0,
                    FollowMode follow=FollowMode::Off,const Picture& watch={});
    // What was submitted last, and whether the card is done with it.
    uint64_t submitted() const { return done_value_; }
    bool done(uint64_t submission) const { return !done_ || done_->GetCompletedValue() >= submission; }
    bool can_watch() const { return signals_ && signals_->can_watch(); }
    bool ready_to_recover() const { return signals_ && signals_->ready(); }
    bool continuous() const { return signals_ && signals_->continuous(); }
    bool mapped(uint64_t token) const { return signals_ && signals_->mapped(token); }
    bool believes(uint64_t resource,bool reversed) const { return signals_ && signals_->believes(resource,reversed); }
    uint64_t searched() const { return searched_; }
    uint64_t recovered() const { return recovered_; }
    uint64_t refused() const { return refused_; }
    uint64_t maintained() const { return maintained_; }
    uint64_t denied() const { return denied_; }
    uint64_t watched() const { return watched_; }
    uint32_t additional_pairs() const { return additional_; }
    uint32_t relayed_trials() const { return relayed_trials_; }
    // The device owns this optional observer for longer than the bridge.
    void observe_receipts(RouteTrace& observer) { receipt_trace_=&observer; }
    // carry: between two strict proofs, the relief goes on as conviction.h says.
    bool start_signals(bool carry=false);
    std::optional<DepthResult12> poll_probe();
    // The witnesses of an earlier probe. Empty until their thread is done.
    std::optional<WitnessResult> poll_witness() { return witnesses_.poll(); }
    void forget_witness() { witnesses_.discard(); }
    void scout(ScoutChannel& output,const ProbeTag& tag) const { survey_.scout(output,tag); }
    CornerSample inspect_corner(CornerObserver& observer,const DepthSignals& signal,bool blocked,
                                ProbeChannel* output=nullptr,ProbeTag tag={}) {
        return survey_.inspect_corner(observer,signal,blocked,output,tag);
    }
    bool probing() const { return survey_.pending(); }
    uint64_t last_bad_picture() const { return last_bad_picture_; }
    uint64_t verified() const { return verified_; }
    uint64_t mismatches() const { return mismatches_; }
    uint32_t forced_flat() const { return forced_flat_; }

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static constexpr int kTurns = kSlots + 2;
    struct Turn {                   // what one submission needs until it is done
        ComPtr<ID3D12CommandAllocator> allocator;
        // The game may free its depth as soon as ITS work on it is done, not ours.
        // (Never the shown picture: a reference to it would forbid a new size.)
        ComPtr<ID3D12Resource> depth, layer;
        int private_slot=-1; // release an unstamped private survey only after its fence
        uint64_t done = 0;
    };
    struct Retired {
        std::vector<ComPtr<ID3D12Resource>> textures;
        uint64_t done = 0;
    };
    struct Copy {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        ComPtr<ID3D12Fence> ready;
        uint64_t submitted=0;
        HRESULT record(ID3D12Device* device,Picture source,ID3D12Resource* target,
                       ID3D12Resource* marker=nullptr,ID3D12Resource* receipt=nullptr,
                       Signals12* writer=nullptr,const SignalFrame* tracking=nullptr);
        HRESULT submit(ID3D12CommandQueue* queue,uint64_t value);
    };
    struct Pair {
        Copy colour,depth;
        ComPtr<ID3D12Resource> snapshot;
        uint64_t done=0;
        ComPtr<ID3D12Resource> marker,receipt;
        uint64_t expected=0,value=0;
        uint64_t receipt_token=0;
        uint32_t receipt_generation=0;
        int slot=-1;
        FrameInfo info{};
        bool flat=true, sampled=false, probe_only=false,verified=false;
        bool regional=false, snapshot_recorded=false;
        FollowMode follow=FollowMode::Off;
    };

    bool rebuild(const Shape& shape);
    bool make_snapshot(const D3D12_RESOURCE_DESC& depth,ComPtr<ID3D12Resource>& target,bool bounded);
    void drop_textures() override;
    void retire(ComPtr<ID3D12Resource>& texture);
    void tidy();

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> signature_;
    ComPtr<ID3D12PipelineState> copy_depth_, normal_ms_, reversed_ms_, copy_layer_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12DescriptorHeap> views_;        // for each turn, see kViews
    UINT view_size_ = 0;
    Turn turns_[kTurns];
    int turn_ = 0;
    ComPtr<ID3D12Fence> done_;                  // of our submissions, whatever the engine
    Survey12 survey_;
    WitnessWorker witnesses_;
    std::unique_ptr<Signals12> signals_;
    uint64_t done_value_ = 0;
    std::vector<Retired> retired_;

    Shape shape_;
    ComPtr<ID3D12Resource> color_[kSlots], depth_[kSlots], extra_[kSlots];
    ComPtr<ID3D12Resource> snapshot_;           // the game's depth, in a readable form
    ComPtr<ID3D12CommandQueue> join_;
    Pair pairs_[2];
    RouteTrace* receipt_trace_=nullptr;
    uint64_t verified_=0,mismatches_=0,last_bad_picture_=0;
    // One StampWriter12 serial per device, independent of survey tokens.
    uint64_t written_stamp_=0;
    uint32_t forced_flat_=0,additional_=0,relayed_trials_=0;
    uint64_t maintained_=0,denied_=0,watched_=0;
    uint64_t searched_=0,recovered_=0,refused_=0;
    uint64_t still_=0,preserved_=0,replayed_=0;
    uint64_t mapped_=0,map_trials_=0,map_checks_=0;
    uint64_t relative_tests_=0,relative_proofs_=0,relative_kept_=0;
    uint64_t dense_tests_=0,dense_kept_=0,dense_rays_=0;
    uint64_t aurea_blocks_=0,aurea_pairs_=0,aurea_peaks_=0,aurea_confirmed_=0,aurea_kept_=0;
    uint64_t regional_requests_=0,regional_checks_=0,regional_kept_=0,independent_=0;
    uint64_t temporal_tests_=0,temporal_proofs_=0,temporal_kept_=0;
    uint64_t reported_tracking_=0;
    CloudResult last_cloud_=CloudResult::Off;
    FollowMode last_trial_=FollowMode::Off;
    bool last_keep_=false,search_blocked_=false;
    bool joining_=false, sync_failed_=false;
    ComPtr<ID3D12Fence> written_fence_, read_fence_;
    Handles handles_;
};

}  // namespace sj3d
