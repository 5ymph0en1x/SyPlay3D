// sj3d_fakegame12: an ordinary Direct3D 12 game, as far as ReShade and the capture can
// tell. It knows nothing of this project. See fake_game.cpp: the scene stands still,
// except for a square in the first corner that tells the picture's number, in the
// colour and in the depth.
//
//   sj3d_fakegame12 <trick> <truth.sj3d> [--frames N] [--debug]
//
// A picture is four command lists: shadows, two halves of the scene recorded by two
// threads, then the finished picture and its interface.
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "apps/args.h"
#include "core/frame_file.h"

using Microsoft::WRL::ComPtr;
using namespace sj3d;

namespace {

constexpr char kShaders[] = R"(
cbuffer View : register(b0) {
    float4 camera;        // x, 0, 1 = reversed depth, 0
    float4 look;          // colour phase, scale, first row, the square's colour
};
struct Out { float4 pos : SV_Position; float3 world : WORLD; };
static const float2 kCorner[6] = {
    float2(0,0), float2(0,1), float2(1,0), float2(1,0), float2(0,1), float2(1,1)};
static const uint kColumns = 200, kRows = 100;
Out VS(uint vertex : SV_VertexID, uint row : SV_InstanceID) {
    const float2 cell = float2((vertex / 6) % kColumns, row + look.z) + kCorner[vertex % 6];
    Out o;
    const float z = 0.5 + 30.0 * pow(saturate(cell.y / kRows), 2.0);
    const float x = (cell.x / kColumns - 0.5) * (2.0 + 2.6 * z) * look.y;
    const float y = -0.9 + 0.55 * sin(1.7 * x) * cos(0.9 * z);
    o.world = float3(x, y, z);
    const float n = 0.1;
    o.pos = float4((x - camera.x) * 1.5 * 9.0 / 16.0, y * 1.5,
                   camera.z > 0.5 ? n : z - n, z);
    return o;
}
float4 PS(Out i) : SV_Target {
    return float4(0.5 + 0.5 * sin(i.world * float3(5, 9, 3) + look.x + float3(0, 2, 4)), 1);
}
Out FullVS(uint vertex : SV_VertexID) {
    Out o;
    const float2 uv = float2((vertex << 1) & 2, vertex & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
    o.world = float3(uv, 0);
    return o;
}
float4 SquarePS(Out i) : SV_Target { return float4(look.www, 1); }
Texture2D<float4> picture : register(t0);
float4 FinishPS(Out i) : SV_Target { return picture[int2(i.pos.xy)]; }
Texture2D<float4> layer : register(t1);
float4 LayPS(Out i) : SV_Target {
    const float4 over = layer[int2(i.pos.xy)];
    return float4(picture[int2(i.pos.xy)].rgb * (1 - over.a) + over.rgb * over.a, 1);
}
float4 HalfPS(Out i) : SV_Target { return layer[2 * int2(i.pos.xy)]; }
float4 HudPS(Out i) : SV_Target {
    const float2 uv = i.world.xy;
    // A film over everything but the picture's number.
    if (look.y > 0.5) return float4(uv, 0.5, any(i.pos.xy >= 32));
    const bool bar = uv.y > 0.9 && uv.x > 0.05 && uv.x < 0.35;
    const bool cross = all(abs(uv - 0.5) < float2(0.01, 0.018));
    return float4(1, 0.8, 0.2, bar || cross ? 0.75 : 0.0);
}
[numthreads(1, 1, 1)]
void IdleCS() {}
)";

struct Failure {
    std::string text;
};
void must(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char text[160];
    std::snprintf(text, sizeof text, "%s failed (0x%08lX)", what,
                  static_cast<unsigned long>(hr));
    throw Failure{text};
}

constexpr UINT kPictures = 2;           // the processor is this far ahead of the card
constexpr UINT kLists = 4;
constexpr DXGI_FORMAT kShown = DXGI_FORMAT_R10G10B10A2_UNORM;
constexpr DXGI_FORMAT kLayer = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
constexpr auto kTarget = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto kWrite = D3D12_RESOURCE_STATE_DEPTH_WRITE;
constexpr auto kSource = D3D12_RESOURCE_STATE_COPY_SOURCE;
constexpr UINT kAll = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;

class Game {
public:
    static constexpr int kTruth = 45;   // after the resize

    Game(HWND window, std::string trick, bool debug) : trick_(std::move(trick)), debug_(debug) {
        if (debug) {
            ComPtr<ID3D12Debug> layer;
            must(D3D12GetDebugInterface(IID_PPV_ARGS(&layer)), "the debug layer");
            layer->EnableDebugLayer();
        }
        ComPtr<IDXGIFactory6> factory;
        must(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        must(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_)),
             "D3D12CreateDevice");
        const D3D12_COMMAND_QUEUE_DESC queue = {};
        must(device_->CreateCommandQueue(&queue, IID_PPV_ARGS(&queue_)), "the queue");
        must(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "a fence");
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = 640;
        desc.Height = 360;
        desc.Format = kShown;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 3;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain1> chain;
        must(factory->CreateSwapChainForHwnd(queue_.Get(), window, &desc, nullptr, nullptr,
                                             &chain), "the swap chain");
        must(chain.As(&chain_), "IDXGISwapChain3");
        if (trick_ == "hdr")
            must(chain_->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020),
                 "SetColorSpace1");
        for (auto& picture : pictures_)
            for (UINT i = 0; i < kLists; ++i) {
                must(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                     IID_PPV_ARGS(&picture.allocators[i])),
                     "an allocator");
            }
        for (auto& list : lists_) {
            must(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                            pictures_[0].allocators[&list - lists_].Get(),
                                            nullptr, IID_PPV_ARGS(&list)), "a list");
            must(list->Close(), "a list");
        }
        targets_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 6, false);
        depths_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 4, false);
        reads_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
        make_pipelines();
        shadow_ = texture(1024, 1024, DXGI_FORMAT_D32_FLOAT,
                          D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, kWrite, far_value());
        device_->CreateDepthStencilView(shadow_.Get(), nullptr, at(depths_, 0));
        resize(640, 360, false);
    }

    void frame(int index) {
        if (trick_ == "resize" && index == 30) resize(512, 288, true);
        Pending& now = pictures_[count_ % kPictures];
        wait_for(now.fence);
        const UINT shown = chain_->GetCurrentBackBufferIndex();
        const bool menu = trick_ == "menu";
        for (UINT i = 0; i < kLists; ++i) {
            must(now.allocators[i]->Reset(), "an allocator");
            must(lists_[i]->Reset(now.allocators[i].Get(), nullptr), "a list");
            lists_[i]->SetGraphicsRootSignature(signature_.Get());
            lists_[i]->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        }
        // Three threads, and the first list submitted is the last to be recorded.
        std::thread second([&] { half(lists_[1].Get(), 0, index, menu); });
        std::thread third([&] { half(lists_[2].Get(), 1, index, menu); });
        std::thread last([&] { finish(lists_[3].Get(), shown, index); });
        begin(lists_[0].Get());
        second.join();
        third.join();
        last.join();
        ID3D12CommandList* submitted[kLists];
        for (UINT i = 0; i < kLists; ++i) {
            must(lists_[i]->Close(), "Close");
            submitted[i] = lists_[i].Get();
        }
        const auto submit = [&] {
            queue_->ExecuteCommandLists(3, submitted);
            queue_->ExecuteCommandLists(1, submitted + 3);
        };
        // Some games have a thread that only submits.
        if (trick_ == "worker") std::thread(submit).join();
        else submit();
        must(chain_->Present(0, 0), "Present");
        if (trick_ == "generated") must(chain_->Present(0, 0), "Present");    // made of nothing
        queue_->Signal(fence_.Get(), ++value_);
        now.fence = value_;
        ++count_;
        if (index == kTruth) keep_truth();
    }

    void save_truth(const std::filesystem::path& path) {
        truth_.layout.reversed = reversed();
        std::string err;
        const auto aside = std::filesystem::path(path) += ".part";
        if (!save_frame(aside, truth_, err)) throw Failure{err};
        std::filesystem::rename(aside, path);
    }

    // How many references to the device outlive the game's own.
    unsigned long close() {
        wait_for(value_);
        if (debug_) complain();
        ComPtr<ID3D12Device> last = device_;
        if (wake_) CloseHandle(wake_);
        *this = Game();
        return last.Detach()->Release();
    }

private:
    Game() = default;

    struct Pending {
        ComPtr<ID3D12CommandAllocator> allocators[kLists];
        UINT64 fence = 0;
    };

    bool reversed() const { return trick_ != "d24"; }
    float far_value() const { return reversed() ? 0.0f : 1.0f; }

    void wait_for(UINT64 value) {
        if (!fence_ || fence_->GetCompletedValue() >= value) return;
        must(fence_->SetEventOnCompletion(value, wake_), "SetEventOnCompletion");
        WaitForSingleObject(wake_, INFINITE);
    }

    ComPtr<ID3D12DescriptorHeap> heap(D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, bool seen) {
        const D3D12_DESCRIPTOR_HEAP_DESC d = {type, count,
                                              seen ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE
                                                   : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        ComPtr<ID3D12DescriptorHeap> h;
        must(device_->CreateDescriptorHeap(&d, IID_PPV_ARGS(&h)), "descriptors");
        return h;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE at(const ComPtr<ID3D12DescriptorHeap>& h, UINT index) {
        D3D12_CPU_DESCRIPTOR_HANDLE c = h->GetCPUDescriptorHandleForHeapStart();
        c.ptr += SIZE_T(index) * device_->GetDescriptorHandleIncrementSize(h->GetDesc().Type);
        return c;
    }

    ComPtr<ID3D12Resource> texture(UINT w, UINT h, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                                   D3D12_RESOURCE_STATES state, float depth = 0) {
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = w;
        d.Height = h;
        d.DepthOrArraySize = d.MipLevels = 1;
        d.Format = format;
        d.SampleDesc.Count = 1;
        d.Flags = flags;
        const D3D12_HEAP_PROPERTIES p = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                         D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        const bool is_depth = (flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0;
        D3D12_CLEAR_VALUE clear = {};
        clear.Format = is_depth ? depth_view_format(format) : format;
        if (is_depth) clear.DepthStencil.Depth = depth;
        else clear.Color[3] = 1.0f;
        ComPtr<ID3D12Resource> t;
        must(device_->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d, state, &clear,
                                              IID_PPV_ARGS(&t)), "a texture");
        return t;
    }
    static DXGI_FORMAT depth_view_format(DXGI_FORMAT f) {
        return f == DXGI_FORMAT_R32G8X24_TYPELESS ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT
               : f == DXGI_FORMAT_R24G8_TYPELESS  ? DXGI_FORMAT_D24_UNORM_S8_UINT
                                                  : f;
    }

    void make_pipelines() {
        const D3D12_DESCRIPTOR_RANGE range = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
        D3D12_ROOT_PARAMETER parameters[2] = {};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        parameters[0].Constants = {0, 0, 8};
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[1].DescriptorTable = {1, &range};
        const D3D12_ROOT_SIGNATURE_DESC root = {2, parameters, 0, nullptr,
                                                D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob;
        must(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr),
             "the root signature");
        must(device_->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                          IID_PPV_ARGS(&signature_)), "the root signature");
        const auto code = [](const char* entry, const char* target) {
            ComPtr<ID3DBlob> c, errors;
            const HRESULT hr = D3DCompile(kShaders, sizeof kShaders - 1, "fake_game12", nullptr,
                                          nullptr, entry, target, 0, 0, &c, &errors);
            if (FAILED(hr) && errors)
                throw Failure{static_cast<const char*>(errors->GetBufferPointer())};
            must(hr, entry);
            return c;
        };
        enum class Test { Off, Scene, Always };
        const auto scene_format =
            reversed() ? DXGI_FORMAT_D32_FLOAT_S8X24_UINT : DXGI_FORMAT_D24_UNORM_S8_UINT;
        const auto make = [&](const ComPtr<ID3DBlob>& vs, const ComPtr<ID3DBlob>& ps,
                              DXGI_FORMAT target, DXGI_FORMAT depth, Test test, bool blend) {
            D3D12_GRAPHICS_PIPELINE_STATE_DESC d = {};
            d.pRootSignature = signature_.Get();
            d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
            if (ps) d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
            for (auto& t : d.BlendState.RenderTarget) {
                t = {FALSE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD,
                     D3D12_BLEND_ONE, D3D12_BLEND_ZERO, D3D12_BLEND_OP_ADD, D3D12_LOGIC_OP_NOOP,
                     D3D12_COLOR_WRITE_ENABLE_ALL};
                if (blend) {
                    t.BlendEnable = TRUE;
                    t.SrcBlend = D3D12_BLEND_SRC_ALPHA;
                    t.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
                }
            }
            d.SampleMask = UINT_MAX;
            d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            d.RasterizerState.DepthClipEnable = TRUE;
            d.DepthStencilState.DepthEnable = test != Test::Off;
            d.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
            d.DepthStencilState.DepthFunc = test == Test::Always ? D3D12_COMPARISON_FUNC_ALWAYS
                                            : reversed() ? D3D12_COMPARISON_FUNC_GREATER_EQUAL
                                                         : D3D12_COMPARISON_FUNC_LESS_EQUAL;
            d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            d.NumRenderTargets = target == DXGI_FORMAT_UNKNOWN ? 0 : 1;
            d.RTVFormats[0] = target;
            d.DSVFormat = depth;
            d.SampleDesc.Count = 1;
            ComPtr<ID3D12PipelineState> p;
            must(device_->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&p)), "a pipeline");
            return p;
        };
        const auto scene_vs = code("VS", "vs_5_0"), full_vs = code("FullVS", "vs_5_0");
        const auto scene_ps = code("PS", "ps_5_0"), hud_ps = code("HudPS", "ps_5_0");
        shadow_pso_ = make(scene_vs, nullptr, DXGI_FORMAT_UNKNOWN, DXGI_FORMAT_D32_FLOAT,
                           Test::Scene, false);
        scene_pso_ = make(scene_vs, scene_ps, kShown, scene_format, Test::Scene, false);
        over_pso_ = make(scene_vs, scene_ps, kShown, scene_format, Test::Off, false);
        square_pso_ = make(full_vs, code("SquarePS", "ps_5_0"), kShown, scene_format,
                           Test::Always, false);
        finish_pso_ = make(full_vs, code("FinishPS", "ps_5_0"), kShown, DXGI_FORMAT_UNKNOWN,
                           Test::Off, false);
        hud_pso_ = make(full_vs, hud_ps, kShown, DXGI_FORMAT_UNKNOWN, Test::Off, true);
        layer_pso_ = make(full_vs, hud_ps, kLayer, DXGI_FORMAT_UNKNOWN, Test::Off, true);
        half_pso_ = make(full_vs, code("HalfPS", "ps_5_0"), kLayer, DXGI_FORMAT_UNKNOWN,
                         Test::Off, false);
        lay_pso_ = make(full_vs, code("LayPS", "ps_5_0"), kShown, DXGI_FORMAT_UNKNOWN,
                        Test::Off, false);

        const auto idle = code("IdleCS", "cs_5_0");
        D3D12_COMPUTE_PIPELINE_STATE_DESC c = {};
        c.pRootSignature = signature_.Get();
        c.CS = {idle->GetBufferPointer(), idle->GetBufferSize()};
        must(device_->CreateComputePipelineState(&c, IID_PPV_ARGS(&idle_pso_)), "a pipeline");
        D3D12_INDIRECT_ARGUMENT_DESC argument = {};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        const D3D12_COMMAND_SIGNATURE_DESC signature = {sizeof(D3D12_DISPATCH_ARGUMENTS), 1,
                                                        &argument, 0};
        must(device_->CreateCommandSignature(&signature, nullptr, IID_PPV_ARGS(&dispatch_)),
             "a command signature");
        const D3D12_HEAP_PROPERTIES up = {D3D12_HEAP_TYPE_UPLOAD, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                          D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC b = {};
        b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width = 256;
        b.Height = b.DepthOrArraySize = b.MipLevels = 1;
        b.SampleDesc.Count = 1;
        b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        must(device_->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &b,
                                              D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                              IID_PPV_ARGS(&arguments_)), "arguments");
        uint32_t* three = nullptr;
        must(arguments_->Map(0, nullptr, reinterpret_cast<void**>(&three)), "Map");
        three[0] = three[1] = three[2] = 1;
        arguments_->Unmap(0, nullptr);
    }

    void resize(UINT width, UINT height, bool chain) {
        width_ = width;
        height_ = height;
        if (chain) {
            // As a game does: its own work is done, then the buffers are let go.
            wait_for(value_);
            for (auto& b : backs_) b.Reset();
            must(chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0),
                 "ResizeBuffers");
        }
        for (UINT i = 0; i < 3; ++i) {
            must(chain_->GetBuffer(i, IID_PPV_ARGS(&backs_[i])), "GetBuffer");
            device_->CreateRenderTargetView(backs_[i].Get(), nullptr, at(targets_, i));
        }
        picture_ = texture(width, height, kShown, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        device_->CreateRenderTargetView(picture_.Get(), nullptr, at(targets_, 3));
        device_->CreateShaderResourceView(picture_.Get(), nullptr, at(reads_, 0));
        const DXGI_FORMAT format =
            reversed() ? DXGI_FORMAT_R32G8X24_TYPELESS : DXGI_FORMAT_R24G8_TYPELESS;
        scene_ = texture(width, height, format, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                         between(), far_value());
        D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
        view.Format = depth_view_format(format);
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device_->CreateDepthStencilView(scene_.Get(), &view, at(depths_, 1));
        stencil_ = between();
        other_ = texture(width, height, DXGI_FORMAT_D32_FLOAT,
                         D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, kWrite, far_value());
        device_->CreateDepthStencilView(other_.Get(), nullptr, at(depths_, 2));
        view.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH | D3D12_DSV_FLAG_READ_ONLY_STENCIL;
        device_->CreateDepthStencilView(scene_.Get(), &view, at(depths_, 3));

        // The interface's layer, and a smaller copy of it.
        D3D12_RESOURCE_DESC d = {};
        d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        d.Width = width;
        d.Height = height;
        d.DepthOrArraySize = 1;
        d.MipLevels = 2;
        d.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
        d.SampleDesc.Count = 1;
        d.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        const D3D12_HEAP_PROPERTIES p = {D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                         D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_CLEAR_VALUE empty = {};
        empty.Format = kLayer;
        must(device_->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &d, kLayerRead, &empty,
                                              IID_PPV_ARGS(&layer_)), "the layer");
        for (UINT mip = 0; mip < 2; ++mip) {
            D3D12_RENDER_TARGET_VIEW_DESC target = {};
            target.Format = kLayer;
            target.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            target.Texture2D.MipSlice = mip;
            device_->CreateRenderTargetView(layer_.Get(), &target, at(targets_, 4 + mip));
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC read = {};
        read.Format = kLayer;
        read.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        read.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        read.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(layer_.Get(), &read, at(reads_, 1));
    }

    // Where the scene's depth is left from one picture to the next.
    D3D12_RESOURCE_STATES between() const {
        return trick_ == "stays" ? kWrite
                                 : D3D12_RESOURCE_STATE_DEPTH_READ |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }

    bool like_cyberpunk() const { return trick_ == "cyber" || trick_ == "film"; }

    // The depth and its stencil are not always in the same state.
    bool apart() const { return trick_ == "planes" || trick_ == "stencil"; }
    static constexpr auto kStencilRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    static constexpr auto kLayerRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;

    static void barrier(ID3D12GraphicsCommandList4* list, ID3D12Resource* r,
                        D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to,
                        UINT plane = kAll) {
        if (from == to) return;
        D3D12_RESOURCE_BARRIER b = {};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition = {r, plane, from, to};
        list->ResourceBarrier(1, &b);
    }

    void place(ID3D12GraphicsCommandList4* list, float w, float h, float z0 = 0, float z1 = 1) {
        const D3D12_VIEWPORT view = {0, 0, w, h, z0, z1};
        const D3D12_RECT all = {0, 0, LONG(w), LONG(h)};
        list->RSSetViewports(1, &view);
        list->RSSetScissorRects(1, &all);
    }

    void rows(ID3D12GraphicsCommandList4* list, UINT first, UINT count, float x, float scale) {
        for (UINT row = first; row < first + count; row += 10) {
            const float values[8] = {x, 0, reversed() ? 1.0f : 0.0f, 0,
                                     0.4f, scale, float(row), 0};
            list->SetGraphicsRoot32BitConstants(0, 8, values, 0);
            list->DrawInstanced(1200, (std::min)(10u, first + count - row), 0, 0);
        }
    }

    // The first list: the shadows, and the scene's surfaces made ready.
    void begin(ID3D12GraphicsCommandList4* list) {
        const auto depth = at(depths_, 0);
        list->OMSetRenderTargets(0, nullptr, FALSE, &depth);
        place(list, 1024, 1024);
        list->SetPipelineState(shadow_pso_.Get());
        for (int cascade = 0; cascade < 3; ++cascade) {
            list->ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_DEPTH, far_value(), 0, 0,
                                        nullptr);
            rows(list, 0, 100, 0.2f * cascade, 1);
        }
        if (apart()) {
            barrier(list, scene_.Get(), stencil_, kWrite, 1);
            barrier(list, scene_.Get(), between(), kWrite, 0);
            stencil_ = kStencilRead;
        } else {
            barrier(list, scene_.Get(), between(), kWrite);
        }
        barrier(list, picture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kTarget);
        const auto target = at(targets_, 3), scene = at(depths_, 1);
        const float black[4] = {0, 0, 0, 1};
        list->ClearRenderTargetView(target, black, 0, nullptr);
        const auto both = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;
        const LONG w = LONG(width_), h = LONG(height_);
        const D3D12_RECT all = {0, 0, w, h}, halves[2] = {{0, 0, w / 2, h}, {w / 2, 0, w, h}};
        if (trick_ == "rect") list->ClearDepthStencilView(scene, both, far_value(), 0, 1, &all);
        else if (trick_ == "halves")
            list->ClearDepthStencilView(scene, both, far_value(), 0, 2, halves);
        else if (trick_ != "passes" && trick_ != "dropped")
            list->ClearDepthStencilView(scene, both, far_value(), 0, 0, nullptr);
    }

    void half(ID3D12GraphicsCommandList4* list, UINT which, int index, bool menu) {
        const auto target = at(targets_, 3), depth = at(depths_, 1);
        // Read by the game's shaders while the depth is still being drawn.
        if (which && trick_ == "stencil") barrier(list, scene_.Get(), kWrite, kStencilRead, 1);
        const bool passes = trick_ == "passes" || trick_ == "dropped";
        if (passes) {
            D3D12_RENDER_PASS_RENDER_TARGET_DESC colour = {};
            colour.cpuDescriptor = target;
            colour.BeginningAccess.Type = D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE;
            colour.EndingAccess.Type = D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
            D3D12_RENDER_PASS_DEPTH_STENCIL_DESC d = {};
            d.cpuDescriptor = depth;
            d.DepthBeginningAccess.Type =
                which ? D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_PRESERVE
                      : D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR;
            d.DepthBeginningAccess.Clear.ClearValue.Format = DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
            d.DepthBeginningAccess.Clear.ClearValue.DepthStencil.Depth = far_value();
            d.StencilBeginningAccess = d.DepthBeginningAccess;
            d.DepthEndingAccess.Type = d.StencilEndingAccess.Type =
                which && trick_ == "dropped" ? D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD
                                             : D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_PRESERVE;
            list->BeginRenderPass(1, &colour, &d, D3D12_RENDER_PASS_FLAG_NONE);
        } else {
            list->OMSetRenderTargets(1, &target, FALSE, &depth);
        }
        place(list, float(width_), float(height_));
        if (menu) {
            list->SetPipelineState(scene_pso_.Get());
            if (!which) rows(list, 0, 1, 0, 1);     // 1200 vertices
            // A large interface, with the depth buffer bound for nothing.
            list->SetPipelineState(over_pso_.Get());
            rows(list, which * 50, 50, 0, 1);
        } else {
            list->SetPipelineState(scene_pso_.Get());
            rows(list, which * 50, 50, 0, 1);
        }
        if (which && trick_ == "weapon") {
            place(list, float(width_), float(height_), 0.88f, 1.0f);
            rows(list, 0, 8, 0, 0.3f);
        }
        if (which && !menu) square(list, index);
        if (passes) list->EndRenderPass();
        if (which && like_cyberpunk()) {
            // Drawn again with the depth only open to reading: what would be written is
            // not, and nothing changes.
            barrier(list, scene_.Get(), kWrite, between());
            const auto closed = at(depths_, 3);
            list->OMSetRenderTargets(1, &target, FALSE, &closed);
            place(list, float(width_), float(height_));
            list->SetPipelineState(scene_pso_.Get());
            rows(list, 60, 10, 0, 1);
            barrier(list, scene_.Get(), between(), kWrite);
        }
        if (which && trick_ == "indirect") {
            // Computations the card counts itself, with another depth still bound.
            const auto other = at(depths_, 2);
            list->OMSetRenderTargets(0, nullptr, FALSE, &other);
            list->SetComputeRootSignature(signature_.Get());
            list->SetPipelineState(idle_pso_.Get());
            for (int i = 0; i < 8; ++i)
                list->ExecuteIndirect(dispatch_.Get(), 1, arguments_.Get(), 0, nullptr, 0);
        }
    }

    // The picture's number: colour 20 + n of 255, depth 0.1 + 0.003 n, n from 0 to 199.
    void square(ID3D12GraphicsCommandList4* list, int index) {
        const int n = index % 200;
        const float z = 0.1f + 0.003f * n;
        place(list, 16, 16, z, z);
        list->SetPipelineState(square_pso_.Get());
        const float values[8] = {0, 0, 0, 0, 0, 0, 0, float(20 + n) / 255.0f};
        list->SetGraphicsRoot32BitConstants(0, 8, values, 0);
        list->DrawInstanced(3, 1, 0, 0);
    }

    // The interface drawn apart, then its smaller copy from it.
    void draw_layer(ID3D12GraphicsCommandList4* list, bool truth) {
        const auto whole = at(targets_, 4), small_one = at(targets_, 5);
        const float nothing[4] = {};
        ID3D12DescriptorHeap* const heaps[] = {reads_.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootDescriptorTable(1, reads_->GetGPUDescriptorHandleForHeapStart());
        barrier(list, layer_.Get(), kLayerRead, kTarget);
        list->OMSetRenderTargets(1, &whole, FALSE, nullptr);
        list->ClearRenderTargetView(whole, nothing, 0, nullptr);
        place(list, float(width_), float(height_));
        list->SetPipelineState(layer_pso_.Get());
        const float values[8] = {0, 0, 0, 0, 0, trick_ == "film" ? 1.0f : 0.0f, 0, 0};
        list->SetGraphicsRoot32BitConstants(0, 8, values, 0);
        list->DrawInstanced(3, 1, 0, 0);
        barrier(list, layer_.Get(), kTarget, kLayerRead, 0);
        list->OMSetRenderTargets(1, &small_one, FALSE, nullptr);
        place(list, float(width_ / 2), float(height_ / 2));
        list->SetPipelineState(half_pso_.Get());
        list->DrawInstanced(3, 1, 0, 0);
        barrier(list, layer_.Get(), kTarget, kLayerRead, 1);
        if (truth) copy_out(list, layer_.Get(), kLayerRead, layer_truth_, 0);
    }

    // The last list: the finished picture, its interface, and the truth once.
    void finish(ID3D12GraphicsCommandList4* list, UINT shown, int index) {
        ID3D12Resource* const back = backs_[shown].Get();
        const bool truth = index == kTruth;
        if (truth) copy_out(list, scene_.Get(), kWrite, depth_truth_, apart() ? 0 : kAll);
        if (trick_ == "cleared")
            list->ClearDepthStencilView(at(depths_, 1), D3D12_CLEAR_FLAG_DEPTH, far_value(), 0, 0,
                                        nullptr);
        if (apart()) {
            if (trick_ == "planes") barrier(list, scene_.Get(), kWrite, kStencilRead, 1);
            barrier(list, scene_.Get(), kWrite, between(), 0);
        } else {
            barrier(list, scene_.Get(), kWrite, between());
        }
        barrier(list, picture_.Get(), kTarget, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const bool apart_from_it = like_cyberpunk();
        if (apart_from_it) draw_layer(list, truth);
        barrier(list, back, D3D12_RESOURCE_STATE_PRESENT, kTarget);
        const auto target = at(targets_, shown);
        list->OMSetRenderTargets(1, &target, FALSE, nullptr);
        place(list, float(width_), float(height_));
        ID3D12DescriptorHeap* const heaps[] = {reads_.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootDescriptorTable(1, reads_->GetGPUDescriptorHandleForHeapStart());
        list->SetPipelineState(apart_from_it ? lay_pso_.Get() : finish_pso_.Get());
        list->DrawInstanced(3, 1, 0, 0);
        if (!apart_from_it) {
            list->SetPipelineState(hud_pso_.Get());
            list->DrawInstanced(3, 1, 0, 0);
        }
        if (truth) copy_out(list, back, kTarget, color_truth_);
        barrier(list, back, kTarget, D3D12_RESOURCE_STATE_PRESENT);
    }

    struct ReadBack {
        ComPtr<ID3D12Resource> buffer;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT place = {};
    };
    void copy_out(ID3D12GraphicsCommandList4* list, ID3D12Resource* from,
                  D3D12_RESOURCE_STATES state, ReadBack& to, UINT plane = kAll) {
        const D3D12_RESOURCE_DESC d = from->GetDesc();
        UINT64 total = 0;
        device_->GetCopyableFootprints(&d, 0, 1, 0, &to.place, nullptr, nullptr, &total);
        D3D12_RESOURCE_DESC b = {};
        b.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        b.Width = total;
        b.Height = b.DepthOrArraySize = b.MipLevels = 1;
        b.SampleDesc.Count = 1;
        b.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        const D3D12_HEAP_PROPERTIES p = {D3D12_HEAP_TYPE_READBACK,
                                         D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                         D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        must(device_->CreateCommittedResource(&p, D3D12_HEAP_FLAG_NONE, &b,
                                              D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                              IID_PPV_ARGS(&to.buffer)), "a read-back");
        barrier(list, from, state, kSource, plane);
        D3D12_TEXTURE_COPY_LOCATION src = {}, dst = {};
        src.pResource = from;
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.pResource = to.buffer.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = to.place;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        barrier(list, from, kSource, state, plane);
    }

    void keep_truth() {
        wait_for(value_);
        truth_.width = truth_.depth_width = width_;
        truth_.height = truth_.depth_height = height_;
        truth_.color_space = ColorSpace::Pq;        // its ten bits as they are
        const auto read = [&](const ReadBack& from, void* to) {
            uint8_t* p = nullptr;
            must(from.buffer->Map(0, nullptr, reinterpret_cast<void**>(&p)), "Map");
            for (UINT y = 0; y < height_; ++y)
                std::memcpy(static_cast<uint8_t*>(to) + size_t(y) * width_ * 4,
                            p + size_t(y) * from.place.Footprint.RowPitch, size_t(width_) * 4);
            from.buffer->Unmap(0, nullptr);
        };
        truth_.rgba.resize(size_t(width_) * height_ * 4);
        truth_.depth.resize(size_t(width_) * height_);
        read(color_truth_, truth_.rgba.data());
        if (layer_truth_.buffer) {
            truth_.layer.resize(truth_.rgba.size());
            read(layer_truth_, truth_.layer.data());
        }
        read(depth_truth_, truth_.depth.data());
        if (!reversed())
            for (float& z : truth_.depth) {
                uint32_t v;
                std::memcpy(&v, &z, 4);
                z = float(double(v & 0xFFFFFF) / 0xFFFFFF);
            }
    }

    // What Direct3D itself finds wrong.
    void complain() {
        ComPtr<ID3D12InfoQueue> queue;
        must(device_.As(&queue), "Direct3D's list of complaints");
        int errors = 0;
        for (UINT64 i = 0; i < queue->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            queue->GetMessage(i, nullptr, &size);
            std::vector<char> room(size);
            auto* message = reinterpret_cast<D3D12_MESSAGE*>(room.data());
            if (FAILED(queue->GetMessage(i, message, &size))) continue;
            if (message->Severity > D3D12_MESSAGE_SEVERITY_WARNING) continue;
            if (++errors <= 10) std::printf("Direct3D 12: %s\n", message->pDescription);
        }
        if (errors) throw Failure{"Direct3D 12 complains"};
    }

    std::string trick_;
    bool debug_ = false;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE wake_ = nullptr;
    UINT64 value_ = 0, count_ = 0;
    ComPtr<IDXGISwapChain3> chain_;
    Pending pictures_[kPictures];
    ComPtr<ID3D12GraphicsCommandList4> lists_[kLists];
    ComPtr<ID3D12DescriptorHeap> targets_, depths_, reads_;
    ComPtr<ID3D12RootSignature> signature_;
    ComPtr<ID3D12PipelineState> shadow_pso_, scene_pso_, over_pso_, square_pso_, finish_pso_,
        hud_pso_, idle_pso_, layer_pso_, half_pso_, lay_pso_;
    ComPtr<ID3D12CommandSignature> dispatch_;
    ComPtr<ID3D12Resource> backs_[3], picture_, scene_, shadow_, other_, arguments_,
        layer_;
    D3D12_RESOURCE_STATES stencil_ = D3D12_RESOURCE_STATE_COMMON;
    UINT width_ = 0, height_ = 0;
    ReadBack color_truth_, depth_truth_, layer_truth_;
    FrameData truth_;
};

}  // namespace

int main(int argc, char** argv) {
    Args args(argc, argv);
    const bool debug = args.flag("--debug");
    const int frames = int(args.number("--frames", 0));
    const auto rest = args.rest();
    if (rest.size() != 2) {
        std::fprintf(stderr, "sj3d_fakegame12 <trick> <truth.sj3d> [--debug] [--frames N]\n");
        return 2;
    }
    WNDCLASSW cls = {};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"FakeGame12";
    RegisterClassW(&cls);
    const auto new_window = [&] {
        return CreateWindowExW(0, cls.lpszClassName, L"A game", WS_OVERLAPPEDWINDOW, 0, 0, 640,
                               360, nullptr, nullptr, cls.hInstance, nullptr);
    };
    try {
        Game game(new_window(), rest[0], debug);
        for (int i = 0; frames <= 0 || i < frames; ++i) {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            if (rest[0] == "reborn" && i == 20) {
                if (game.close()) throw Failure{"the device is still held after the game let it go"};
                game = Game(new_window(), rest[0], debug);
            }
            game.frame(i);
            if (i == Game::kTruth) game.save_truth(rest[1]);
            Sleep(5);
        }
        if (const unsigned long left = game.close()) {
            std::printf("game: %lu references to the device are left\n", left);
            return 1;
        }
        std::printf("game: closed well\n");
        return 0;
    } catch (const Failure& f) {
        std::printf("game: %s\n", f.text.c_str());
        return 1;
    }
}
