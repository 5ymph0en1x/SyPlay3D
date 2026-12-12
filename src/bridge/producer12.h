// The game's end of the bridge, Direct3D 12. Same promises as the Direct3D 11 one.
//
// Nothing is recorded in the game's own command lists: each picture is copied by a
// list of ours, on the queue that presents it, once everything before it was
// submitted.
#pragma once

#include <d3d12.h>
#include <wrl/client.h>

#include <vector>

#include "bridge/producer_base.h"

namespace sj3d {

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
                    float empty_alpha = 0);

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

    bool rebuild(const Shape& shape);
    bool make_snapshot(const D3D12_RESOURCE_DESC& depth);
    void drop_textures() override;
    void retire(ComPtr<ID3D12Resource>& texture);
    void tidy();

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12RootSignature> signature_;
    ComPtr<ID3D12PipelineState> copy_depth_, copy_layer_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12DescriptorHeap> views_;        // for each turn, see kViews
    UINT view_size_ = 0;
    Turn turns_[kTurns];
    int turn_ = 0;
    ComPtr<ID3D12Fence> done_;                  // of our submissions, whatever the engine
    uint64_t done_value_ = 0;
    std::vector<Retired> retired_;

    Shape shape_;
    ComPtr<ID3D12Resource> color_[kSlots], depth_[kSlots], extra_[kSlots];
    ComPtr<ID3D12Resource> snapshot_;           // the game's depth, in a readable form
    DXGI_FORMAT snapshot_view_ = DXGI_FORMAT_UNKNOWN;
    ComPtr<ID3D12Fence> written_fence_, read_fence_;
    Handles handles_;
};

}  // namespace sj3d
