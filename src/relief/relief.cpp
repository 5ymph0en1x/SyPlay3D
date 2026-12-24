#include "relief/relief.h"
#include "relief/inertia.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace sj3d {
namespace {

struct ReliefCB {   // mirrors shaders/relief.hlsl
    int32_t size[2], depth_size[2];
    float relief_px, plane_q0, soft_px, hard_px;
    float eye_sign;
    int32_t reach, reversed, two_layers;
    float step_px;
    int32_t matte_reach;
    float own_from, own_scale;      // own_scale 0 = no such range
    float closer, settle_near, settle_far;
    int32_t first;
    int32_t grid[2], pitch, regulate;
    float acquire;
    int32_t has_previous;
    float ceiling;
    uint32_t options;
    float return_limit[12];
    float damping;
    uint32_t use_surfaces;
    float sharing, split;
};
static_assert(sizeof(ReliefCB) == 176);

constexpr float kStepPixels = 0.75f;
constexpr int kMatteReach = 3;
// Of the grid that carries the strength of the relief, along the larger axis.
constexpr uint32_t kCells = 768;
constexpr int kGauges = 2 * 14 * 8;       // mirrors the shader's
// Something near is made comfortable at once; then the screen goes back without haste.
constexpr float kSettleNearMs = 250.0f, kSettleFarMs = 1000.0f;
constexpr float kMaxDisparity = 0.06f;   // of the width: bounds the search

float bounded(float v, float lo, float hi, float if_nan) {
    return std::isfinite(v) ? std::clamp(v, lo, hi) : if_nan;
}

void size_of(ID3D11ShaderResourceView* view, uint32_t& width, uint32_t& height) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a 2D texture");
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    width = desc.Width;
    height = desc.Height;
}

}  // namespace

Texture make_eye(ID3D11Device* device, uint32_t width, uint32_t height,
                 ComPtr<ID3D11ShaderResourceView>& linear, bool hdr) {
    if (hdr) {
        auto eye = make_texture(device, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
        linear = eye.srv;
        return eye;
    }
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    Texture t;
    check(device->CreateTexture2D(&desc, nullptr, &t.tex), "eye texture");
    D3D11_SHADER_RESOURCE_VIEW_DESC srv = {};
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srv.Texture2D.MipLevels = 1;
    check(device->CreateShaderResourceView(t.tex.Get(), &srv, &t.srv), "eye view");
    srv.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    linear.Reset();
    check(device->CreateShaderResourceView(t.tex.Get(), &srv, &linear), "eye view");
    D3D11_UNORDERED_ACCESS_VIEW_DESC uav = {};
    uav.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    uav.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
    check(device->CreateUnorderedAccessView(t.tex.Get(), &uav, &t.uav), "eye view");
    return t;
}

ReliefRenderer::ReliefRenderer(ID3D11Device* device, const ShaderLibrary& shaders, EyeSearch search)
    : device_(device),
      clear_cs_(shaders.compute(device, "relief.hlsl", "CS_GaugeClear")),
      gauge_cs_(shaders.compute(device, "relief.hlsl", "CS_Gauge")),
      aim_cs_(shaders.compute(device, "relief.hlsl", "CS_Aim")),
      close_cs_(shaders.compute(device, "relief.hlsl", "CS_Close")),
      disparity_cs_(shaders.compute(device, "relief.hlsl", "CS_Disparity")),
      matte_cs_(shaders.compute(device, "relief.hlsl", "CS_Matte")),
      eye_cs_(shaders.compute(device, "relief.hlsl",
                              search == EyeSearch::Exhaustive ? "CS_EyeExhaustive" : "CS_Eye")),
      fixed_cs_(shaders.compute(device, "relief.hlsl", "CS_EyeFixedPoint")),
      openings_cs_(shaders.compute(device, "relief.hlsl", "CS_Openings")),
      flat_cs_(shaders.compute(device, "relief.hlsl", "CS_Flat")),
      library_(shaders) {
    const D3D11_BUFFER_DESC desc = {sizeof(ReliefCB), D3D11_USAGE_DEFAULT,
                                    D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    for (auto& cb : cb_)
        check(device->CreateBuffer(&desc, nullptr, &cb), "relief constants");
    check(device->CreateBuffer(&desc, nullptr, &flat_cb_), "flat constants");
    const auto list = [&](UINT count, ComPtr<ID3D11Buffer>& buffer,
                          ComPtr<ID3D11UnorderedAccessView>& uav,
                          ComPtr<ID3D11ShaderResourceView>& srv) {
        const D3D11_BUFFER_DESC d = {4 * count, D3D11_USAGE_DEFAULT,
                                     D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE,
                                     0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
        check(device->CreateBuffer(&d, nullptr, &buffer), "relief list");
        check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &uav), "relief list");
        check(device->CreateShaderResourceView(buffer.Get(), nullptr, &srv), "relief list");
    };
    list(kGauges, gauges_, gauges_uav_, gauges_srv_);
    list(1, plane_, plane_uav_, plane_srv_);
}

bool ReliefRenderer::read_power(ID3D11DeviceContext* ctx,PowerSample& out) {
    auto& m=meters_[meter_read_];
    if(!m.id)return false;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if(FAILED(ctx->Map(m.cpu.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped)))
        return false;
    out.original=m.id;
    out.excluded=m.excluded;
    std::memcpy(out.cells.data(),mapped.pData,sizeof(out.cells));
    ctx->Unmap(m.cpu.Get(),0);
    m.id=0;
    meter_read_=(meter_read_+1)%meters_.size();
    return true;
}

void ReliefRenderer::resize(uint32_t width, uint32_t height, bool hdr) {
    if (width == width_ && height == height_ && hdr == hdr_) return;
    hdr_ = hdr;
    const auto format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    ID3D11Device* d = device_.Get();
    constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    disp_ = make_texture(d, width, height, DXGI_FORMAT_R32_FLOAT, bind);
    held_ = make_texture(d, width, height, DXGI_FORMAT_R8_UNORM, bind);
    info_ = make_texture(d, width, height, DXGI_FORMAT_R8_UINT, bind);
    near_ = make_texture(d, width, height, format, bind);
    own_ = make_texture(d, width, height, format, bind);
    lent_ = make_texture(d, width, height, DXGI_FORMAT_R32_FLOAT, bind);
    openings_ = make_texture(d, width, height, DXGI_FORMAT_R16G16B16A16_FLOAT, bind);
    for (int i = 0; i < 2; ++i) eye_[i] = make_eye(d, width, height, eye_linear_[i], hdr);
    width_ = width;
    height_ = height;
}

void ReliefRenderer::prepare_bubbles() {
    if (columns_cs_) return;
    auto load = [&](const char* entry) { return library_.compute(device_.Get(), "relief.hlsl", entry); };
    sample_cs_ = load("CS_BubbleSample");
    match_cs_ = load("CS_BubbleMatch");
    track_cs_ = load("CS_BubbleTrack");
    rows_cs_ = load("CS_BubbleRows");
    columns_cs_ = load("CS_BubbleColumns");
}

void ReliefRenderer::allocate_bubbles(uint32_t w, uint32_t h) {
    prepare_bubbles();
    if (w == grid_width_ && h == grid_height_) return;
    constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    for (auto& s : samples_) s = make_texture(device_.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT,bind);
    rows_ = make_texture(device_.Get(),w,h,DXGI_FORMAT_R32G32B32A32_FLOAT,bind);
    for (Texture* t : {&tracks_[0],&tracks_[1],&matches_})
        *t = make_texture(device_.Get(),w,h,DXGI_FORMAT_R32G32_FLOAT,bind);
    support_ = make_texture(device_.Get(),w,h,DXGI_FORMAT_R32_FLOAT,bind);
    grid_width_ = w;
    grid_height_ = h;
    previous_ = {};
}

void ReliefRenderer::render(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                            ID3D11ShaderResourceView* depth, const DepthLayout& layout,
                            const ReliefSettings& settings, float elapsed_ms, const Markers* markers,
                            ReliefOriginal original, ID3D11ShaderResourceView* tracking_colour,
                            AdaptiveRelief* inertia) {
    const auto mark=[&](size_t i) { if (markers) ctx->End((*markers)[i].Get()); };
    uint32_t width, height, depth_width, depth_height;
    size_of(color, width, height);
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    color->GetDesc(&view);
    const bool hdr = view.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (width!=width_ || height!=height_ || hdr!=hdr_) restart();
    resize(width, height, hdr);
    const uint32_t mask=settings.excluded_region;
    if((mask || settings.double_exclusion) &&
       (!settings.regional || !settings.bubbles || settings.fixed_point ||
        mask>0xfff || std::popcount(mask)!=(settings.double_exclusion?2:1))) depth=nullptr;
    flat_ = !depth;
    if (!depth) {
        previous_ = {};
        if (steady_) steady_->reset();
        // The sensor history and convergence never see a tracked estimate.
        missing_ms_+=bounded(elapsed_ms,0.f,1e6f,501.f);
        if (!settings.follow || missing_ms_>500.f) restart();
        ReliefCB flat{};
        flat.size[0]=int32_t(width); flat.size[1]=int32_t(height);
        ctx->ClearState();
        mark(0);
        constexpr float zeros[4]{};
        constexpr UINT clear[4]{};
        ctx->ClearUnorderedAccessViewFloat(held_.uav.Get(),zeros);
        if (inertia && !mask && !settings.double_exclusion && inertia->track(ctx,disp_)) {
            // Same eye signs, search bounds, matte and presentation as the
            // measured pair. Use the actual new colour at every pixel.
            mark(1); mark(2);
            project(ctx,color,settings.fixed_point,markers);
            inertia->protect(ctx,eye_);
            return;
        }
        ctx->UpdateSubresource(flat_cb_.Get(),0,nullptr,&flat,0,0);
        ctx->CSSetConstantBuffers(0,1,flat_cb_.GetAddressOf());
        ctx->CSSetShaderResources(0,1,&color);
        ID3D11UnorderedAccessView* eyes[]={eye_[0].uav.Get(),eye_[1].uav.Get()};
        ctx->CSSetUnorderedAccessViews(0,2,eyes,nullptr);
        ctx->CSSetShader(flat_cs_.Get(),nullptr,0);
        ctx->ClearUnorderedAccessViewFloat(disp_.uav.Get(),zeros);
        ctx->ClearUnorderedAccessViewUint(info_.uav.Get(),clear);
        mark(1); mark(2); mark(3);
        ctx->Dispatch((width+7)/8,(height+7)/8,1);
        mark(4); mark(5);
        ctx->ClearState();
        return;
    }
    size_of(depth, depth_width, depth_height);
    if (last_layout_!=layout || last_dw_!=depth_width || last_dh_!=depth_height ||
        (missing_ms_>0 && missing_ms_+elapsed_ms>500.f)) restart();
    elapsed_ms+=missing_ms_;
    missing_ms_=0;
    last_layout_=layout;
    last_dw_=depth_width;
    last_dh_=depth_height;
    // Everything below reads the same depth: the screen plane, the surfaces and the
    // two eyes. A generated picture has no depth of its own to compare.
    if (settings.steady && original.acquired && original.id && std::isfinite(original.ms)) {
        prepare_steady();
        depth = steady_->process(ctx, depth, tracking_colour ? tracking_colour : color,
                                 layout.reversed, original.id, original.ms, mask);
    } else if (steady_) {
        steady_->reset();
    }
    D3D11_TEXTURE2D_DESC closed = {};
    if (closed_.tex) closed_.tex->GetDesc(&closed);
    if (closed.Width != depth_width || closed.Height != depth_height)
        closed_ = make_texture(device_.Get(), depth_width, depth_height, DXGI_FORMAT_R32G32_FLOAT,
                               D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);

    const float w = float(width);
    const float relief = bounded(settings.relief, 0.0f, kMaxDisparity, 0.0f);
    const float hard = bounded(settings.hard, 0.0f, kMaxDisparity, 0.0f);
    ReliefCB cb = {};
    cb.size[0] = int32_t(width);
    cb.size[1] = int32_t(height);
    cb.depth_size[0] = int32_t(depth_width);
    cb.depth_size[1] = int32_t(depth_height);
    cb.relief_px = relief * w;
    cb.plane_q0 = bounded(settings.convergence_q, 1e-6f, 1.0f, 0.025f);
    cb.closer = bounded(settings.closer, 0.1f, 10.0f, 1.0f);
    const auto share = [&](float of_ms) {
        return 1.0f - std::exp(-bounded(elapsed_ms, 0.0f, 1e6f, 0.0f) / of_ms);
    };
    cb.settle_near = share(kSettleNearMs);
    cb.settle_far = share(kSettleFarMs);
    cb.first = first_;
    first_ = !settings.follow;
    cb.hard_px = hard * w;
    cb.soft_px = bounded(settings.soft, 0.0f, hard, 0.0f) * w;
    // Never trim a projected surface to meet a deadline. Only the extra
    // support beyond the physical displacement can shrink with the matte.
    cb.matte_reach = settings.economy ? 2 : kMatteReach;
    // relief.hlsl's edge_slack(): a smaller depth's contour is that uncertain.
    const float ratio = (std::max)(float(width) / float((std::max)(depth_width, 1u)),
                                   float(height) / float((std::max)(depth_height, 1u)));
    const int32_t slack = ratio > 1.01f ? int32_t(std::ceil(ratio)) : 0;
    cb.reach = int32_t(std::ceil(0.5f * (std::max)(cb.relief_px, cb.hard_px))) +
               cb.matte_reach + slack + 2;
    cb.reversed = layout.reversed;
    const float own = layout.own_to - layout.own_from;
    cb.own_from = layout.own_from;
    cb.own_scale = std::isfinite(own) && own > 1e-4f ? 1.0f / own : 0.0f;
    cb.two_layers = settings.two_layers && !settings.fixed_point;
    cb.step_px = kStepPixels;
    // At most 768 cells along the larger axis: four pixels of a 2560 picture. A
    // single compute group can still reduce a complete row or column, even in
    // portrait layouts.
    const bool enabled = settings.bubbles && !settings.fixed_point && relief > 0 &&
                         original.id && std::isfinite(original.ms) && original.ms > 0;
    bool update = false;
    cb.options = mask | (settings.regional ? 4096u : 0u);
    double tau = settings.regional ? 74.0 : 95.0;
    cb.sharing=.421875f;
    const auto* packet=settings.regional ? settings.surfaces : nullptr;
    if(packet) {
        const auto& t=packet->tag;
        if(t.picture!=original.id || !t.stamp || !t.token || !t.generation ||
           t.width!=width || t.height!=height || t.dw!=depth_width || t.dh!=depth_height ||
           t.reversed!=unsigned(layout.reversed))packet=nullptr;
    }
    if (enabled) {
        const uint32_t pitch = (std::max(width,height)+kCells-1)/kCells;
        allocate_bubbles((width+pitch-1)/pitch,(height+pitch-1)/pitch);
        cb.grid[0] = int32_t(grid_width_);
        cb.grid[1] = int32_t(grid_height_);
        cb.pitch = int32_t(pitch);
        const bool same = previous_.source == original.source;
        const bool repeat = same && original.id == previous_.id && original.ms == previous_.ms;
        update = !repeat && original.acquired;
        cb.regulate = update || repeat;
        if(update)experiment_=packet?packet->lab.config:BubbleConfig{};
        if(cb.regulate && settings.regional && experiment_.enabled()) {
            using C=BubbleConfig;
            tau=experiment_.value[C::Inertia];
            cb.sharing=.421875f*(experiment_.value[C::Sharing]*.01f);
            cb.split=experiment_.value[C::Split]*.001f;
            cb.relief_px*=experiment_.value[C::Power]*.01f;
        }
        if (update)
            scanner_damping_=settings.regional ? bounded(settings.scanner_damping,0.f,1.f,0.f) : 0.f;
        if (settings.regional && cb.regulate) cb.damping=scanner_damping_;
        const double gap = original.ms - previous_.ms;
        cb.has_previous = same && previous_.id && original.id > previous_.id && gap > 0 && gap <= 150;
        cb.acquire = cb.has_previous ? float(-std::expm1(-gap/tau)) : 0.f;
        if (update && !cb.has_previous) start_ms_ = original.ms;
        // A whole connected wall may cross both the rejected patch and
        // the trusted background. A returning patch must earn its own
        // strength. Store times only, never any previous view or depth.
        if (update) {
            if (!settings.regional || !cb.has_previous) {
                returned_ms_.fill(0);
                previous_mask_=0;
            }
            for (unsigned k=0;k<12;++k) {
                const auto bit=1u<<k;
                if (mask&bit) returned_ms_[k]=0;
                else if (previous_mask_&bit) returned_ms_[k]=original.ms;
            }
            previous_mask_=mask;
        }
        if (settings.regional && cb.regulate) for (unsigned k=0;k<12;++k) {
            if (!returned_ms_[k]) continue;
            const double elapsed=original.ms-returned_ms_[k];
            // At 8 time constants the remaining gain difference is <0.034%.
            if (elapsed>=8*tau) continue;
            const double u=-std::expm1(-elapsed/tau);
            cb.return_limit[k]=float(.45+.55*u*(.20+.80*u));
            cb.options|=1u<<(14+k);
        }
        cb.ceiling = cb.regulate ? float(-std::expm1(-(original.ms-start_ms_)/tau)) : 0.f;
    }
    if (!cb.regulate) previous_ = {};
    if(update && packet && packet->tag.usable) {
        const auto upload=[&](const auto& patches) {
            if(!surface_hints_.tex)
                surface_hints_=make_texture(device_.Get(),SurfaceHints::cols,SurfaceHints::rows,
                    DXGI_FORMAT_R32G32B32A32_FLOAT,D3D11_BIND_SHADER_RESOURCE);
            ctx->UpdateSubresource(surface_hints_.tex.Get(),0,nullptr,patches.data(),
                                   SurfaceHints::cols*sizeof(SurfaceHints::Patch),0);
            cb.use_surfaces=1;
        };
        if(!experiment_.enabled())upload(packet->patches);
        else {
            auto patches=packet->patches;
            for(size_t i=0;i<patches.size();++i) {
                // A confidence refresh can only modulate an existing,
                // anchored current tangent. Never promote a private cell.
                auto& strength=patches[i].support;
                const auto cell=packet->lab.cells[i];
                if(strength>0 && strength<=1 && (cell&128) && (cell&127)<=100)
                    strength=(std::max)(strength,(cell&127)*.01f);
            }
            upload(patches);
        }
    }
    auto& meter=meters_[meter_write_];
    bool measure=update && settings.audit_power && !meter.id;
    if(measure) {
        constexpr UINT bytes=36*sizeof(uint32_t);
        const D3D11_BUFFER_DESC desc={bytes,D3D11_USAGE_DEFAULT,D3D11_BIND_UNORDERED_ACCESS,
                                     0,D3D11_RESOURCE_MISC_BUFFER_STRUCTURED,4};
        const D3D11_BUFFER_DESC cpu={bytes,D3D11_USAGE_STAGING,0,D3D11_CPU_ACCESS_READ,0,0};
        // Failure of the diagnostic must not affect the rendered pair.
        measure=(power_ || SUCCEEDED(device_->CreateBuffer(&desc,nullptr,&power_))) &&
                (power_uav_ || SUCCEEDED(device_->CreateUnorderedAccessView(power_.Get(),nullptr,&power_uav_))) &&
                (meter.cpu || SUCCEEDED(device_->CreateBuffer(&cpu,nullptr,&meter.cpu)));
        if(measure)cb.options|=8192u;
    }
    for (int i = 0; i < 2; ++i) {
        cb.eye_sign = i == 0 ? 1.0f : -1.0f;
        ctx->UpdateSubresource(cb_[i].Get(), 0, nullptr, &cb, 0, 0);
        relief_px_ = cb.relief_px;
    }

    UINT gx = (depth_width + 7) / 8, gy = (depth_height + 7) / 8;
    const auto pass = [&](ID3D11ComputeShader* shader,
                          std::initializer_list<ID3D11ShaderResourceView*> in,
                          std::initializer_list<ID3D11UnorderedAccessView*> out) {
        ID3D11UnorderedAccessView* const no_uav[4] = {};
        ID3D11ShaderResourceView* const no_srv[5] = {};
        ctx->CSSetUnorderedAccessViews(0, 4, no_uav, nullptr);
        ctx->CSSetShaderResources(0, 5, no_srv);
        ctx->CSSetShaderResources(0, UINT(in.size()), in.begin());
        ctx->CSSetUnorderedAccessViews(0, UINT(out.size()), out.begin(), nullptr);
        ctx->CSSetShader(shader, nullptr, 0);
        ctx->Dispatch(gx, gy, 1);
    };
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0, 1, cb_[0].GetAddressOf());
    mark(0);
    if (settings.follow) {
        const UINT whole_x = gx, whole_y = gy;
        gx = 1;
        gy = (kGauges + 63) / 64;
        pass(clear_cs_.Get(), {}, {gauges_uav_.Get()});
        gx = (depth_width + 31) / 32;
        gy = (depth_height + 31) / 32;
        pass(gauge_cs_.Get(), {depth}, {gauges_uav_.Get()});
        gx = gy = 1;
        pass(aim_cs_.Get(), {gauges_srv_.Get()}, {plane_uav_.Get()});
        gx = whole_x;
        gy = whole_y;
    } else {
        ctx->UpdateSubresource(plane_.Get(), 0, nullptr, &cb.plane_q0, 0, 0);
    }
    if (update) {
        const auto next = current_^1u;
        gx = (grid_width_+7)/8;
        gy = (grid_height_+7)/8;
        pass(sample_cs_.Get(), {depth,tracking_colour ? tracking_colour : color}, {samples_[next].uav.Get()});
        if (cb.has_previous)
            pass(match_cs_.Get(), {samples_[next].srv.Get(),samples_[current_].srv.Get()},
                 {matches_.uav.Get()});
        pass(track_cs_.Get(), {matches_.srv.Get(),tracks_[current_].srv.Get(),
                               samples_[next].srv.Get(),samples_[current_].srv.Get()},
             {tracks_[next].uav.Get()});
        gx = grid_height_;
        gy = 1;
        pass(rows_cs_.Get(), {samples_[next].srv.Get(),tracks_[next].srv.Get(),plane_srv_.Get(),
             cb.use_surfaces ? surface_hints_.srv.Get() : nullptr}, {rows_.uav.Get()});
        gx = grid_width_;
        pass(columns_cs_.Get(), {samples_[next].srv.Get(),rows_.srv.Get(),plane_srv_.Get()}, {support_.uav.Get()});
        current_ = next;
        previous_ = original;
        gx = (depth_width+7)/8;
        gy = (depth_height+7)/8;
    }
    pass(close_cs_.Get(), {depth, plane_srv_.Get()}, {closed_.uav.Get()});
    gx = (width + 7) / 8;
    gy = (height + 7) / 8;
    mark(1);
    if(measure) {
        const UINT zeros[4]={};
        ctx->ClearUnorderedAccessViewUint(power_uav_.Get(),zeros);
    }
    pass(disparity_cs_.Get(), {closed_.srv.Get(), cb.regulate ? plane_srv_.Get() : nullptr,
          cb.regulate ? samples_[current_].srv.Get() : nullptr, cb.regulate ? support_.srv.Get() : nullptr,
          (width!=depth_width || height!=depth_height) ? color : nullptr},
         {disp_.uav.Get(), held_.uav.Get(), measure ? power_uav_.Get() : nullptr});
    if(measure) {
        ID3D11UnorderedAccessView* null_view=nullptr;
        ctx->CSSetUnorderedAccessViews(2,1,&null_view,nullptr);
        ctx->CopyResource(meter.cpu.Get(),power_.Get());
        meter.id=original.id;
        meter.excluded=mask;
        meter_write_=(meter_write_+1)%meters_.size();
    }
    if (inertia && !mask && !settings.double_exclusion) inertia->save(ctx,color,disp_);
    mark(2);
    project(ctx,color,settings.fixed_point,markers);
}

void ReliefRenderer::project(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* color,
                             bool fixed_point, const Markers* markers) {
    const auto mark=[&](size_t i) { if (markers) ctx->End((*markers)[i].Get()); };
    const UINT gx=(width_+7)/8, gy=(height_+7)/8;
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0,1,cb_[0].GetAddressOf());
    ID3D11ShaderResourceView* inputs[]={disp_.srv.Get(),color};
    ID3D11UnorderedAccessView* layers[]={near_.uav.Get(),own_.uav.Get(),info_.uav.Get(),lent_.uav.Get()};
    ctx->CSSetShaderResources(0,2,inputs);
    ctx->CSSetUnorderedAccessViews(0,4,layers,nullptr);
    ctx->CSSetShader(matte_cs_.Get(),nullptr,0);
    ctx->Dispatch(gx,gy,1);
    mark(3);
    ID3D11UnorderedAccessView* const empty[4]={};
    ctx->CSSetUnorderedAccessViews(0,4,empty,nullptr);
    ID3D11ShaderResourceView* view[]={disp_.srv.Get(),info_.srv.Get(),near_.srv.Get(),own_.srv.Get(),
                                     lent_.srv.Get()};
    ctx->CSSetShaderResources(0,5,view);
    for (int i = 0; i < 2; ++i) {
        ctx->CSSetShader(fixed_point ? fixed_cs_.Get() : eye_cs_.Get(),nullptr,0);
        ctx->CSSetConstantBuffers(0, 1, cb_[i].GetAddressOf());
        ID3D11UnorderedAccessView* outputs[]={eye_[i].uav.Get(),openings_.uav.Get()};
        ctx->CSSetUnorderedAccessViews(0,fixed_point?1:2,outputs,nullptr);
        ctx->Dispatch(gx,gy,1);
        if (!fixed_point) {
            // Reuse the same scratch plane for both eyes. No readback,
            // cross-eye sampling or dependency on the previous picture.
            ctx->CSSetUnorderedAccessViews(1,1,empty,nullptr);
            ctx->CSSetShaderResources(5,1,openings_.srv.GetAddressOf());
            ctx->CSSetShader(openings_cs_.Get(),nullptr,0);
            ctx->Dispatch(gx,gy,1);
            ID3D11ShaderResourceView* none=nullptr;
            ctx->CSSetShaderResources(5,1,&none);
        }
        mark(4+i);
    }
    ctx->ClearState();
}

}  // namespace sj3d
