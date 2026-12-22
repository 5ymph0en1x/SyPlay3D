#include "relief/embedded_hud.h"
#include <algorithm>
#include <vector>

namespace sj3d {
namespace {

struct Params {
    UINT width, height, zw, zh, radius, reversed, first, count, blind, tick, hdr, text_enabled;
};
static_assert(sizeof(Params)==48);

D3D11_TEXTURE2D_DESC shape(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    view->GetResource(&resource);
    check(resource.As(&texture),"embedded HUD texture");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    return desc;
}

}  // namespace

EmbeddedHud::EmbeddedHud(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device), guide_cs_(shaders.compute(device,"embedded_hud.hlsl","Guide")),
      scan_(shaders.compute(device,"embedded_hud.hlsl","Scan")),
      regions_(shaders.compute(device,"embedded_hud.hlsl","Regions")),
      join_(shaders.compute(device,"embedded_hud.hlsl","Join")),
      remove_(shaders.compute(device,"embedded_hud.hlsl","Remove")),
      restore_(shaders.compute(device,"embedded_hud.hlsl","Restore")),
      compare_(shaders.compute(device,"embedded_hud.hlsl","Compare")),
      learn_(shaders.compute(device,"embedded_hud.hlsl","Learn")),
      gather_(shaders.compute(device,"embedded_hud.hlsl","Gather")),
      shape_(shaders.compute(device,"embedded_hud.hlsl","Shape")) {
    const D3D11_BUFFER_DESC cb{sizeof(Params),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    check(device->CreateBuffer(&cb,nullptr,&params_),"embedded HUD constants");
    count_=make_texture(device,4,1,DXGI_FORMAT_R32_UINT,D3D11_BIND_UNORDERED_ACCESS);
    D3D11_TEXTURE2D_DESC desc{};
    count_.tex->GetDesc(&desc);
    desc.BindFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(device->CreateTexture2D(&desc,nullptr,&staging_),"embedded HUD diagnostic");
}

void EmbeddedHud::set_text_assist(bool enable,const ShaderLibrary& shaders,bool windows) {
    if (text_enabled_==enable) return;
    text_enabled_=enable;
    pending_=false;
    text_count_=0;
    text_error_.clear();
    if (text_) text_->reset();
    if (enable && !text_) {
        try { text_=std::make_unique<HudText>(device_.Get(),shaders,windows); }
        catch (const std::exception& e) { text_error_=e.what(); }
    }
}

std::string EmbeddedHud::text_status() const {
    if (!text_enabled_) return "off";
    if (!text_error_.empty()) return "unavailable ("+text_error_+")";
    if (width_>4096 || height_>4096) return "resolution above limit";
    return text_->status();
}

void EmbeddedHud::fit(ID3D11ShaderResourceView* whole, uint64_t id) {
    const auto c=shape(whole);
    if (id<id_) reset();
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    whole->GetDesc(&view);
    const bool hdr = view.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (width_==c.Width && height_==c.Height && hdr_==hdr) return;
    hdr_ = hdr;
    reset();
    const UINT gx=(c.Width+7)/8, gy=(c.Height+7)/8;
    constexpr UINT bind=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    guide_=hdr ? make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R8G8B8A8_UNORM,bind) : Texture{};
    for (auto& t : evidence_)
        t=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32G32B32A32_UINT,bind);
    region_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R8_UINT,bind);
    labels_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32_UINT,bind);
    positions_=make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R32_UINT,bind);
    scene_=make_texture(device_.Get(),c.Width,c.Height,hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM,bind);
    ink_=make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R32_UINT,bind);
    behind_=make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R32_UINT,bind);
    solid_=make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R8_UINT,bind);
    anchors_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32_UINT,bind);
    shift_=make_texture(device_.Get(),4,1,DXGI_FORMAT_R32_UINT,bind);
    for (auto& t : map_) t=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32_UINT,bind);
    if (!loaded_) loaded_.emplace();        // an empty one: nothing is known yet
    D3D11_TEXTURE2D_DESC copy{};
    map_[0].tex->GetDesc(&copy);
    copy.BindFlags=0;
    copy.Usage=D3D11_USAGE_STAGING;
    copy.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    map_copy_.Reset();
    check(device_->CreateTexture2D(&copy,nullptr,&map_copy_),"HUD map copy");
    copying_=false;
    near_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R8_UINT,bind);
    width_=c.Width;
    height_=c.Height;
}

void EmbeddedHud::pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* cs, UINT x, UINT y,
                       std::initializer_list<ID3D11ShaderResourceView*> inputs,
                       std::initializer_list<ID3D11UnorderedAccessView*> outputs) {
    ctx->CSSetShader(cs,nullptr,0);
    ctx->CSSetShaderResources(0,UINT(inputs.size()),inputs.begin());
    ctx->CSSetUnorderedAccessViews(0,UINT(outputs.size()),outputs.begin(),nullptr);
    ctx->Dispatch(x,y,1);
    ID3D11UnorderedAccessView* none[8]{};
    ID3D11ShaderResourceView* nothing[8]{};
    ctx->CSSetUnorderedAccessViews(0,8,none,nullptr);
    ctx->CSSetShaderResources(0,8,nothing);
}

ID3D11ShaderResourceView* EmbeddedHud::scan(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                                            ID3D11ShaderResourceView* depth) {
    if (loaded_) {
        const UINT gx=(width_+7)/8, gy=(height_+7)/8;
        std::vector<UINT> tiles(size_t(gx)*gy);
        for (UINT y=0;y<gy;++y) for (UINT x=0;x<gx;++x) {
            const auto n=cell(x,y);
            tiles[size_t(y)*gx+x]=loaded_->trust[n] | (UINT(loaded_->ink[n])<<8);
        }
        for (auto& t : map_) ctx->UpdateSubresource(t.tex.Get(),0,nullptr,tiles.data(),gx*4,0);
        loaded_.reset();
    }
    const Params params{width_,height_,zw_,zh_,std::clamp((height_+120)/240,2u,9u),
                        reversed_,!known_,!pending_,depth==nullptr,tick_++,hdr_,
                        text_enabled_ && text_ && text_error_.empty() && width_<=4096 && height_<=4096};
    ctx->UpdateSubresource(params_.Get(),0,nullptr,&params,0,0);
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0,1,params_.GetAddressOf());
    if (hdr_) {
        pass(ctx,guide_cs_.Get(),(width_+7)/8,(height_+7)/8,{whole},{guide_.uav.Get()});
        whole=guide_.srv.Get();
    }
    pass(ctx,scan_.Get(),(width_+7)/8,(height_+7)/8,{whole,depth,evidence_[previous_].srv.Get()},
         {evidence_[1-previous_].uav.Get(),nullptr,positions_.uav.Get()});
    previous_=1-previous_;
    const UINT none[4]{};
    ctx->ClearUnorderedAccessViewUint(shift_.uav.Get(),none);
    if (depth && known_)
        pass(ctx,compare_.Get(),(width_+63)/64,(height_+63)/64,
             {whole,depth,behind_.srv.Get(),ink_.srv.Get()},{shift_.uav.Get()});
    pass(ctx,learn_.Get(),(width_+7)/8,(height_+7)/8,
         {whole,depth,nullptr,nullptr,shift_.srv.Get(),positions_.srv.Get(),nullptr,map_[mapped_].srv.Get()},
         {ink_.uav.Get(),behind_.uav.Get(),anchors_.uav.Get()});
    known_=true;
    return whole;
}

void EmbeddedHud::observe(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole, uint64_t id) {
    if (!whole) return;
    fit(whole,id);
    if (known_ && id==id_) return;
    if (text_) text_->reset();
    scan(ctx,whole,nullptr);
    ctx->ClearState();
    id_=id;
    ready_=false;
}

ID3D11ShaderResourceView* EmbeddedHud::separate(ID3D11DeviceContext* ctx,
        ID3D11ShaderResourceView* whole, ID3D11ShaderResourceView* depth, bool reversed, uint64_t id) {
    if (!whole || !depth) { reset(); return whole; }
    const auto z=shape(depth);
    fit(whole,id);
    if (zw_ && (reversed_!=reversed || zw_!=z.Width || zh_!=z.Height)) reset();
    if (ready_ && id==id_) return scene_.srv.Get();   // delayed original or repaint
    zw_=z.Width;
    zh_=z.Height;
    reversed_=reversed;
    const UINT gx=(width_+7)/8, gy=(height_+7)/8;
    auto* guide=scan(ctx,whole,depth);
    ID3D11ShaderResourceView* textMask=nullptr;
    if (text_enabled_ && text_ && text_error_.empty()) {
        try {
            textMask=text_->update(ctx,width_,height_,guide,depth,behind_.srv.Get(),positions_.srv.Get());
        } catch (const std::exception& e) {
            text_error_=e.what();
            text_->reset();
        }
    }
    auto* evidence=evidence_[previous_].srv.Get();
    pass(ctx,regions_.Get(),(gx+7)/8,(gy+7)/8,{guide,depth,evidence},{region_.uav.Get()});
    pass(ctx,join_.Get(),(gx+7)/8,(gy+7)/8,{guide,depth,evidence,region_.srv.Get()},{labels_.uav.Get()});
    ID3D11ShaderResourceView* const none=nullptr;
    pass(ctx,gather_.Get(),(gx+7)/8,(gy+7)/8,{none,none,none,anchors_.srv.Get()},{near_.uav.Get(),shift_.uav.Get()});
    pass(ctx,shape_.Get(),gx,gy,{guide,depth,behind_.srv.Get(),anchors_.srv.Get(),near_.srv.Get(),
         shift_.srv.Get(),textMask,map_[mapped_].srv.Get()},{solid_.uav.Get(),map_[1-mapped_].uav.Get()});
    mapped_=1-mapped_;
    if (!pending_) {
        const UINT zero[4]{};
        ctx->ClearUnorderedAccessViewUint(count_.uav.Get(),zero);
    }
    pass(ctx,remove_.Get(),gx,gy,{guide,depth,evidence,labels_.srv.Get(),none,positions_.srv.Get(),solid_.srv.Get(),whole},
         {scene_.uav.Get(),count_.uav.Get()});
    ctx->ClearState();
    if (!pending_) {
        ctx->CopyResource(staging_.Get(),count_.tex.Get());
        sample_id_=id;
        pending_=true;
    }
    id_=id;
    ready_=true;
    return scene_.srv.Get();
}

void EmbeddedHud::restore(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* whole,
                          const ReliefRenderer& eyes) {
    if (!ready_) return;
    ID3D11UnorderedAccessView* out[]{eyes.eye(0).uav.Get(),eyes.eye(1).uav.Get()};
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0,1,params_.GetAddressOf());
    ctx->CSSetShaderResources(0,1,&whole);
    ctx->CSSetShaderResources(4,1,scene_.srv.GetAddressOf());
    ctx->CSSetUnorderedAccessViews(0,2,out,nullptr);
    ctx->CSSetShader(restore_.Get(),nullptr,0);
    ctx->Dispatch((width_+7)/8,(height_+7)/8,1);
    ctx->ClearState();
}

std::optional<UINT> EmbeddedHud::sample(ID3D11DeviceContext* ctx) {
    if (!pending_) return {};
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(staging_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped)))
        return {};
    const UINT pixels=*static_cast<const UINT*>(mapped.pData);
    stationary_count_=static_cast<const UINT*>(mapped.pData)[1];
    solid_count_=static_cast<const UINT*>(mapped.pData)[2];
    text_count_=static_cast<const UINT*>(mapped.pData)[3];
    ctx->Unmap(staging_.Get(),0);
    pending_=false;
    return pixels;
}

size_t EmbeddedHud::cell(UINT x, UINT y) const {
    const UINT u=std::min((8*x+4)*HudMap::width/width_,HudMap::width-1);
    const UINT v=std::min((8*y+4)*HudMap::height/height_,HudMap::height-1);
    return size_t(v)*HudMap::width+u;
}

void EmbeddedHud::load_map(const HudMap& map) { loaded_=map; }

std::optional<HudMap> EmbeddedHud::take_map(ID3D11DeviceContext* ctx) {
    if (!width_ || loaded_) return {};
    if (!copying_) {
        ctx->CopyResource(map_copy_.Get(),map_[mapped_].tex.Get());
        copying_=true;
        return {};
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(map_copy_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped))) return {};
    HudMap map;
    for (UINT y=0;y<(height_+7)/8;++y) {
        const auto* row=reinterpret_cast<const UINT*>(static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch);
        for (UINT x=0;x<(width_+7)/8;++x) {
            const auto n=cell(x,y);
            const auto trust=uint8_t(row[x]&255);
            if (trust<=map.trust[n]) continue;
            map.trust[n]=trust;
            map.ink[n]=uint16_t((row[x]>>8)&65535);
        }
    }
    ctx->Unmap(map_copy_.Get(),0);
    copying_=false;
    return map;
}

}  // namespace sj3d
