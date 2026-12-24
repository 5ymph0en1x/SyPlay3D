#include "relief/markers.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sj3d {
namespace {

struct MarkersCB {      // mirrors shaders/markers.hlsl
    int32_t grid[2], cell, reach;
    float min_ink, move_px, shown_step;
    int32_t at_once;
    float scene_relief_px;
    int32_t no_depth, tiles[2];
    float elapsed_ms, unused[3];
};
static_assert(sizeof(MarkersCB) == 64);

constexpr UINT kStats = 8;      // numbers kept for each island
constexpr UINT kBins = 128;     // of disparity under each record
constexpr UINT kPoints = 64 * 36;
constexpr int kLinks = 8;       // rounds of naming: see CS_MarkerLink
constexpr float kShownMs = 150.0f;

}  // namespace

InterfaceMarkers::InterfaceMarkers(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device),
      cells_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerCells")),
      link_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerLink")),
      sizes_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerSizes")),
      free_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerFree")),
      votes_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerVotes")),
      view_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerView")),
      keep_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerKeep")),
      follow_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerFollow")),
      probe_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerProbe")),
      depth_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerDepth")),
      mask_cs_(shaders.compute(device, "markers.hlsl", "CS_MarkerMask")) {
    const D3D11_BUFFER_DESC constants = {sizeof(MarkersCB), D3D11_USAGE_DEFAULT,
                                         D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    check(device->CreateBuffer(&constants, nullptr, &cb_), "marker constants");
    D3D11_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler, &smooth_), "marker sampler");
    const auto list = [&](UINT stride, UINT count, ComPtr<ID3D11Buffer>& buffer,
                          ComPtr<ID3D11UnorderedAccessView>& uav,
                          ComPtr<ID3D11ShaderResourceView>& srv) {
        const D3D11_BUFFER_DESC d = {
            stride * count, D3D11_USAGE_DEFAULT,
            D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0,
            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, stride};
        check(device->CreateBuffer(&d, nullptr, &buffer), "marker list");
        check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &uav), "marker list");
        check(device->CreateShaderResourceView(buffer.Get(), nullptr, &srv), "marker list");
    };
    for (auto& t : tracks_) list(sizeof(Marker), kMarkers, t.buffer, t.uav, t.srv);
    list(4, kState, state_, state_uav_, state_srv_);
    list(4, kMarkers * kBins, bins_.buffer, bins_.uav, bins_.srv);
    list(4, kPoints, now_.buffer, now_.uav, now_.srv);
    list(4, kPoints, kept_.buffer, kept_.uav, kept_.srv);
    list(4, 1, changed_.buffer, changed_.uav, changed_.srv);
    D3D11_BUFFER_DESC cpu = {};
    state_->GetDesc(&cpu);
    cpu.Usage = D3D11_USAGE_STAGING;
    cpu.BindFlags = cpu.MiscFlags = 0;
    cpu.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto& copy : copies_)
        check(device->CreateBuffer(&cpu, nullptr, &copy.cpu), "marker counts");
}

void InterfaceMarkers::resize(uint32_t width, uint32_t height) {
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    cell_ = (height + 179) / 180;
    grid_x_ = (width + cell_ - 1) / cell_;
    grid_y_ = (height + cell_ - 1) / cell_;
    constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    kinds_ = make_texture(device_.Get(), width, height, DXGI_FORMAT_R8_UNORM, bind);
    cells_ = make_texture(device_.Get(), grid_x_, grid_y_, DXGI_FORMAT_R32G32B32A32_UINT, bind);
    labels_ = make_texture(device_.Get(), grid_x_, grid_y_, DXGI_FORMAT_R32_UINT, bind);
    const auto list = [&](UINT count, List& out) {
        const D3D11_BUFFER_DESC d = {
            4 * count, D3D11_USAGE_DEFAULT,
            D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE, 0,
            D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
        out = {};
        check(device_->CreateBuffer(&d, nullptr, &out.buffer), "marker list");
        check(device_->CreateUnorderedAccessView(out.buffer.Get(), nullptr, &out.uav), "marker list");
        check(device_->CreateShaderResourceView(out.buffer.Get(), nullptr, &out.srv), "marker list");
    };
    list(kStats * grid_x_ * grid_y_, stats_);
    list(((grid_x_ + 3) / 4) * ((grid_y_ + 3) / 4), votes_);
}

void InterfaceMarkers::pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* shader,
                            std::initializer_list<In> in,
                            std::initializer_list<ID3D11UnorderedAccessView*> out, UINT gx,
                            UINT gy, UINT gz) {
    // What one pass wrote the next one reads: nothing may stay bound both ways.
    ID3D11UnorderedAccessView* const no_uav[4] = {};
    ID3D11ShaderResourceView* const no_srv[19] = {};
    ctx->CSSetUnorderedAccessViews(0, 4, no_uav, nullptr);
    ctx->CSSetShaderResources(0, 19, no_srv);
    for (const auto& i : in) ctx->CSSetShaderResources(i.slot, 1, &i.view);
    ctx->CSSetUnorderedAccessViews(1, UINT(out.size()), out.begin(), nullptr);
    ctx->CSSetShader(shader, nullptr, 0);
    ctx->Dispatch(gx, gy, gz);
}

void InterfaceMarkers::follow(ID3D11DeviceContext* ctx, uint32_t width, uint32_t height,
                              const Inputs& in) {
    resize(width, height);
    const UINT tiles_x = (grid_x_ + 3) / 4, tiles_y = (grid_y_ + 3) / 4;
    const float h = float(height);
    MarkersCB cb = {};
    cb.grid[0] = int32_t(grid_x_);
    cb.grid[1] = int32_t(grid_y_);
    cb.cell = int32_t(cell_);
    cb.reach = 1;
    cb.min_ink = 24.0f * (h / 1440.0f) * (h / 1440.0f);
    cb.move_px = 0.002f * h;
    cb.elapsed_ms = (std::max)(in.elapsed_ms, 0.0f);
    cb.shown_step = cb.elapsed_ms / kShownMs;
    cb.at_once = in.at_once;
    cb.scene_relief_px = in.relief->relief_px();
    cb.no_depth = in.relief->flat() || !in.relief->closed().srv;
    cb.tiles[0] = int32_t(tiles_x);
    cb.tiles[1] = int32_t(tiles_y);
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    ID3D11Buffer* const constants[2] = {in.constants, cb_.Get()};
    ctx->CSSetConstantBuffers(0, 2, constants);
    ctx->CSSetSamplers(0, 1, smooth_.GetAddressOf());

    const UINT zero[4] = {};
    const UINT cx = (grid_x_ + 7) / 8, cy = (grid_y_ + 7) / 8;
    const auto name = [&] {
        for (int i = 0; i < kLinks; ++i)
            pass(ctx, link_cs_.Get(), {}, {nullptr, labels_.uav.Get()}, cx, cy);
        ctx->ClearUnorderedAccessViewUint(stats_.uav.Get(), zero);
        pass(ctx, sizes_cs_.Get(), {{6, cells_.srv.Get()}, {7, labels_.srv.Get()}},
             {stats_.uav.Get()}, cx, cy);
    };
    // Pieces: cells that touch.
    pass(ctx, cells_cs_.Get(), {{1, in.alone}, {2, in.sight}, {5, in.solid}},
         {cells_.uav.Get(), labels_.uav.Get()}, cx, cy);
    name();
    pass(ctx, free_cs_.Get(), {{8, stats_.srv.Get()}}, {nullptr, labels_.uav.Get()}, cx, cy);
    // Groups: a symbol and its caption, a sixtieth of the height apart at most.
    cb.reach = 3;
    ctx->UpdateSubresource(cb_.Get(), 0, nullptr, &cb, 0, 0);
    name();
    pass(ctx, votes_cs_.Get(), {{7, labels_.srv.Get()}, {8, stats_.srv.Get()}},
         {votes_.uav.Get()}, (tiles_x + 7) / 8, (tiles_y + 7) / 8);

    ctx->ClearUnorderedAccessViewUint(changed_.uav.Get(), zero);
    pass(ctx, view_cs_.Get(),
         {{13, cb.no_depth ? nullptr : in.relief->closed().srv.Get()},
          {14, in.relief->plane_view()}, {15, kept_.srv.Get()}},
         {now_.uav.Get(), changed_.uav.Get()}, 1, 36);
    pass(ctx, keep_cs_.Get(), {{16, changed_.srv.Get()}, {17, now_.srv.Get()}},
         {kept_.uav.Get(), state_uav_.Get()}, 1, 36);

    const auto& before = tracks_[current_];
    current_ ^= 1;
    const auto& tracks = tracks_[current_];
    pass(ctx, follow_cs_.Get(),
         {{6, cells_.srv.Get()}, {8, stats_.srv.Get()}, {9, votes_.srv.Get()}, {18, before.srv.Get()}},
         {tracks.uav.Get(), state_uav_.Get()}, 1, 1);
    ctx->ClearUnorderedAccessViewUint(bins_.uav.Get(), zero);
    // The largest box, read one pixel in four each way.
    const auto probes = [&](float share) {
        return (std::max)(8u, UINT(std::ceil((share * h + float(cell_)) / 32.0f)));
    };
    pass(ctx, probe_cs_.Get(),
         {{1, in.relief->disparity().srv.Get()}, {3, in.relief->held().srv.Get()},
          {10, tracks.srv.Get()}},
         {bins_.uav.Get()}, probes(0.16f), probes(0.12f), kMarkers);
    pass(ctx, depth_cs_.Get(), {{12, bins_.srv.Get()}}, {tracks.uav.Get()}, 1, 1);
    pass(ctx, mask_cs_.Get(),
         {{0, in.layer}, {2, in.sight}, {6, cells_.srv.Get()}, {7, labels_.srv.Get()},
          {10, tracks.srv.Get()}, {11, state_srv_.Get()}},
         {kinds_.uav.Get()}, (width + 7) / 8, (height + 7) / 8);
    ID3D11UnorderedAccessView* const no_uav[4] = {};
    ID3D11ShaderResourceView* const no_srv[19] = {};
    ctx->CSSetUnorderedAccessViews(0, 4, no_uav, nullptr);
    ctx->CSSetShaderResources(0, 19, no_srv);

    auto& copy = copies_[copy_write_];
    copy_write_ = (copy_write_ + 1) % copies_.size();
    ctx->CopyResource(copy.cpu.Get(), state_.Get());
    copy.picture = ++picture_;
    copy.pending = true;
}

bool InterfaceMarkers::read(ID3D11DeviceContext* ctx, MarkerCounts& out) {
    bool got = false;
    uint64_t newest = 0;
    for (auto& copy : copies_) {
        if (!copy.pending) continue;
        D3D11_MAPPED_SUBRESOURCE map = {};
        if (FAILED(ctx->Map(copy.cpu.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &map)))
            continue;
        if (copy.picture >= newest) {
            const auto* n = static_cast<const uint32_t*>(map.pData);
            out = {n[6], n[5], n[3], n[1]};
            newest = copy.picture;
            got = true;
        }
        ctx->Unmap(copy.cpu.Get(), 0);
        copy.pending = false;
    }
    return got;
}

std::string InterfaceMarkers::said(const MarkerCounts& c) {
    char line[160];
    std::snprintf(line, sizeof line,
                  "Bubbles: %u in the scene, %u on the sheet, %u sent back, the view changed %u times",
                  c.scene, c.sheet, c.returned, c.views);
    return line;
}

}  // namespace sj3d
