// A Direct3D 12 game's end of the bridge, for the tests.
#pragma once

#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>

#include "bridge/producer12.h"
#include "bridge_for_tests.h"

namespace sj3d::test {

struct Game12 {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    uint64_t value = 0;

    Game12() {
        ComPtr<ID3D12Debug> debug;
        if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)))) debug->EnableDebugLayer();
        ComPtr<IDXGIFactory6> factory;
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "factory");
        ComPtr<IDXGIAdapter1> adapter;
        if (use_warp()) check(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)), "WARP");
        else check(factory->EnumAdapters1(0, &adapter), "adapter");
        check(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)),
              "D3D12CreateDevice");
        const D3D12_COMMAND_QUEUE_DESC desc = {};
        check(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "queue");
        check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             IID_PPV_ARGS(&allocator)), "allocator");
        check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(),
                                        nullptr, IID_PPV_ARGS(&list)), "list");
        check(list->Close(), "list");
        check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
    }
    ~Game12() { finish(); }

    void finish() {
        queue->Signal(fence.Get(), ++value);
        while (fence->GetCompletedValue() < value) Sleep(0);
    }
    void begin() {
        finish();
        check(allocator->Reset(), "allocator");
        check(list->Reset(allocator.Get(), nullptr), "list");
    }
    void run() {
        check(list->Close(), "list");
        ID3D12CommandList* const lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
    }

    // A texture with these bytes in its first plane, left in `state`.
    ComPtr<ID3D12Resource> texture(UINT w, UINT h, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                                   const void* pixels, UINT pixel_bytes,
                                   D3D12_RESOURCE_STATES state, UINT samples = 1,
                                   const D3D12_CLEAR_VALUE* clear = nullptr) {
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = w;
        d.Height = h;
        d.DepthOrArraySize = d.MipLevels = 1;
        d.Format = format;
        d.SampleDesc.Count = samples;
        d.Flags = flags;
        const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT,
                                            D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                            D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        ComPtr<ID3D12Resource> t, upload;
        check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
                                              pixels ? D3D12_RESOURCE_STATE_COPY_DEST : state,
                                              clear, IID_PPV_ARGS(&t)), "a texture");
        if (!pixels) return t;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT place;
        UINT rows;
        UINT64 row, total;
        device->GetCopyableFootprints(&d, 0, 1, 0, &place, &rows, &row, &total);
        const D3D12_HEAP_PROPERTIES up = {D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                          D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC b = {};
        b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width = total;
        b.Height = b.DepthOrArraySize = b.MipLevels = 1;
        b.SampleDesc.Count = 1;
        b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        check(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &b,
                                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                              IID_PPV_ARGS(&upload)), "an upload");
        uint8_t* to;
        check(upload->Map(0, nullptr, reinterpret_cast<void**>(&to)), "Map");
        for (UINT y = 0; y < h; ++y)
            std::memcpy(to + size_t(y) * place.Footprint.RowPitch,
                        static_cast<const uint8_t*>(pixels) + size_t(y) * w * pixel_bytes,
                        size_t(w) * pixel_bytes);
        upload->Unmap(0, nullptr);
        begin();
        D3D12_TEXTURE_COPY_LOCATION dst = {}, src = {};
        dst.pResource = t.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = upload.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = place;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        barrier(t.Get(), D3D12_RESOURCE_STATE_COPY_DEST, state);
        run();
        finish();
        return t;
    }
    void barrier(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (from == to) return;
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &b);
    }

    // What Direct3D itself finds wrong, since the last call.
    int complaints() {
        ComPtr<ID3D12InfoQueue> info;
        if (FAILED(device.As(&info))) {
            std::printf("    Direct3D 12's checks are not installed on this computer\n");
            return 1;
        }
        int count = 0;
        for (UINT64 i = 0; i < info->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            info->GetMessage(i, nullptr, &size);
            std::vector<char> room(size);
            auto* m = reinterpret_cast<D3D12_MESSAGE*>(room.data());
            if (FAILED(info->GetMessage(i, m, &size)) ||
                m->Severity > D3D12_MESSAGE_SEVERITY_WARNING)
                continue;
            if (++count <= 5) std::printf("    Direct3D 12: %s\n", m->pDescription);
        }
        info->ClearStoredMessages();
        return count;
    }
};

struct Picture12 {
    ComPtr<ID3D12Resource> color, depth;
    std::vector<uint8_t> rgba;
    std::vector<float> z;
    D3D12_RESOURCE_STATES depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    BridgeProducer12::Picture c() const { return {color.Get(), D3D12_RESOURCE_STATE_PRESENT}; }
    BridgeProducer12::Picture d() const { return {depth.Get(), depth_state}; }
};

inline Picture12 picture12(Game12& g, uint32_t w, uint32_t h, uint8_t seed,
                           DXGI_FORMAT color = DXGI_FORMAT_R8G8B8A8_UNORM,
                           D3D12_RESOURCE_STATES depth_state = D3D12_RESOURCE_STATE_DEPTH_WRITE) {
    Picture12 p;
    p.rgba.resize(size_t(w) * h * 4);
    p.z.resize(size_t(w) * h);
    for (size_t i = 0; i < p.rgba.size(); ++i) p.rgba[i] = uint8_t(i * 7 + seed);
    for (size_t i = 0; i < p.z.size(); ++i) p.z[i] = float((i * 31 + seed) % 9973) / 9973.0f;
    p.depth_state = depth_state;
    p.color = g.texture(w, h, color, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, p.rgba.data(), 4,
                        D3D12_RESOURCE_STATE_PRESENT);
    p.depth = g.texture(w, h, DXGI_FORMAT_D32_FLOAT, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                        p.z.data(), 4, depth_state);
    return p;
}

struct Pair12 {
    Game12 game;
    Gpu engine = new_gpu();
    BridgeProducer12 producer;
    BridgeConsumer consumer;
    std::string err;

    explicit Pair12(const wchar_t* name) {
        if (!producer.open(game.device.Get(), name, err)) throw GpuError(err);
        if (!consumer.connect(engine.device.Get(), name, err)) throw GpuError(err);
    }
    Publish send(const Picture12& p, uint64_t id) {
        return producer.publish(game.queue.Get(), p.c(), p.d(), {id, int64_t(id) * 10, true});
    }
    bool shows(const Picture12& p, uint64_t id, BridgeFrame& f) {
        if (!consumer.acquire(engine.ctx.Get(), f, kWait) || f.info.frame_id != id) return false;
        const auto color = bytes_of(engine, f.color.Get()), depth = bytes_of(engine, f.depth.Get());
        return color == p.rgba && depth.size() == p.z.size() * 4 &&
               std::memcmp(depth.data(), p.z.data(), depth.size()) == 0;
    }
};

}  // namespace sj3d::test
