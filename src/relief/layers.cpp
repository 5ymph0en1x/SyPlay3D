#include "relief/layers.h"
#include <chrono>
#include <cstring>

namespace sj3d {
namespace {
D3D11_TEXTURE2D_DESC shape(ID3D11ShaderResourceView* srv) {
    ComPtr<ID3D11Resource> res;
    ComPtr<ID3D11Texture2D> t;
    srv->GetResource(&res);
    check(res.As(&t),"layer probe texture");
    D3D11_TEXTURE2D_DESC d{};
    t->GetDesc(&d);
    return d;
}
} // namespace

LayerProbe::LayerProbe(ID3D11Device* device,const ShaderLibrary& shaders)
    : device_(device), sample_(shaders.compute(device,"layers.hlsl","SampleLayers")),
      flip_(shaders.compute(device,"layers.hlsl","AlignDepth")) {
    grid_=make_texture(device,kProbeWidth,kProbeHeight,DXGI_FORMAT_R32G32B32A32_UINT,
                       D3D11_BIND_UNORDERED_ACCESS);
    D3D11_TEXTURE2D_DESC d{};
    grid_.tex->GetDesc(&d);
    d.BindFlags=0;
    d.Usage=D3D11_USAGE_STAGING;
    d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(device->CreateTexture2D(&d,nullptr,&staging_),"layer probe staging");
}

void LayerProbe::reset(LayerChoice initial) {
    ++generation_;
    pending_=false;
    next_=0;
    last_=0;
    probes_=0;
    width_=height_=0;
    history_.reset(initial);
}

std::optional<LayerAnalysis> LayerProbe::tick(ID3D11DeviceContext* ctx,
        ID3D11ShaderResourceView* whole,ID3D11ShaderResourceView* depth,
        ID3D11ShaderResourceView* extra,LayerSource source,bool reversed,bool sdr,
        uint64_t id,double now_ms) {
    if (!whole || !depth || (id==last_ && width_)) return {};
    if (id<last_) reset();
    if (!pending_ && !job_.valid() && now_ms<next_) return {};
    const auto d=shape(whole);
    if (width_ && (width_!=d.Width || height_!=d.Height || reverse_!=reversed || sdr_!=sdr))
        reset();
    std::optional<LayerAnalysis> result;
    if (job_.valid()) {
        if (job_.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return {};
        const auto analysis=job_.get();
        if (generation_==submitted_) {
            history_.observe(analysis);
            result=analysis;
        }
    }
    if (pending_) {
        D3D11_MAPPED_SUBRESOURCE map{};
        std::vector<LayerPoint> grid(kProbeWidth*kProbeHeight);
        const auto hr=ctx->Map(staging_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map);
        if (hr==DXGI_ERROR_WAS_STILL_DRAWING) return {};
        check(hr,"layer probe map");
        for (int y=0;y<kProbeHeight;++y)
            std::memcpy(&grid[y*kProbeWidth],static_cast<const uint8_t*>(map.pData)+y*map.RowPitch,
                        kProbeWidth*sizeof(LayerPoint));
        ctx->Unmap(staging_.Get(),0);
        pending_=false;
        job_=std::async(std::launch::async,[points=std::move(grid),source=source_,z=reverse_,sdr=sdr_] {
            return analyse_layers(points,source,z,sdr);
        });
    } else if (now_ms>=next_) {
        width_=d.Width; height_=d.Height;
        last_=id;
        source_=source;
        reverse_=reversed;
        sdr_=sdr;
        submitted_=generation_;
        ID3D11ShaderResourceView* in[]={whole,depth,extra ? extra : whole};
        ctx->ClearState();
        ctx->CSSetShaderResources(0,3,in);
        ctx->CSSetUnorderedAccessViews(0,1,grid_.uav.GetAddressOf(),nullptr);
        ctx->CSSetShader(sample_.Get(),nullptr,0);
        ctx->Dispatch((kProbeWidth+7)/8,(kProbeHeight+7)/8,1);
        ctx->ClearState();
        ctx->CopyResource(staging_.Get(),grid_.tex.Get());
        pending_=true;
        // Fast acquisition, periodic checks after the opening frames.
        next_=now_ms+(++probes_<10 ? 180 : 1800);
    }
    return result;
}

ID3D11ShaderResourceView* LayerProbe::orient(ID3D11DeviceContext* ctx,
                                            ID3D11ShaderResourceView* depth,bool flip) {
    if (!flip || !depth) return depth;
    const auto d=shape(depth);
    D3D11_TEXTURE2D_DESC ours{};
    if (aligned_.tex) aligned_.tex->GetDesc(&ours);
    if (ours.Width!=d.Width || ours.Height!=d.Height)
        aligned_=make_texture(device_.Get(),d.Width,d.Height,DXGI_FORMAT_R32_FLOAT,
                              D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS);
    ctx->ClearState();
    ctx->CSSetShaderResources(1,1,&depth);
    ctx->CSSetUnorderedAccessViews(0,1,aligned_.uav.GetAddressOf(),nullptr);
    ctx->CSSetShader(flip_.Get(),nullptr,0);
    ctx->Dispatch((d.Width+7)/8,(d.Height+7)/8,1);
    ctx->ClearState();
    return aligned_.srv.Get();
}
} // namespace sj3d
