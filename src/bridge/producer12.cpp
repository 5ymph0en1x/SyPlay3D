#include "bridge/producer12.h"

#include <d3dcompiler.h>

#include <cstdio>
#include <cstring>

namespace sj3d {
namespace {

constexpr char kCopyDepth[] = R"(
Texture2D<float> src : register(t0);
RWTexture2D<float> dst : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) { dst[id.xy] = src[id.xy]; }
)";

// A layer of the game's, as opacity whatever it counts its alpha from. It is read where
// it is: to move it to another state, one would have to know where each of its smaller
// copies is, and ReShade does not say.
constexpr char kCopyLayer[] = R"(
Texture2D<float4> src : register(t0);
RWTexture2D<unorm float4> dst : register(u0);
cbuffer Constants : register(b0) { uint inverted; };
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const float4 v = src[id.xy];
    dst[id.xy] = float4(v.rgb, inverted ? 1.0 - v.a : v.a);
}
)";

// Of each turn: the depth, its copy, the layer, its copy.
constexpr UINT kViews = 4;
constexpr DXGI_FORMAT kLayerFormat = DXGI_FORMAT_R8G8B8A8_UNORM;

constexpr D3D12_RESOURCE_STATES kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

struct Family {
    DXGI_FORMAT typeless, readable;             // readable = its depth alone
};
Family family_of(DXGI_FORMAT format) {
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

// A layer's bytes as they are, when its texture lets them be read so.
DXGI_FORMAT plain_view(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        default: return format;
    }
}

D3D12_RESOURCE_DESC texture_desc(UINT64 width, UINT height, DXGI_FORMAT format,
                                 D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = d.MipLevels = 1;
    d.Format = format;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    return d;
}

// Only the first subresource: of a depth buffer, its depth, whatever its stencil does.
class Barriers {
public:
    void add(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        if (!r || from == to) return;
        D3D12_RESOURCE_BARRIER& b = all_[count_++];
        b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {r, 0, from, to};
    }
    void record(ID3D12GraphicsCommandList* list) {
        if (count_) list->ResourceBarrier(count_, all_);
        count_ = 0;
    }

private:
    D3D12_RESOURCE_BARRIER all_[8];
    UINT count_ = 0;
};

}  // namespace

BridgeProducer12::~BridgeProducer12() { close(); }

bool BridgeProducer12::open(ID3D12Device* device, const std::wstring& name, std::string& err) {
    close();
    const auto give_up = [&](const char* what, HRESULT hr) {
        fail(what, hr);
        err = error_;
        close();
        return false;
    };
    device_ = device;
    // The game has the library; a Direct3D 11 game, where this code also lives, must
    // not be made to load it.
    const HMODULE library = GetModuleHandleW(L"d3d12.dll");
    const auto serialize =
        library ? reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(reinterpret_cast<void*>(
                      GetProcAddress(library, "D3D12SerializeRootSignature")))
                : nullptr;
    if (!serialize) return give_up("d3d12.dll", E_NOINTERFACE);

    const D3D12_DESCRIPTOR_RANGE ranges[2] = {
        {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0},
        {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 1}};
    D3D12_ROOT_PARAMETER parameters[2] = {};
    parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    parameters[0].DescriptorTable = {2, ranges};
    parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    parameters[1].Constants = {0, 0, 1};
    const D3D12_ROOT_SIGNATURE_DESC root = {2, parameters, 0, nullptr,
                                            D3D12_ROOT_SIGNATURE_FLAG_NONE};
    ComPtr<ID3DBlob> blob;
    HRESULT hr = serialize(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr);
    if (SUCCEEDED(hr))
        hr = device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&signature_));
    if (FAILED(hr)) return give_up("the root signature", hr);
    const auto make = [&](const char* source, ComPtr<ID3D12PipelineState>& pipeline) {
        ComPtr<ID3DBlob> code;
        HRESULT made = D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, "main",
                                  "cs_5_0", 0, 0, &code, nullptr);
        if (FAILED(made)) return made;
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc = {};
        desc.pRootSignature = signature_.Get();
        desc.CS = {code->GetBufferPointer(), code->GetBufferSize()};
        return device_->CreateComputePipelineState(&desc, IID_PPV_ARGS(&pipeline));
    };
    if (FAILED(hr = make(kCopyDepth, copy_depth_))) return give_up("the depth's copy", hr);
    if (FAILED(hr = make(kCopyLayer, copy_layer_))) return give_up("the layer's copy", hr);

    const D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV,
                                             kViews * kTurns, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    hr = device_->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views_));
    if (FAILED(hr)) return give_up("the descriptors", hr);
    view_size_ = device_->GetDescriptorHandleIncrementSize(heap.Type);
    for (Turn& t : turns_) {
        t.done = 0;
        hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             IID_PPV_ARGS(&t.allocator));
        if (FAILED(hr)) return give_up("CreateCommandAllocator", hr);
    }
    hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                    turns_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_));
    if (SUCCEEDED(hr)) hr = list_->Close();
    if (FAILED(hr)) return give_up("CreateCommandList", hr);
    done_value_ = 0;
    turn_ = 0;
    hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&done_));
    if (FAILED(hr)) return give_up("CreateFence", hr);

    if (!open_memory(device_->GetAdapterLuid(), name, err)) {
        close();
        return false;
    }
    return true;
}

void BridgeProducer12::finish() {
    if (done_ && done_->GetCompletedValue() < done_value_) {
        const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (event && SUCCEEDED(done_->SetEventOnCompletion(done_value_, event)))
            WaitForSingleObject(event, 1000);
        if (event) CloseHandle(event);
    }
    tidy();
}

void BridgeProducer12::close() {
    finish();
    drop_textures();
    retired_.clear();
    close_memory();
    list_.Reset();
    for (Turn& t : turns_) t = {};
    views_.Reset();
    copy_depth_.Reset();
    copy_layer_.Reset();
    signature_.Reset();
    done_.Reset();
    done_value_ = 0;
    device_.Reset();
}

// The card may still be reading or writing it.
void BridgeProducer12::retire(ComPtr<ID3D12Resource>& texture) {
    if (!texture) return;
    if (retired_.empty() || retired_.back().done != done_value_)
        retired_.push_back({{}, done_value_});
    retired_.back().textures.push_back(std::move(texture));
    texture.Reset();
}

void BridgeProducer12::tidy() {
    if (!done_) return;
    const uint64_t done = done_->GetCompletedValue();
    std::erase_if(retired_, [&](const Retired& r) { return r.done <= done; });
    for (Turn& t : turns_)
        if (t.done <= done) {
            t.depth.Reset();
            t.layer.Reset();
        }
}

void BridgeProducer12::drop_textures() {
    handles_.close();
    for (int i = 0; i < kSlots; ++i) {
        retire(color_[i]);
        retire(depth_[i]);
        retire(extra_[i]);
    }
    retire(snapshot_);
    // A fence is kept alive by the signals that were asked for.
    written_fence_.Reset();
    read_fence_.Reset();
    shape_ = {};
    tidy();
}

bool BridgeProducer12::rebuild(const Shape& shape) {
    drop_textures();
    const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                        D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
    // Both cards' sides use them without announcing it to each other; and Direct3D 11
    // only opens a lone channel with all three (tried, December 2026).
    constexpr D3D12_RESOURCE_FLAGS kPicture = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET |
                                              D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
    const auto make = [&](const D3D12_RESOURCE_DESC& desc, ComPtr<ID3D12Resource>& texture,
                          HANDLE& handle) {
        HRESULT hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc,
                                                      D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                      IID_PPV_ARGS(&texture));
        if (SUCCEEDED(hr))
            hr = device_->CreateSharedHandle(texture.Get(), nullptr, GENERIC_ALL, nullptr,
                                             &handle);
        return hr;
    };
    const auto picture = texture_desc(shape.width, shape.height, shape.format, kPicture);
    constexpr auto kComputed = kPicture | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    const auto lone = texture_desc(shape.depth_width, shape.depth_height, DXGI_FORMAT_R32_FLOAT,
                                   kComputed);
    const auto extra = texture_desc(shape.width, shape.height, shape.extra,
                                    shape.extra == kLayerFormat ? kComputed : kPicture);
    HRESULT hr = S_OK;
    for (int i = 0; i < kSlots; ++i) {
        if (FAILED(hr = make(picture, color_[i], handles_.color[i])))
            return fail("the shared colour texture", hr);
        if (FAILED(hr = make(lone, depth_[i], handles_.depth[i])))
            return fail("the shared depth texture", hr);
        if (shape.extra != DXGI_FORMAT_UNKNOWN &&
            FAILED(hr = make(extra, extra_[i], handles_.extra[i])))
            return fail("the shared extra texture", hr);
    }
    const auto fence = [&](ComPtr<ID3D12Fence>& f, HANDLE& handle) {
        hr = device_->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&f));
        if (SUCCEEDED(hr))
            hr = device_->CreateSharedHandle(f.Get(), nullptr, GENERIC_ALL, nullptr, &handle);
        return SUCCEEDED(hr);
    };
    if (!fence(written_fence_, handles_.written) || !fence(read_fence_, handles_.read))
        return fail("the shared fences", hr);
    describe(shape, handles_);
    shape_ = shape;
    return true;
}

bool BridgeProducer12::make_snapshot(const D3D12_RESOURCE_DESC& depth) {
    const Family family = family_of(depth.Format);
    if (snapshot_) {
        const D3D12_RESOURCE_DESC ours = snapshot_->GetDesc();
        if (ours.Width == depth.Width && ours.Height == depth.Height &&
            ours.Format == family.typeless)
            return true;
        retire(snapshot_);
    }
    const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                        D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
    const auto desc = texture_desc(depth.Width, depth.Height, family.typeless,
                                   D3D12_RESOURCE_FLAG_NONE);
    const HRESULT hr = device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                        D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                        IID_PPV_ARGS(&snapshot_));
    snapshot_view_ = family.readable;
    return SUCCEEDED(hr) || fail("the depth's copy", hr);
}

Publish BridgeProducer12::publish(ID3D12CommandQueue* queue, const Picture& color,
                                  const Picture& depth, const FrameInfo& info, Extra kind,
                                  const Picture& extra_picture, float empty_alpha) {
    tidy();
    if (!is_open() || !queue || !color.resource) {
        error_ = "publish: not open, or no picture";
        return Publish::Failed;
    }
    if (!engine_present()) return Publish::Idle;

    const D3D12_RESOURCE_DESC color_desc = color.resource->GetDesc();
    D3D12_RESOURCE_DESC depth_desc = {};
    if (depth.resource) {
        depth_desc = depth.resource->GetDesc();
    } else {
        // Whatever the last scene had: a menu must not cost new textures.
        depth_desc.SampleDesc.Count = 1;
        depth_desc.Width = shape_.depth_width ? shape_.depth_width : color_desc.Width;
        depth_desc.Height = shape_.depth_height ? shape_.depth_height : color_desc.Height;
        depth_desc.Format = DXGI_FORMAT_D32_FLOAT;
    }
    Picture extra = extra_picture;
    DXGI_FORMAT extra_format = shape_.extra;
    if (extra.resource) {
        const D3D12_RESOURCE_DESC d = extra.resource->GetDesc();
        if (kind == Extra::None || d.Width != color_desc.Width ||
            d.Height != color_desc.Height || d.SampleDesc.Count != 1 ||
            shareable(d.Format) == DXGI_FORMAT_UNKNOWN)
            extra = {};
        else
            extra_format = kind == Extra::Layer ? kLayerFormat : shareable(d.Format);
    }
    // A layer is read by a shader, any other extra copied like the picture.
    ID3D12Resource* const layer = kind == Extra::Layer ? extra.resource : nullptr;
    const Picture twin = layer ? Picture{} : extra;
    const Shape shape{uint32_t(color_desc.Width), color_desc.Height,
                      uint32_t(depth_desc.Width), depth_desc.Height,
                      shareable(color_desc.Format), extra_format};
    if (shape.format == DXGI_FORMAT_UNKNOWN || color_desc.SampleDesc.Count != 1 ||
        depth_desc.SampleDesc.Count != 1 ||
        family_of(depth_desc.Format).typeless == DXGI_FORMAT_UNKNOWN) {
        char text[160];
        std::snprintf(text, sizeof text,
                      "publish: colour format %d / %u samples, depth format %d / %u samples "
                      "not handled",
                      int(color_desc.Format), color_desc.SampleDesc.Count,
                      int(depth_desc.Format), depth_desc.SampleDesc.Count);
        error_ = text;
        return Publish::Failed;
    }
    if (shape != shape_) {
        if (!may_rebuild()) return Publish::Settling;
        if (!rebuild(shape)) {
            drop_textures();
            return Publish::Failed;
        }
    }
    if (depth.resource && !make_snapshot(depth_desc)) return Publish::Failed;

    // The card may be several pictures late: then the oldest submission's memory is
    // not free yet either.
    Turn& turn = turns_[turn_];
    if (done_->GetCompletedValue() < turn.done) return Publish::Busy;
    const int index =
        take_slot(read_fence_->GetCompletedValue(), written_fence_->GetCompletedValue());
    if (index < 0) return Publish::Busy;

    HRESULT hr = turn.allocator->Reset();
    if (SUCCEEDED(hr)) hr = list_->Reset(turn.allocator.Get(), copy_depth_.Get());
    if (FAILED(hr)) {
        give_back(index);
        fail("the command list", hr);
        return Publish::Failed;
    }
    const auto copy = [&](ID3D12Resource* from, ID3D12Resource* to) {
        D3D12_TEXTURE_COPY_LOCATION src = {}, dst = {};
        src.Type = dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = from;
        dst.pResource = to;
        list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    };
    Barriers barriers;
    barriers.add(color.resource, color.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barriers.add(depth.resource, depth.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barriers.add(twin.resource, twin.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    barriers.record(list_.Get());
    copy(color.resource, color_[index].Get());
    if (twin.resource) copy(twin.resource, extra_[index].Get());
    if (depth.resource) copy(depth.resource, snapshot_.Get());
    barriers.add(color.resource, D3D12_RESOURCE_STATE_COPY_SOURCE, color.state);
    barriers.add(depth.resource, D3D12_RESOURCE_STATE_COPY_SOURCE, depth.state);
    barriers.add(twin.resource, D3D12_RESOURCE_STATE_COPY_SOURCE, twin.state);
    if (depth.resource)
        barriers.add(snapshot_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, kRead);
    barriers.record(list_.Get());
    // One texture read into another by a shader; `pair` is which of the turn's views.
    const auto compute = [&](ID3D12PipelineState* shader, UINT pair, ID3D12Resource* from,
                             DXGI_FORMAT as, ID3D12Resource* to, uint32_t constant, UINT width,
                             UINT height) {
        const UINT first = kViews * UINT(turn_) + 2 * pair;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu = views_->GetCPUDescriptorHandleForHeapStart();
        D3D12_GPU_DESCRIPTOR_HANDLE gpu = views_->GetGPUDescriptorHandleForHeapStart();
        cpu.ptr += SIZE_T(first) * view_size_;
        gpu.ptr += UINT64(first) * view_size_;
        D3D12_SHADER_RESOURCE_VIEW_DESC view = {};
        view.Format = as;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(from, &view, cpu);
        cpu.ptr += view_size_;
        device_->CreateUnorderedAccessView(to, nullptr, nullptr, cpu);
        ID3D12DescriptorHeap* const heaps[] = {views_.Get()};
        list_->SetDescriptorHeaps(1, heaps);
        list_->SetComputeRootSignature(signature_.Get());
        list_->SetPipelineState(shader);
        list_->SetComputeRootDescriptorTable(0, gpu);
        list_->SetComputeRoot32BitConstant(1, constant, 0);
        list_->Dispatch((width + 7) / 8, (height + 7) / 8, 1);
    };
    if (layer)
        compute(copy_layer_.Get(), 1, layer, plain_view(layer->GetDesc().Format),
                extra_[index].Get(), empty_alpha > 0.5f, shape.width, shape.height);
    if (depth.resource) {
        compute(copy_depth_.Get(), 0, snapshot_.Get(), snapshot_view_, depth_[index].Get(), 0,
                shape.depth_width, shape.depth_height);
        barriers.add(snapshot_.Get(), kRead, D3D12_RESOURCE_STATE_COPY_DEST);
        barriers.record(list_.Get());
    }
    hr = list_->Close();
    if (FAILED(hr)) {
        give_back(index);
        fail("the command list", hr);
        return Publish::Failed;
    }
    ID3D12CommandList* const lists[] = {list_.Get()};
    queue->ExecuteCommandLists(1, lists);
    const uint64_t value = next_value();
    queue->Signal(written_fence_.Get(), value);
    queue->Signal(done_.Get(), ++done_value_);
    turn.done = done_value_;
    turn.depth = depth.resource;
    turn.layer = layer;
    turn_ = (turn_ + 1) % kTurns;
    hand_over(index, value, info, depth.resource == nullptr,
              extra.resource ? kind : Extra::None);
    return Publish::Done;
}

}  // namespace sj3d
