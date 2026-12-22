// sj3d_fakegame: an ordinary Direct3D 11 game, as far as ReShade and the capture
// can tell. It knows nothing of this project. Its scene stands still, so that any
// of its pictures can be compared with the truth it writes to a file. Only a
// square in the first corner changes: the picture's number, in the colour and in
// the depth, which tells whether the two belong together.
//
//   sj3d_fakegame <trick> <truth.sj3d> [--frames N] [--debug]
//
// The tricks are those real games play with their depth buffer.
#include <d3d11_4.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "apps/args.h"
#include "bridge/own_views.h"
#include "core/frame_file.h"
#include "fake_stereo.h"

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

// A field of bumps, seen in perspective from just above it.
Out VS(uint vertex : SV_VertexID, uint row : SV_InstanceID) {
    const float2 cell = float2((vertex / 6) % kColumns, row + look.z) + kCorner[vertex % 6];
    Out o;
    const float z = 0.5 + 30.0 * pow(saturate(cell.y / kRows), 2.0);
    const float x = (cell.x / kColumns - 0.5) * (2.0 + 2.6 * z) * look.y;
    const float y = -0.9 + 0.55 * sin(1.7 * x) * cos(0.9 * z);
    o.world = float3(x, y, z);
    const float n = 0.1;
    const float focal = 1.5;
    o.pos = float4((x - camera.x) * focal * 9.0 / 16.0, y * focal,
                   camera.z > 0.5 ? n : z - n, z);
    return o;
}
float4 PS(Out i) : SV_Target {
    const float3 c = 0.5 + 0.5 * sin(i.world * float3(5, 9, 3) + look.x + float3(0, 2, 4));
    return float4(c, 1);
}
Out FullVS(uint vertex : SV_VertexID) {
    Out o;
    const float2 uv = float2((vertex << 1) & 2, vertex & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0.5, 1);
    o.world = float3(uv, 0);
    return o;
}
Texture2D picture : register(t0);
SamplerState smooth_sampler : register(s0);
float4 SquarePS(Out i) : SV_Target { return float4(look.www, 1); }
float4 UpscalePS(Out i) : SV_Target { return picture.Sample(smooth_sampler, i.world.xy); }
// The interface: bars over the picture.
float4 HudPS(Out i) : SV_Target {
    const float2 uv = i.world.xy;
    const bool bar = uv.y > 0.9 && uv.x > 0.05 && uv.x < 0.35;
    const bool cross = all(abs(uv - 0.5) < float2(0.01, 0.018));
    return float4(1, 0.8, 0.2, bar || cross ? 0.75 : 0.0);
}
[numthreads(8, 8, 1)]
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

ComPtr<ID3DBlob> compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    const HRESULT hr = D3DCompile(kShaders, sizeof kShaders - 1, "fake_game", nullptr, nullptr,
                                  entry, target, 0, 0, &code, &errors);
    if (FAILED(hr) && errors)
        throw Failure{static_cast<const char*>(errors->GetBufferPointer())};
    must(hr, entry);
    return code;
}

struct Depth {
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11DepthStencilView> view;
    UINT width = 0, height = 0;
};

class Game {
public:
    Game(HWND window, std::string trick, bool debug)
        : window_(window), trick_(std::move(trick)), debug_(debug) {
        UINT flags = debug ? D3D11_CREATE_DEVICE_DEBUG : 0;
        const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
        // On the graphics card only: ReShade ignores the software one.
        must(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, &level, 1,
                               D3D11_SDK_VERSION, &device_, nullptr, &ctx_),
             "D3D11CreateDevice");
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        must(device_.As(&dxgi), "IDXGIDevice");
        must(dxgi->GetAdapter(&adapter), "GetAdapter");
        must(adapter->GetParent(IID_PPV_ARGS(&factory)), "IDXGIFactory2");
        DXGI_SWAP_CHAIN_DESC1 desc = {};
        desc.Width = 640;
        desc.Height = 360;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        must(factory->CreateSwapChainForHwnd(device_.Get(), window, &desc, nullptr, nullptr,
                                             &chain_),
             "the swap chain");
        make_shaders();
        shadow_ = make_depth(1024, 1024, DXGI_FORMAT_R32_TYPELESS, DXGI_FORMAT_D32_FLOAT);
        resize(640, 360, false);
    }

    void frame(int index) {
        if (trick_ == "resize" && index == 30) resize(512, 288, true);
        ComPtr<ID3D11Texture2D> back;
        must(chain_->GetBuffer(0, IID_PPV_ARGS(&back)), "GetBuffer");
        ComPtr<ID3D11RenderTargetView> back_view;
        const bool intermediate = trick_ == "intermediate" || trick_ == "unrelated";
        D3D11_RENDER_TARGET_VIEW_DESC srgb{};
        srgb.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        srgb.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        must(device_->CreateRenderTargetView(back.Get(), intermediate ? &srgb : nullptr, &back_view), "target");

        shadows();
        const float black[4] = {0, 0, 0, 1};
        ID3D11RenderTargetView* scene_target = lesser_ ? lesser_view_.Get() : back_view.Get();
        ctx_->ClearRenderTargetView(back_view.Get(), black);
        if (lesser_) ctx_->ClearRenderTargetView(scene_target, black);
        const float far_value = reversed() ? 0.0f : 1.0f;
        const UINT all = D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL;

        if (trick_ == "mirror") {
            // The same buffer first serves another point of view, with more in it.
            ctx_->ClearDepthStencilView(scene_.view.Get(), all, far_value, 0);
            draw_scene(ctx_.Get(), nullptr, scene_, 0, 100, 0.7f, 1);
            draw_scene(ctx_.Get(), nullptr, scene_, 0, 80, -0.4f, 1);
        }
        ctx_->ClearDepthStencilView(scene_.view.Get(), all, far_value, 0);
        if (trick_ == "menu") {
            draw_scene(ctx_.Get(), scene_target, scene_, 0, 1, 0.0f, 1);   // 1200 vertices
            // A large interface, with the depth buffer bound for nothing.
            over_everything_ = true;
            draw_scene(ctx_.Get(), scene_target, scene_, 0, 100, 0.0f, 1);
            over_everything_ = false;
        } else if (trick_ == "deferred" || trick_ == "deferred_clear") {
            std::thread workers[2];
            for (int half = 0; half < 2; ++half)
                workers[half] = std::thread([&, half] {
                    ID3D11DeviceContext* ctx = deferred_[half].Get();
                    ctx->ClearState();
                    draw_scene(ctx, scene_target, scene_, half * 50, 50, 0.0f, 1);
                    if (half) draw_square(ctx, scene_target, index);
                    lists_[half].Reset();
                    finished_[half] = ctx->FinishCommandList(FALSE, &lists_[half]);
                });
            for (auto& worker : workers) worker.join();
            for (int half = 0; half < 2; ++half) {
                must(finished_[half], "FinishCommandList");
                ctx_->ExecuteCommandList(lists_[half].Get(), FALSE);
            }
        } else {
            draw_scene(ctx_.Get(), scene_target, scene_, 0, 100, 0.0f, 1);
            draw_square(ctx_.Get(), scene_target, index);
        }
        if (trick_ == "weapon") {
            near_range_ = 0.88f;
            draw_scene(ctx_.Get(), scene_target, scene_, 0, 8, 0.0f, 0.3f);
            near_range_ = 0.0f;
        }
        ctx_->OMSetRenderTargets(0, nullptr, nullptr);
        if (index == kTruth) keep_depth();

        if (trick_ == "cleared") {
            ctx_->ClearDepthStencilView(scene_.view.Get(), all, far_value, 0);
            draw_scene(ctx_.Get(), scene_target, scene_, 0, 8, 0.0f, 0.3f);
        } else if (trick_ == "deferred_clear") {
            // The weapon's own list begins by clearing the scene away.
            deferred_[0]->ClearState();
            deferred_[0]->ClearDepthStencilView(scene_.view.Get(), all, far_value, 0);
            draw_scene(deferred_[0].Get(), scene_target, scene_, 0, 8, 0.0f, 0.3f);
            ComPtr<ID3D11CommandList> list;
            must(deferred_[0]->FinishCommandList(FALSE, &list), "FinishCommandList");
            ctx_->ExecuteCommandList(list.Get(), FALSE);
        } else if (trick_ == "overlay") {
            ctx_->ClearDepthStencilView(overlay_.view.Get(), all, far_value, 0);
            draw_scene(ctx_.Get(), scene_target, overlay_, 0, 8, 0.0f, 0.3f);
        } else if (trick_ == "dropped") {
            // The depth buffer is thrown away before the picture is shown.
            scene_ = {};
        }
        ID3D11RenderTargetView* ui = intermediate ? composite_view_.Get() : back_view.Get();
        if (lesser_) {
            ctx_->ClearState();
            if (trick_ == "msaa")
                ctx_->ResolveSubresource(back.Get(),0,lesser_.Get(),0,DXGI_FORMAT_R8G8B8A8_UNORM);
            else
                full_screen(ui, upscale_ps_.Get(), nullptr, lesser_srv_.Get());
        }
        if (index == kTruth && lesser_) truth_.clean = read(intermediate ? composite_.Get() : back.Get(), 4);
        if (intermediate) ctx_->ClearDepthStencilView(overlay_.view.Get(), all, far_value, 0);
        full_screen(ui, hud_ps_.Get(), hud_blend_.Get(), nullptr);
        // Interfaces draw masks, which leave no colour, and go on.
        full_screen(ui, hud_ps_.Get(), no_colour_.Get(), nullptr);
        full_screen(ui, hud_ps_.Get(), hud_blend_.Get(), nullptr);
        if (intermediate) {
            // Same sequence as the 18:46 diary: clear Z, 28 blends on
            // an sRGB target, then a six-vertex pass to the swap chain.
            for (int i=2;i<28;++i) ctx_->Draw(3,0);
            full_screen(back_view.Get(), upscale_ps_.Get(), nullptr,
                        trick_ == "unrelated" ? lesser_srv_.Get() : composite_srv_.Get(), 6);
            ctx_->PSSetShader(hud_ps_.Get(), nullptr, 0);
            ctx_->OMSetBlendState(hud_blend_.Get(), nullptr, 0xFFFFFFFF);
        }
        if (index == kTruth) keep_picture(back.Get());

        // What a game leaves bound must still be there afterwards.
        ctx_->CSSetShader(idle_cs_.Get(), nullptr, 0);
        ctx_->CSSetShaderResources(3, 1, lesser_srv_.GetAddressOf());
        ctx_->CSSetConstantBuffers(1, 1, constants_.GetAddressOf());
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx_->RSSetState(raster_.Get());
        back_view.Reset();
        back.Reset();
        must(chain_->Present(0, 0), "Present");
        check_state();
        if (trick_ == "dropped")
            scene_ = make_depth(width_, height_, DXGI_FORMAT_R32G8X24_TYPELESS,
                                DXGI_FORMAT_D32_FLOAT_S8X24_UINT);
    }

    void save_truth(const std::filesystem::path& path) {
        truth_.layout.reversed = reversed();
        std::string err;
        // Written aside then renamed: whoever waits for it sees it whole.
        const auto aside = std::filesystem::path(path) += ".part";
        if (!save_frame(aside, truth_, err)) throw Failure{err};
        std::filesystem::rename(aside, path);
    }

    // How many references to the device outlive the game's own.
    unsigned long close() {
        if (debug_) complain();
        ctx_->ClearState();
        ctx_->Flush();
        ComPtr<ID3D11Device> last = device_;
        ComPtr<ID3D11DeviceContext> ctx = ctx_;
        const HWND window = window_;
        *this = Game();
        window_ = window;
        ctx->ClearState();
        ctx->Flush();
        ctx.Reset();
        return last.Detach()->Release();
    }

    static constexpr int kTruth = 45;   // after the resize

private:
    Game() = default;

    bool reversed() const { return trick_ != "d24"; }

    void make_shaders() {
        const auto vertex = [&](const char* entry, ComPtr<ID3D11VertexShader>& out) {
            const auto code = compile(entry, "vs_5_0");
            must(device_->CreateVertexShader(code->GetBufferPointer(), code->GetBufferSize(),
                                             nullptr, &out), entry);
        };
        const auto pixel = [&](const char* entry, ComPtr<ID3D11PixelShader>& out) {
            const auto code = compile(entry, "ps_5_0");
            must(device_->CreatePixelShader(code->GetBufferPointer(), code->GetBufferSize(),
                                            nullptr, &out), entry);
        };
        vertex("VS", scene_vs_);
        vertex("FullVS", full_vs_);
        pixel("PS", scene_ps_);
        pixel("UpscalePS", upscale_ps_);
        pixel("HudPS", hud_ps_);
        pixel("SquarePS", square_ps_);
        const auto code = compile("IdleCS", "cs_5_0");
        must(device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                          nullptr, &idle_cs_), "IdleCS");
        D3D11_BUFFER_DESC cb = {32, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        must(device_->CreateBuffer(&cb, nullptr, &constants_), "constants");
        D3D11_RASTERIZER_DESC raster = {};
        raster.FillMode = D3D11_FILL_SOLID;
        raster.CullMode = D3D11_CULL_NONE;
        raster.DepthClipEnable = TRUE;
        must(device_->CreateRasterizerState(&raster, &raster_), "rasterizer state");
        D3D11_DEPTH_STENCIL_DESC test = {};
        test.DepthEnable = TRUE;
        test.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        test.DepthFunc = reversed() ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
        must(device_->CreateDepthStencilState(&test, &depth_test_), "depth state");
        test.DepthFunc = D3D11_COMPARISON_ALWAYS;
        must(device_->CreateDepthStencilState(&test, &always_), "depth state");
        D3D11_BLEND_DESC blend = {};
        blend.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA,
                                 D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE,
                                 D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        must(device_->CreateBlendState(&blend, &hud_blend_), "blend state");
        blend.RenderTarget[0].BlendEnable = FALSE;
        blend.RenderTarget[0].RenderTargetWriteMask = 0;
        must(device_->CreateBlendState(&blend, &no_colour_), "blend state");
        test.DepthEnable = FALSE;
        must(device_->CreateDepthStencilState(&test, &no_depth_test_), "depth state");
        D3D11_SAMPLER_DESC sampler = {};
        sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sampler.MaxLOD = D3D11_FLOAT32_MAX;
        must(device_->CreateSamplerState(&sampler, &sampler_), "sampler");
        if (trick_.rfind("deferred", 0) == 0)
            for (auto& d : deferred_) must(device_->CreateDeferredContext(0, &d), "deferred");
    }

    Depth make_depth(UINT width, UINT height, DXGI_FORMAT format, DXGI_FORMAT view,
                     UINT samples = 1) {
        Depth d;
        D3D11_TEXTURE2D_DESC desc = {};
        desc.Width = d.width = width;
        desc.Height = d.height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = format;
        desc.SampleDesc.Count = samples;
        desc.BindFlags = D3D11_BIND_DEPTH_STENCIL;   // not readable: a game may not need to
        must(device_->CreateTexture2D(&desc, nullptr, &d.texture), "a depth buffer");
        D3D11_DEPTH_STENCIL_VIEW_DESC v = {};
        v.Format = view;
        v.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS
                                      : D3D11_DSV_DIMENSION_TEXTURE2D;
        must(device_->CreateDepthStencilView(d.texture.Get(), &v, &d.view), "a depth view");
        return d;
    }

    void resize(UINT width, UINT height, bool chain) {
        width_ = width;
        height_ = height;
        scene_ = overlay_ = {};
        if (chain) {
            // Fails if anybody still holds one of the swap chain's buffers.
            ctx_->ClearState();
            must(chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0),
                 "ResizeBuffers");
        }
        const bool d24 = trick_ == "d24", lesser = trick_ == "smaller";
        const UINT w = lesser ? width * 2 / 3 : width, h = lesser ? height * 2 / 3 : height;
        const UINT samples = trick_ == "msaa" ? 4 : 1;
        scene_ = d24 ? make_depth(w, h, DXGI_FORMAT_D24_UNORM_S8_UINT,
                                  DXGI_FORMAT_D24_UNORM_S8_UINT)
                     : make_depth(w, h, DXGI_FORMAT_R32G8X24_TYPELESS,
                                  DXGI_FORMAT_D32_FLOAT_S8X24_UINT, samples);
        overlay_ = make_depth(width, height, DXGI_FORMAT_R32G8X24_TYPELESS,
                              DXGI_FORMAT_D32_FLOAT_S8X24_UINT);
        const bool intermediate = trick_ == "intermediate" || trick_ == "unrelated";
        if (lesser || samples > 1 || intermediate) {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = w;
            desc.Height = h;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = intermediate ? DXGI_FORMAT_R8G8B8A8_TYPELESS : DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = samples;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET |
                             (samples == 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
            must(device_->CreateTexture2D(&desc, nullptr, &lesser_), "the lesser target");
            D3D11_RENDER_TARGET_VIEW_DESC rtv{};
            rtv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
            rtv.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;
            srv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            srv.Texture2D.MipLevels=1;
            must(device_->CreateRenderTargetView(lesser_.Get(), intermediate ? &rtv : nullptr, &lesser_view_), "view");
            if (samples == 1)
                must(device_->CreateShaderResourceView(lesser_.Get(), intermediate ? &srv : nullptr, &lesser_srv_),
                     "view");
            if (intermediate) {
                rtv.Format=srv.Format;
                must(device_->CreateTexture2D(&desc, nullptr, &composite_), "composite target");
                must(device_->CreateRenderTargetView(composite_.Get(), &rtv, &composite_view_), "ui target");
                must(device_->CreateShaderResourceView(composite_.Get(), &srv, &composite_srv_), "ui view");
            }
        }
    }

    void set_view(ID3D11DeviceContext* ctx, float x, float scale, UINT first_row,
                  float square = 0) {
        const float values[8] = {x, 0, reversed() ? 1.0f : 0.0f, 0,
                                 0.4f, scale, float(first_row), square};
        ctx->UpdateSubresource(constants_.Get(), 0, nullptr, values, 0, 0);
        ctx->VSSetConstantBuffers(0, 1, constants_.GetAddressOf());
        ctx->PSSetConstantBuffers(0, 1, constants_.GetAddressOf());
    }

    // Ten rows to a draw, 1200 vertices to a row.
    void draw_scene(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, const Depth& depth,
                    UINT first_row, UINT rows, float x, float scale) {
        ctx->OMSetRenderTargets(target ? 1 : 0, target ? &target : nullptr, depth.view.Get());
        const D3D11_VIEWPORT view = {0, 0, float(depth.width), float(depth.height),
                                     near_range_, 1};
        ctx->RSSetViewports(1, &view);
        ctx->RSSetState(raster_.Get());
        ctx->OMSetDepthStencilState(over_everything_ ? no_depth_test_.Get() : depth_test_.Get(),
                                    0);
        ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(scene_vs_.Get(), nullptr, 0);
        ctx->PSSetShader(target ? scene_ps_.Get() : nullptr, nullptr, 0);
        for (UINT row = first_row; row < first_row + rows; row += 10) {
            set_view(ctx, x, scale, row);
            ctx->DrawInstanced(1200, (std::min)(10u, first_row + rows - row), 0, 0);
        }
    }

    // The picture's number: colour 20 + n, depth 0.1 + 0.003 n, n from 0 to 199.
    void draw_square(ID3D11DeviceContext* ctx, ID3D11RenderTargetView* target, int index) {
        const int n = index % 200;
        const float z = 0.1f + 0.003f * n;
        const D3D11_VIEWPORT view = {0, 0, 16, 16, z, z};
        ctx->OMSetRenderTargets(1, &target, scene_.view.Get());
        ctx->RSSetViewports(1, &view);
        // Over the scene whatever its depth is there.
        ctx->OMSetDepthStencilState(always_.Get(), 0);
        ctx->VSSetShader(full_vs_.Get(), nullptr, 0);
        ctx->PSSetShader(square_ps_.Get(), nullptr, 0);
        set_view(ctx, 0, 1, 0, float(20 + n) / 255.0f);
        ctx->Draw(3, 0);
    }

    void shadows() {
        ctx_->ClearState();
        for (int cascade = 0; cascade < 3; ++cascade) {
            ctx_->ClearDepthStencilView(shadow_.view.Get(), D3D11_CLEAR_DEPTH,
                                        reversed() ? 0.0f : 1.0f, 0);
            draw_scene(ctx_.Get(), nullptr, shadow_, 0, 100, 0.2f * cascade, 1);
        }
    }

    void full_screen(ID3D11RenderTargetView* target, ID3D11PixelShader* shader,
                     ID3D11BlendState* blend, ID3D11ShaderResourceView* read, UINT vertices = 3) {
        const bool overlay = target == composite_view_.Get();
        ctx_->OMSetRenderTargets(1, &target, overlay ? overlay_.view.Get() : nullptr);
        const D3D11_VIEWPORT view = {0, 0, float(width_), float(height_), 0, 1};
        ctx_->RSSetViewports(1, &view);
        ctx_->RSSetState(raster_.Get());
        ctx_->OMSetBlendState(blend, nullptr, 0xFFFFFFFF);
        ctx_->OMSetDepthStencilState(overlay ? always_.Get() : nullptr, 0);
        ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx_->VSSetShader(full_vs_.Get(), nullptr, 0);
        ctx_->PSSetShader(shader, nullptr, 0);
        ctx_->PSSetShaderResources(0, 1, &read);
        ctx_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
        ctx_->Draw(vertices, 0);
        ID3D11ShaderResourceView* none = nullptr;
        ctx_->PSSetShaderResources(0, 1, &none);
    }

    std::vector<uint8_t> read(ID3D11Texture2D* texture, UINT bytes) {
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        must(device_->CreateTexture2D(&desc, nullptr, &staging), "staging");
        ctx_->CopyResource(staging.Get(), texture);
        D3D11_MAPPED_SUBRESOURCE map;
        must(ctx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "Map");
        std::vector<uint8_t> out(size_t(desc.Width) * bytes * desc.Height);
        for (UINT y = 0; y < desc.Height; ++y)
            std::memcpy(&out[size_t(y) * desc.Width * bytes],
                        static_cast<uint8_t*>(map.pData) + size_t(y) * map.RowPitch,
                        size_t(desc.Width) * bytes);
        ctx_->Unmap(staging.Get(), 0);
        return out;
    }

    void keep_depth() {
        truth_.depth_width = scene_.width;
        truth_.depth_height = scene_.height;
        truth_.depth.assign(size_t(scene_.width) * scene_.height, 0.0f);
        if (trick_ == "msaa") return;
        const bool d24 = trick_ == "d24";
        const auto bytes = read(scene_.texture.Get(), d24 ? 4 : 8);
        for (size_t i = 0; i < truth_.depth.size(); ++i) {
            if (d24) {
                uint32_t v;
                std::memcpy(&v, &bytes[i * 4], 4);
                truth_.depth[i] = float(double(v & 0xFFFFFF) / 0xFFFFFF);
            } else {
                std::memcpy(&truth_.depth[i], &bytes[i * 8], 4);
            }
        }
    }

    void keep_picture(ID3D11Texture2D* back) {
        truth_.width = width_;
        truth_.height = height_;
        truth_.rgba = read(back, 4);
    }

    void check_state() {
        ComPtr<ID3D11ComputeShader> cs;
        ComPtr<ID3D11ShaderResourceView> srv;
        ComPtr<ID3D11Buffer> cb;
        ComPtr<ID3D11VertexShader> vs;
        ComPtr<ID3D11PixelShader> ps;
        ComPtr<ID3D11RasterizerState> raster;
        ComPtr<ID3D11BlendState> blend;
        float factor[4];
        UINT mask = 0, views = 1;
        D3D11_VIEWPORT view = {};
        D3D11_PRIMITIVE_TOPOLOGY topology;
        ctx_->CSGetShader(&cs, nullptr, nullptr);
        ctx_->CSGetShaderResources(3, 1, &srv);
        ctx_->CSGetConstantBuffers(1, 1, &cb);
        ctx_->VSGetShader(&vs, nullptr, nullptr);
        ctx_->PSGetShader(&ps, nullptr, nullptr);
        ctx_->RSGetState(&raster);
        ctx_->OMGetBlendState(&blend, factor, &mask);
        ctx_->RSGetViewports(&views, &view);
        ctx_->IAGetPrimitiveTopology(&topology);
        if (cs != idle_cs_ || srv != lesser_srv_ || cb != constants_ || vs != full_vs_ ||
            ps != hud_ps_ || raster != raster_ || blend != hud_blend_ ||
            view.Width != float(width_) ||
            topology != D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP)
            throw Failure{"the graphics state was not the same after Present"};
    }

    // What Direct3D itself finds wrong.
    void complain() {
        ComPtr<ID3D11InfoQueue> queue;
        must(device_.As(&queue), "Direct3D's list of complaints");
        int errors = 0;
        for (UINT64 i = 0; i < queue->GetNumStoredMessages(); ++i) {
            SIZE_T size = 0;
            queue->GetMessage(i, nullptr, &size);
            std::vector<char> room(size);
            auto* message = reinterpret_cast<D3D11_MESSAGE*>(room.data());
            if (FAILED(queue->GetMessage(i, message, &size))) continue;
            if (message->Severity > D3D11_MESSAGE_SEVERITY_WARNING) continue;
            if (++errors <= 10) std::printf("Direct3D: %s\n", message->pDescription);
        }
        if (errors) throw Failure{"Direct3D complains"};
    }

    HWND window_ = nullptr;
    std::string trick_;
    bool debug_ = false;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> ctx_, deferred_[2];
    ComPtr<ID3D11CommandList> lists_[2];
    HRESULT finished_[2] = {};
    bool over_everything_ = false;
    float near_range_ = 0.0f;
    ComPtr<IDXGISwapChain1> chain_;
    ComPtr<ID3D11VertexShader> scene_vs_, full_vs_;
    ComPtr<ID3D11PixelShader> scene_ps_, upscale_ps_, hud_ps_, square_ps_;
    ComPtr<ID3D11ComputeShader> idle_cs_;
    ComPtr<ID3D11Buffer> constants_;
    ComPtr<ID3D11RasterizerState> raster_;
    ComPtr<ID3D11DepthStencilState> depth_test_, no_depth_test_, always_;
    ComPtr<ID3D11BlendState> hud_blend_, no_colour_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11Texture2D> lesser_;
    ComPtr<ID3D11RenderTargetView> lesser_view_;
    ComPtr<ID3D11ShaderResourceView> lesser_srv_;
    ComPtr<ID3D11Texture2D> composite_;
    ComPtr<ID3D11RenderTargetView> composite_view_;
    ComPtr<ID3D11ShaderResourceView> composite_srv_;
    Depth scene_, overlay_, shadow_;
    UINT width_ = 0, height_ = 0;
    FrameData truth_;
};

}  // namespace

// The table through which an Unreal game reaches what places its views: theirs has more
// entries, these are the ones known.
extern const void* const kStereoTable[] = {fake_stereo::kRectangle, nullptr, nullptr,
                                           fake_stereo::kPosition, fake_stereo::kLongFraming, nullptr};

// The pointer as Windows has it, not as this program's own entries give it.
using RealPointer = BOOL(WINAPI*)(LPPOINT);
RealPointer real_pointer() {
    return reinterpret_cast<RealPointer>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetCursorPos"));
}
// Whether this program now sees the pointer `times` as far from its window's corner
// as Windows has it from the screen's. Looked at until the pointer has stood still.
bool pointer_seen(const RECT& screen, POINT corner, long times) {
    const RealPointer real = real_pointer();
    for (int i = 0; i < 20; ++i) {
        POINT before{}, seen{}, after{};
        if (!real || !real(&before) || !GetCursorPos(&seen) || !real(&after)) return false;
        if (before.x != after.x || before.y != after.y) continue;
        if (times == 1) return seen.x == before.x && seen.y == before.y;
        return seen.x == corner.x + times * (before.x - screen.left) + 1 &&
               seen.y == corner.y + times * (before.y - screen.top) + 1;
    }
    return false;
}

// Started with -emulatestereo, and its window made twice as large as its screen, as a
// game drawing twice the screen's pixels has it: the capture add-on must carry the
// pointer across the whole of it. 0 when all is as it should be.
int pointer_was_carried(HWND window) {
    MONITORINFO screen{sizeof screen};
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY), &screen)) return 41;
    const long width = screen.rcMonitor.right - screen.rcMonitor.left;
    const long height = screen.rcMonitor.bottom - screen.rcMonitor.top;
    const POINT corner{screen.rcMonitor.left - width / 2, screen.rcMonitor.top - height / 2};
    // Never shown: only its place and size count.
    SetWindowLongPtrW(window, GWL_STYLE, WS_POPUP);
    SetWindowPos(window, nullptr, corner.x, corner.y, 2 * width, 2 * height,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RECT inside{};
    GetClientRect(window, &inside);
    if (inside.right != 2 * width || inside.bottom != 2 * height) return 42;
    if (!pointer_seen(screen.rcMonitor, corner, 2)) return 43;
    // A click a hundred pixels into the screen: two hundred into the window.
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {}
    PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(width / 2 + 100, height / 2 + 50));
    if (!PeekMessageW(&message, window, WM_LBUTTONDOWN, WM_LBUTTONDOWN, PM_REMOVE)) return 44;
    if (short(LOWORD(message.lParam)) != 201 || short(HIWORD(message.lParam)) != 101) return 45;
    sj3d::ViewsLink told;
    if (!told.open(GetCurrentProcessId())) return 46;
    if (told.block()->mouse < 2 || told.block()->window_width != 2 * width ||
        told.block()->screen_width != width)
        return 47;
    return 0;
}

int main(int argc, char** argv) {
    Args args(argc, argv);
    const bool own_views = args.flag("-emulatestereo");
    const bool debug = args.flag("--debug");
    const int frames = int(args.number("--frames", 0));
    const auto rest = args.rest();
    if (rest.size() != 2) {
        std::fprintf(stderr, "sj3d_fakegame <trick> <truth.sj3d> [--debug] [--frames N]\n");
        return 2;
    }
    WNDCLASSW cls = {};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"FakeGame";
    RegisterClassW(&cls);
    const auto new_window = [&] {
        return CreateWindowExW(0, cls.lpszClassName, L"A game", WS_OVERLAPPEDWINDOW, 0, 0, 640,
                               360, nullptr, nullptr, cls.hInstance, nullptr);
    };
    const HWND window = new_window();
    try {
        Game game(window, rest[0], debug);
        for (int i = 0; frames <= 0 || i < frames; ++i) {
            MSG message;
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
            if (rest[0] == "reborn" && i == 20) {
                const unsigned long left = game.close();
                if (left) throw Failure{"the device is still held after the game let it go"};
                game = Game(window, rest[0], debug);
            }
            if (rest[0] == "overlap" && i == 20) {
                // The new device is at work before the old one is let go.
                Game next(new_window(), rest[0], debug);
                for (int k = 0; k < 10; ++k) {
                    game.frame(i);
                    next.frame(i);
                    Sleep(5);
                }
                if (game.close()) throw Failure{"the old device is still held"};
                game = std::move(next);
            }
            game.frame(i);
            if (i == Game::kTruth) game.save_truth(rest[1]);
            Sleep(5);
        }
        // While the device lives, the add-on is there.
        int wrong = own_views ? fake_stereo::taken_and_right(kStereoTable, true, 640.0 / 360.0) : 0;
        if (own_views && !wrong) wrong = pointer_was_carried(window);
        if (const unsigned long left = game.close()) {
            std::printf("game: %lu references to the device are left\n", left);
            return 1;
        }
        if (wrong) {
            std::printf("game: its own views were not reframed (%d)\n", wrong);
            return wrong;
        }
        if (own_views) {
            // The add-on leaves with the last device: the game's own function is back.
            if (fake_stereo::entry(kStereoTable, 0) != fake_stereo::kRectangle ||
                fake_stereo::entry(kStereoTable, 3) != fake_stereo::kPosition ||
                fake_stereo::entry(kStereoTable, 4) != fake_stereo::kLongFraming) {
                std::printf("game: its own functions were not given back\n");
                return 38;
            }
            // And the pointer is read as Windows has it.
            RECT nowhere{};
            if (!pointer_seen(nowhere, POINT{}, 1)) {
                std::printf("game: its pointer functions were not given back\n");
                return 48;
            }
            std::printf("game: its own views were reframed and its pointer carried, then its "
                        "functions given back\n");
        }
        std::printf("game: closed well\n");
        return 0;
    } catch (const Failure& f) {
        std::printf("game: %s\n", f.text.c_str());
        return 1;
    }
}
