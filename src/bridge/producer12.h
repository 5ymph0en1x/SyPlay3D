// The game's end of the bridge, Direct3D 12. Same promises as the Direct3D 11 one.
//
// Each source is copied on its own queue. When the queues differ only a
// private queue waits for both copies and publishes the pair.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <vector>

#include "bridge/producer_base.h"
#include "bridge/survey12.h"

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
                    bool probe_only = false);
    std::optional<DepthResult12> poll_probe();
    bool probing() const { return survey_.pending(); }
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
                       ID3D12Resource* marker=nullptr,ID3D12Resource* receipt=nullptr);
        HRESULT submit(ID3D12CommandQueue* queue,uint64_t value);
    };
    struct Pair {
        Copy colour,depth;
        ComPtr<ID3D12Resource> snapshot;
        uint64_t done=0;
        ComPtr<ID3D12Resource> marker,receipt;
        uint64_t expected=0,value=0;
        int slot=-1;
        FrameInfo info{};
        bool flat=true, sampled=false, probe_only=false;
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
    uint64_t done_value_ = 0;
    std::vector<Retired> retired_;

    Shape shape_;
    ComPtr<ID3D12Resource> color_[kSlots], depth_[kSlots], extra_[kSlots];
    ComPtr<ID3D12Resource> snapshot_;           // the game's depth, in a readable form
    ComPtr<ID3D12CommandQueue> join_;
    Pair pairs_[2];
    uint64_t verified_=0,mismatches_=0;
    uint32_t forced_flat_=0;
    bool joining_=false, sync_failed_=false;
    ComPtr<ID3D12Fence> written_fence_, read_fence_;
    Handles handles_;
};

}  // namespace sj3d
