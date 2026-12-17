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
    float4 camera;        // x, 0, 1 = reversed depth, darkness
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
    return float4((0.5 + 0.5 * sin(i.world * float3(5, 9, 3) + look.x + float3(0, 2, 4))) * (1 - camera.w), 1);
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
float4 FinishPS(Out i) : SV_Target { return picture[int2(i.pos.xy - float2(look.x, 0))]; }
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
    bool late_command() const {
        return trick_=="indirect_queue" || trick_=="empty_queue" || trick_=="zero_count_queue";
    }
    bool other_read_=false;
    bool early() const { return trick_=="early_queue" || trick_=="early_partial_queue"; }
    bool competing() const { return early() || trick_=="multi_queue" || trick_=="multi_stamp_queue" || trick_=="missing_stamp_queue"; }
    // Valor Mortis: the scene's depth comes from a pool. Two textures take
    // turns, a third of the same shape has a small job, one picture in three
    // has no complete copy, and empty presents come in between.
    bool pool() const { return trick_.rfind("pool",0)==0; }
    bool in_the_dark() const { return trick_=="dark_queue" || trick_=="lost_queue"; }
    bool stamped() const { return early() || trick_=="multi_stamp_queue" || trick_=="missing_stamp_queue" || trick_=="stamp_queue" || trick_=="gap_queue" || in_the_dark() ||
                                trick_=="lifecycle_queue" || late_command() || pool(); }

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
        if (competing() || trick_=="other_queue" || trick_=="mixed_queue" || trick_=="worker_queue" ||
            trick_=="alias_queue" || trick_=="partial_queue" || stamped())
            must(device_->CreateCommandQueue(&queue,IID_PPV_ARGS(&render_)),"scene queue");
        must(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "a fence");
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = trick_ == "hdr_startup" ? 480 : 640;
        desc.Height = trick_ == "hdr_startup" ? 270 : 360;
        desc.Format = kShown;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 3;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (trick_ == "hdr_startup") {
            desc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT |
                         DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
            BOOL tearing = FALSE;
            if (SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,
                                                       &tearing, sizeof(tearing))) && tearing)
                desc.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        }
        ComPtr<IDXGISwapChain1> chain;
        must(factory->CreateSwapChainForHwnd(queue_.Get(), window, &desc, nullptr, nullptr,
                                             &chain), "the swap chain");
        must(chain.As(&chain_), "IDXGISwapChain3");
        if (trick_ == "hdr" || trick_=="pool_hdr")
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
        targets_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 7, false);
        depths_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 4, false);
        reads_ = heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
        make_pipelines();
        if (trick_=="bundle") {
            // Reuse two immutable bundles while the direct parents are
            // re-recorded every frame. End with a non-writing PSO, then issue
            // another parent draw without rebinding the graphics pipeline.
            for (UINT i=0;i<2;++i) {
                must(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_BUNDLE,
                    IID_PPV_ARGS(&bundle_allocators_[i])),"bundle allocator");
                must(device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_BUNDLE,
                    bundle_allocators_[i].Get(),nullptr,IID_PPV_ARGS(&bundles_[i])),"bundle");
                auto* b=bundles_[i].Get();
                b->SetGraphicsRootSignature(signature_.Get());
                b->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                b->SetPipelineState(scene_pso_.Get());
                rows(b,i*50,50,0,1);
                b->SetPipelineState(over_pso_.Get());
                rows(b,i*50,10,0,1);
                must(b->Close(),"close bundle");
            }
        }
        shadow_ = texture(1024, 1024, DXGI_FORMAT_D32_FLOAT,
                          D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, kWrite, far_value());
        device_->CreateDepthStencilView(shadow_.Get(), nullptr, at(depths_, 0));
        resize(desc.Width, desc.Height, false);
    }

    void frame(int index) {
        if (trick_ == "resize" && index == 30) resize(512, 288, true);
        // Requiem's startup sequence at quarter resolution, in a hidden window.
        // The last reset keeps the dimensions and follows a live SDR -> PQ switch.
        if (trick_ == "hdr_startup") {
            if (index == 0) {
                resize(480, 270, true);
                resize(640, 360, true);
            }
            if (index == 25) {
                wait_for(value_);
                must(chain_->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020),
                     "SetColorSpace1 at startup");
                resize(640, 360, true);
            }
        }
        if (pool()) {
            std::swap(scene_,spare_);
            view_scene();
        }
        Pending& now = pictures_[count_ % kPictures];
        wait_for(now.fence);
        const UINT shown = chain_->GetCurrentBackBufferIndex();
        const bool menu = trick_ == "menu" || (trick_ == "hdr_startup" && index < 38);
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
            // Deliberately close the last writer before the list that clears
            // the scene. The execute order below is the only one that counts.
            const UINT pos=separate_lists() || trick_=="planes" ? kLists-1-i : i;
            must(lists_[pos]->Close(), "Close");
            submitted[i] = lists_[i].Get();
        }
        // The last drawing list closes before the depth transitions. Keep
        // the transitions on the rendering queue, as in the two reports.
        if (late_command()) {
            if (!post_)
                must(device_->CreateCommandList(0,D3D12_COMMAND_LIST_TYPE_DIRECT,
                    now.allocators[2].Get(),nullptr,IID_PPV_ARGS(&post_)),"post list");
            else must(post_->Reset(now.allocators[2].Get(),nullptr),"post reset");
            barrier(post_.Get(),scene_.Get(),kWrite,between());
            D3D12_RESOURCE_BARRIER reuse{};
            reuse.Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
            post_->ResourceBarrier(1,&reuse);
            if (index==kTruth) copy_out(post_.Get(),scene_.Get(),between(),depth_truth_);
            must(post_->Close(),"post close");
        }
        const auto submit = [&] {
            if (render_) {
                if (trick_=="mixed_queue") {
                    queue_->ExecuteCommandLists(2,submitted);
                    must(queue_->Signal(fence_.Get(),++value_),"first half ready");
                    must(render_->Wait(fence_.Get(),value_),"second half ready");
                    render_->ExecuteCommandLists(1,submitted+2);
                } else if ((trick_=="gap_queue" && index>=90 && index%31==0) ||
                           (trick_=="lifecycle_queue" && index>=100 && index<145)) {
                    // Move the writer to another thread for one picture or
                    // a sustained outage. Keep the same depth allocation.
                    render_->ExecuteCommandLists(2,submitted);
                    std::thread([&]{render_->ExecuteCommandLists(1,submitted+2);}).join();
                } else if (stamped()) {
                    std::thread([&]{
                        render_->ExecuteCommandLists(3,submitted);
                        if (post_) {
                            ID3D12CommandList* post_list=post_.Get();
                            render_->ExecuteCommandLists(1,&post_list);
                        }
                    }).join();
                } else render_->ExecuteCommandLists(3,submitted);
                must(render_->Signal(fence_.Get(),++value_),"scene done");
                must(queue_->Wait(fence_.Get(),value_),"colour ready");
                queue_->ExecuteCommandLists(1,submitted+3);
            } else if (separate_lists() && (index&1)) {
                for (auto& command:submitted) queue_->ExecuteCommandLists(1,&command);
            } else {
                queue_->ExecuteCommandLists(3, submitted);
                queue_->ExecuteCommandLists(1, submitted + 3);
            }
        };
        // Some games have a thread that only submits.
        if (trick_ == "worker" || trick_=="worker_queue" || separate_lists()) std::thread(submit).join();
        else submit();
        must(chain_->Present(0, 0), "Present");
        if (trick_ == "generated" || pool()) must(chain_->Present(0, 0), "Present");    // made of nothing
        queue_->Signal(fence_.Get(), ++value_);
        if (render_) must(render_->Wait(fence_.Get(),value_),"presentation done");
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
        if (trick_=="two_mips" && format==DXGI_FORMAT_R32G8X24_TYPELESS) d.MipLevels=2;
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
        enum class Test { Off, Scene, Always, Read };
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
            d.DepthStencilState.DepthWriteMask = test==Test::Read ? D3D12_DEPTH_WRITE_MASK_ZERO :
                                                                  D3D12_DEPTH_WRITE_MASK_ALL;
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
        if (early() || pool()) competing_pso_=make(scene_vs,nullptr,DXGI_FORMAT_UNKNOWN,scene_format,Test::Scene,false);
        scene_pso_ = make(scene_vs, scene_ps, kShown, scene_format, Test::Scene, false);
        if (stamped())
            read_pso_=make(full_vs,nullptr,DXGI_FORMAT_UNKNOWN,scene_format,Test::Read,false);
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
        if (late_command()) {
            argument.Type=D3D12_INDIRECT_ARGUMENT_TYPE_DRAW;
            const D3D12_COMMAND_SIGNATURE_DESC draw={sizeof(D3D12_DRAW_ARGUMENTS),1,&argument,0};
            must(device_->CreateCommandSignature(&draw,nullptr,IID_PPV_ARGS(&indirect_draw_)),
                 "indirect graphics signature");
        }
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
        three[4]=3; three[5]=1; three[6]=three[7]=three[8]=0;
        arguments_->Unmap(0, nullptr);
    }

    void resize(UINT width, UINT height, bool chain) {
        width_ = width;
        height_ = height;
        if (chain) {
            // As a game does: its own work is done, then the buffers are let go.
            wait_for(value_);
            for (auto& b : backs_) b.Reset();
            DXGI_SWAP_CHAIN_DESC1 desc = {}; // keep existing count and format by default
            if (trick_ == "hdr_startup") must(chain_->GetDesc1(&desc), "GetDesc1");
            must(chain_->ResizeBuffers(desc.BufferCount, width, height, desc.Format, desc.Flags),
                 "ResizeBuffers");
        }
        for (UINT i = 0; i < 3; ++i) {
            must(chain_->GetBuffer(i, IID_PPV_ARGS(&backs_[i])), "GetBuffer");
            device_->CreateRenderTargetView(backs_[i].Get(), nullptr, at(targets_, i));
        }
        picture_ = texture(width, height, kShown, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                           D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        device_->CreateRenderTargetView(picture_.Get(), nullptr, at(targets_, 3));
        if (competing() || trick_=="other_queue" || trick_=="alias_queue" || trick_=="partial_queue" ||
            stamped()) {
            composed_=texture(width,height,kShown,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,kTarget);
            device_->CreateRenderTargetView(composed_.Get(),nullptr,at(targets_,6));
        }
        device_->CreateShaderResourceView(picture_.Get(), nullptr, at(reads_, 0));
        const DXGI_FORMAT format =
            reversed() ? DXGI_FORMAT_R32G8X24_TYPELESS : DXGI_FORMAT_R24G8_TYPELESS;
        scene_ = texture(width, height, format, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                         between(), far_value());
        if (pool()) spare_ = texture(width, height, format, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL,
                                     between(), far_value());
        view_scene();
        D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
        view.Format = depth_view_format(format);
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        const bool same_format = early() || pool();
        stencil_ = between();
        other_read_=false;
        other_ = texture(width, height, same_format?format:DXGI_FORMAT_D32_FLOAT,
                         D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, kWrite, far_value());
        device_->CreateDepthStencilView(other_.Get(), same_format?&view:nullptr, at(depths_, 2));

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

    void view_scene() {
        D3D12_DEPTH_STENCIL_VIEW_DESC view = {};
        view.Format = depth_view_format(scene_->GetDesc().Format);
        view.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device_->CreateDepthStencilView(scene_.Get(), &view, at(depths_, 1));
        view.Flags = D3D12_DSV_FLAG_READ_ONLY_DEPTH | D3D12_DSV_FLAG_READ_ONLY_STENCIL;
        if (trick_=="readonly") view.Flags=D3D12_DSV_FLAG_READ_ONLY_DEPTH;
        device_->CreateDepthStencilView(scene_.Get(), &view, at(depths_, 3));
    }

    // Where the scene's depth is left from one picture to the next.
    bool queue_case() const {
        return trick_=="one_queue" || render_ || trick_=="two_mips";
    }
    D3D12_RESOURCE_STATES between() const {
        if (queue_case()) return kLayerRead;
        return trick_ == "stays" ? kWrite
                                 : D3D12_RESOURCE_STATE_DEPTH_READ |
                                       D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                       D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }

    bool like_cyberpunk() const { return trick_ == "cyber" || trick_ == "film"; }
    bool late_pass() const { return trick_=="latewrite" || trick_=="readonly"; }
    bool separate_lists() const { return trick_=="indoor" || trick_=="orphan"; }

    // The depth and its stencil are not always in the same state.
    bool apart() const { return trick_ == "planes" || trick_ == "stencil" || trick_=="checkpoint"; }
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

    void rows(ID3D12GraphicsCommandList4* list, UINT first, UINT count, float x, float scale, float dark = 0) {
        for (UINT row = first; row < first + count; row += 10) {
            const float values[8] = {x, 0, reversed() ? 1.0f : 0.0f, dark,
                                     0.4f, scale, float(row), 0};
            list->SetGraphicsRoot32BitConstants(0, 8, values, 0);
            list->DrawInstanced(1200, (std::min)(10u, first + count - row), 0, 0);
        }
    }

    // The first list: the shadows, and the scene's surfaces made ready.
    void begin(ID3D12GraphicsCommandList4* list) {
        if (competing() && other_read_) {
            if (trick_=="early_partial_queue") barrier(list,other_.Get(),kLayerRead,kWrite,1);
            else barrier(list,other_.Get(),kLayerRead,kWrite);
        }
        other_read_=true;
        if (trick_=="multi_stamp_queue")
            list->ClearDepthStencilView(at(depths_,2),D3D12_CLEAR_FLAG_DEPTH,far_value(),0,0,nullptr);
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
        } else if (late_pass() || separate_lists()) {
            barrier(list,scene_.Get(),between(),kWrite,0);
            barrier(list,scene_.Get(),between(),kWrite,1);
        } else {
            barrier(list, scene_.Get(), between(), kWrite);
        }
        barrier(list, picture_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, kTarget);
        const auto target = at(targets_, 3), scene = at(depths_, 1);
        const float black[4] = {0, 0, 0, 1};
        list->ClearRenderTargetView(target, black, 0, nullptr);
        if (separate_lists()) return;
        const auto both = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;
        const LONG w = LONG(width_), h = LONG(height_);
        const D3D12_RECT all = {0, 0, w, h}, halves[2] = {{0, 0, w / 2, h}, {w / 2, 0, w, h}};
        if (trick_ == "rect") list->ClearDepthStencilView(scene, both, far_value(), 0, 1, &all);
        else if (trick_ == "halves")
            list->ClearDepthStencilView(scene, both, far_value(), 0, 2, halves);
        else if (trick_ != "passes" && trick_ != "dropped" && trick_!="checkpoint")
            list->ClearDepthStencilView(scene, both, far_value(), 0, 0, nullptr);
    }

    void half(ID3D12GraphicsCommandList4* list, UINT which, int index, bool menu) {
        const auto target = at(targets_, 3), depth = at(depths_, 1);
        // Indoor report, passes 53 and 59: full clear and all geometry live
        // on separate lists. A partial overwrite breaks continuity.
        if (separate_lists()) {
            if (!which) {
                list->ClearDepthStencilView(depth,D3D12_CLEAR_FLAG_DEPTH,far_value(),0,0,nullptr);
                if (trick_=="orphan") {
                    const D3D12_RECT rect={0,0,16,16};
                    list->ClearDepthStencilView(depth,D3D12_CLEAR_FLAG_DEPTH,far_value(),0,1,&rect);
                }
                return;
            }
            list->OMSetRenderTargets(1,&target,FALSE,&depth);
            place(list,float(width_),float(height_));
            list->SetPipelineState(scene_pso_.Get());
            rows(list,0,100,0,1);
            square(list,index);
            return;
        }
        if (trick_=="checkpoint") {
            if (which) return;
            list->OMSetRenderTargets(1,&target,FALSE,&depth);
            list->ClearDepthStencilView(depth,D3D12_CLEAR_FLAG_DEPTH,far_value(),0,0,nullptr);
            place(list,float(width_),float(height_));
            list->SetPipelineState(scene_pso_.Get());
            rows(list,0,100,0,1);
            square(list,index);
            return;
        }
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
        if (trick_=="bundle") {
            list->SetPipelineState(scene_pso_.Get());
            list->ExecuteBundle(bundles_[which].Get());
            rows(list,which*50,10,0,1);
        } else if (menu) {
            list->SetPipelineState(scene_pso_.Get());
            if (!which) rows(list, 0, 1, 0, 1);     // 1200 vertices
            // A large interface, with the depth buffer bound for nothing.
            list->SetPipelineState(over_pso_.Get());
            rows(list, which * 50, 50, 0, 1);
        } else {
            list->SetPipelineState(scene_pso_.Get());
            if (trick_=="alias_queue" || stamped()) {
                // Concentrate the scene in the early list. Only a tiny late
                // writer puts the matching frame marker into both textures.
                // The walk into a dark room: nothing left to measure in the colours.
                const bool walk=in_the_dark();
                const float dark=walk ? .985f*std::clamp((index-150)/30.f,0.f,1.f) : 0.f;
                if (!which) rows(list,0,100,walk?.003f*index:0.f,1,dark);
            } else rows(list, which * 50, 50, 0, 1);
        }
        if (which && trick_ == "weapon") {
            place(list, float(width_), float(height_), 0.88f, 1.0f);
            rows(list, 0, 8, 0, 0.3f);
        }
        if (late_command()) {
            // Only the GPU knows the size of the final draw. Contrast this
            // with a direct draw of zero instances and an empty GPU count.
            if (!which && trick_!="indirect_queue") square(list,index);
            if (which) square(list,index,true);
            return;
        }
        const bool missed_copy=which && ((trick_=="multi_stamp_queue" && index>=90 && index%11==0) ||
                                         (pool() && index%3==0));
        if (which && !menu && !missed_copy) square(list, index);
        if (which && competing()) {
            // Hellraiser: two full-resolution depth surfaces on the render
            // queue. The more expensive, later one has the wrong geometry.
            const auto other=at(depths_,2);
            list->OMSetRenderTargets(0,nullptr,FALSE,&other);
            place(list,float(width_),float(height_));
            if (trick_!="multi_stamp_queue")
                list->ClearDepthStencilView(other,D3D12_CLEAR_FLAG_DEPTH,far_value(),0,0,nullptr);
            list->SetPipelineState(early()?competing_pso_.Get():shadow_pso_.Get());
            for (int i=0;i<3;++i) rows(list,0,100,6.f,.25f);
            if (early()) {
                // Hellraiser 12:28:35. Full clear and geometry on one list,
                // immediately followed by separate depth/stencil barriers.
                if (trick_=="early_queue") barrier(list,other_.Get(),kWrite,kLayerRead,0);
                barrier(list,other_.Get(),kWrite,kLayerRead,1);
                list->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
            } else {
                list->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
                barrier(list,other_.Get(),kWrite,kLayerRead);
            }
        }
        if (which && pool()) {
            // Four draws over what the last picture left there.
            const auto other=at(depths_,2);
            list->OMSetRenderTargets(0,nullptr,FALSE,&other);
            place(list,float(width_),float(height_));
            list->SetPipelineState(competing_pso_.Get());
            rows(list,0,40,6.f,.25f);
        }
        if (which && stamped()) {
            // StarRupture 00:12:28, list 60. One triangle writes, the next
            // only tests the same DSV. A barrier immediately ends the pass.
            // Lose a single scene copy while the weaker, independently
            // validated full-size surface is still available.
            if (missed_copy) {
                // Invalidate the snapshot taken at the earlier DSV switch.
                list->OMSetRenderTargets(1,&target,FALSE,&depth);
                square(list,index);
            } else if ((trick_!="gap_queue" || index<90 || index%11) &&
                       // Hellraiser 13:38:53: two originals in a row without any depth.
                       (trick_!="lost_queue" || index<240 || index%60>1)) {
                list->OMSetRenderTargets(0,nullptr,FALSE,&depth);
                list->SetPipelineState(read_pso_.Get());
                list->DrawInstanced(3,1,0,0);
            }
            const auto read=kLayerRead | D3D12_RESOURCE_STATE_DEPTH_READ |
                            D3D12_RESOURCE_STATE_COPY_SOURCE;
            barrier(list,scene_.Get(),kWrite,read);
            D3D12_RESOURCE_BARRIER reuse{};
            reuse.Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
            list->ResourceBarrier(1,&reuse);
            barrier(list,scene_.Get(),read,between());
            if (index==kTruth) copy_out(list,scene_.Get(),between(),depth_truth_);
            return;
        }
        // Only colour crosses to the presentation list. The depth ends in
        // shader read state on the original queue, including the truth frame.
        if (which && queue_case()) {
            if (trick_=="alias_queue" || trick_=="partial_queue") {
                // Rebind after the last writer. A global memory barrier need
                // not affect the scene. A partial overwrite definitely does.
                list->OMSetRenderTargets(0,nullptr,FALSE,nullptr);
                D3D12_RESOURCE_BARRIER reuse{};
                reuse.Type=D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
                list->ResourceBarrier(1,&reuse);
                if (trick_=="partial_queue") {
                    D3D12_RECT rect{0,0,16,16};
                    list->ClearDepthStencilView(depth,D3D12_CLEAR_FLAG_DEPTH,far_value(),0,1,&rect);
                }
            }
            if (index==kTruth) copy_out(list,scene_.Get(),kWrite,depth_truth_);
            barrier(list,scene_.Get(),kWrite,between());
        }
        if (which && late_pass()) barrier(list,scene_.Get(),kWrite,between(),0);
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
    void square(ID3D12GraphicsCommandList4* list, int index,bool late=false) {
        const int n = index % 200;
        const float z = 0.1f + 0.003f * n;
        place(list, 16, 16, z, z);
        list->SetPipelineState(square_pso_.Get());
        const float values[8] = {0, 0, 0, 0, 0, 0, 0, float(20 + n) / 255.0f};
        list->SetGraphicsRoot32BitConstants(0, 8, values, 0);
        if (!late) list->DrawInstanced(3,1,0,0);
        else {
            if (trick_=="empty_queue") list->DrawInstanced(3,0,0,0);
            else list->ExecuteIndirect(indirect_draw_.Get(),1,arguments_.Get(),16,
                    trick_=="zero_count_queue"?arguments_.Get():nullptr,trick_=="zero_count_queue"?32:0);
            if (index>=97 && index<110) list->DrawInstanced(3,1,0,0);
        }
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
    // Same sequence as the three 21:02 gameplay reports. No clear in this
    // list. A final geometry pass precedes compute, then the planes separate.
    void late_geometry(ID3D12GraphicsCommandList4* list,int index) {
        const bool writes=trick_=="latewrite";
        const auto target=at(targets_,3),depth=at(depths_,writes?1:3);
        auto* z=scene_.Get();
        barrier(list,z,kWrite,between(),1);
        barrier(list,z,between(),kWrite,1);
        if (writes) barrier(list,z,between(),kWrite,0);
        list->OMSetRenderTargets(1,&target,FALSE,&depth);
        place(list,float(width_),float(height_));
        list->SetPipelineState(scene_pso_.Get());
        rows(list,50,5,0,1);
        if (writes) square(list,index);
        list->SetComputeRootSignature(signature_.Get());
        list->SetPipelineState(idle_pso_.Get());
        list->Dispatch(1,1,1);
        if (writes) barrier(list,z,kWrite,between(),0);
        barrier(list,z,kWrite,between(),1);
        barrier(list,z,between(),kWrite,1);
        barrier(list,z,kWrite,between(),1);
    }

    void finish(ID3D12GraphicsCommandList4* list, UINT shown, int index) {
        ID3D12Resource* const back = backs_[shown].Get();
        const bool truth = index == kTruth;
        if (late_pass()) late_geometry(list,index);
        if (truth && !queue_case()) copy_out(list, scene_.Get(), late_pass()?between():kWrite, depth_truth_,
                            apart() || late_pass() ? 0 : kAll);
        if (trick_ == "cleared")
            list->ClearDepthStencilView(at(depths_, 1), D3D12_CLEAR_FLAG_DEPTH, far_value(), 0, 0,
                                        nullptr);
        if (trick_=="decoy") {
            // Same dimensions, drawn later, much busier, looking elsewhere.
            const auto other=at(depths_,2);
            list->OMSetRenderTargets(0,nullptr,FALSE,&other);
            place(list,float(width_),float(height_));
            list->ClearDepthStencilView(other,D3D12_CLEAR_FLAG_DEPTH,far_value(),0,0,nullptr);
            list->SetPipelineState(shadow_pso_.Get());
            for (int i=0;i<3;++i) rows(list,0,100,6.f,.25f);
        }
        if (separate_lists()) {
            // Same plane transitions as the 21:25:57 trace, after the last
            // writing list. At present either plane could still be writable.
            barrier(list,scene_.Get(),kWrite,between(),0);
            barrier(list,scene_.Get(),kWrite,between(),1);
            for (int pass=0;pass<2;++pass) {
                barrier(list,scene_.Get(),between(),kWrite,1);
                barrier(list,scene_.Get(),kWrite,between(),1);
            }
        } else if (apart()) {
            if (trick_=="planes" || trick_=="checkpoint") barrier(list,scene_.Get(),kWrite,kStencilRead,1);
            barrier(list, scene_.Get(), kWrite, between(), 0);
        } else if (!late_pass() && !queue_case()) {
            barrier(list, scene_.Get(), kWrite, between());
        }
        barrier(list, picture_.Get(), kTarget, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        const bool apart_from_it = like_cyberpunk();
        if (apart_from_it) draw_layer(list, truth);
        if (!composed_) barrier(list, back, D3D12_RESOURCE_STATE_PRESENT, kTarget);
        const auto target = at(targets_, composed_ ? 6 : shown);
        list->OMSetRenderTargets(1, &target, FALSE, nullptr);
        place(list, float(width_), float(height_));
        ID3D12DescriptorHeap* const heaps[] = {reads_.Get()};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRootDescriptorTable(1, reads_->GetGPUDescriptorHandleForHeapStart());
        if (!apart_from_it) {
            // The picture one probe cell to the right of its depth.
            const float values[8]={0,0,0,0,trick_=="pool_wrong"?2.0f:0.0f,0,0,0};
            list->SetGraphicsRoot32BitConstants(0,8,values,0);
        }
        list->SetPipelineState(apart_from_it ? lay_pso_.Get() : finish_pso_.Get());
        list->DrawInstanced(3, 1, 0, 0);
        if (!apart_from_it) {
            list->SetPipelineState(hud_pso_.Get());
            list->DrawInstanced(3, 1, 0, 0);
        }
        if (composed_) {
            // The final operation in the StarRupture report is a copy into BACK.
            if (truth) copy_out(list,composed_.Get(),kTarget,color_truth_);
            barrier(list,composed_.Get(),kTarget,D3D12_RESOURCE_STATE_COPY_SOURCE);
            barrier(list,back,D3D12_RESOURCE_STATE_PRESENT,D3D12_RESOURCE_STATE_COPY_DEST);
            list->CopyResource(back,composed_.Get());
            barrier(list,back,D3D12_RESOURCE_STATE_COPY_DEST,D3D12_RESOURCE_STATE_PRESENT);
            barrier(list,composed_.Get(),D3D12_RESOURCE_STATE_COPY_SOURCE,kTarget);
            return;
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
            // The deliberate zero-instance control produces this one warning.
            if (trick_=="empty_queue" && message->Severity==D3D12_MESSAGE_SEVERITY_WARNING &&
                message->ID==D3D12_MESSAGE_ID_COMMAND_LIST_DRAW_INSTANCE_COUNT_ZERO) continue;
            if (++errors <= 10) std::printf("Direct3D 12: %s\n", message->pDescription);
        }
        if (errors) throw Failure{"Direct3D 12 complains"};
    }

    std::string trick_;
    bool debug_ = false;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_,render_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE wake_ = nullptr;
    UINT64 value_ = 0, count_ = 0;
    ComPtr<IDXGISwapChain3> chain_;
    Pending pictures_[kPictures];
    ComPtr<ID3D12CommandAllocator> bundle_allocators_[2];
    ComPtr<ID3D12GraphicsCommandList4> bundles_[2];
    ComPtr<ID3D12GraphicsCommandList4> lists_[kLists],post_;
    ComPtr<ID3D12DescriptorHeap> targets_, depths_, reads_;
    ComPtr<ID3D12RootSignature> signature_;
    ComPtr<ID3D12PipelineState> shadow_pso_, scene_pso_, over_pso_, square_pso_, finish_pso_,
        hud_pso_, idle_pso_, layer_pso_, half_pso_, lay_pso_, read_pso_, competing_pso_;
    ComPtr<ID3D12CommandSignature> dispatch_,indirect_draw_;
    ComPtr<ID3D12Resource> backs_[3], picture_, scene_, spare_, shadow_, other_, arguments_,
        layer_,composed_;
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
