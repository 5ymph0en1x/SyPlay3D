#include "relief/embedded_hud.h"
#include <algorithm>

namespace sj3d {
namespace {

struct Params {
    UINT width, height, zw, zh, radius, reversed, first, count;
};
static_assert(sizeof(Params)==32);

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
    : device_(device), scan_(shaders.compute(device,"embedded_hud.hlsl","Scan")),
      regions_(shaders.compute(device,"embedded_hud.hlsl","Regions")),
      join_(shaders.compute(device,"embedded_hud.hlsl","Join")),
      remove_(shaders.compute(device,"embedded_hud.hlsl","Remove")),
      restore_(shaders.compute(device,"embedded_hud.hlsl","Restore")) {
    const D3D11_BUFFER_DESC cb{sizeof(Params),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    check(device->CreateBuffer(&cb,nullptr,&params_),"embedded HUD constants");
    count_=make_texture(device,2,1,DXGI_FORMAT_R32_UINT,D3D11_BIND_UNORDERED_ACCESS);
    D3D11_TEXTURE2D_DESC desc{};
    count_.tex->GetDesc(&desc);
    desc.BindFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    check(device->CreateTexture2D(&desc,nullptr,&staging_),"embedded HUD diagnostic");
}

ID3D11ShaderResourceView* EmbeddedHud::separate(ID3D11DeviceContext* ctx,
        ID3D11ShaderResourceView* whole, ID3D11ShaderResourceView* depth, bool reversed, uint64_t id) {
    if (!whole || !depth) { reset(); return whole; }
    const auto c=shape(whole), z=shape(depth);
    const UINT gx=(c.Width+7)/8, gy=(c.Height+7)/8;
    if (width_!=c.Width || height_!=c.Height) {
        reset();
        constexpr UINT bind=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        for (auto& t : evidence_)
            t=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32G32B32A32_UINT,bind);
        region_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R8_UINT,bind);
        labels_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32_UINT,bind);
        positions_=make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R32_UINT,bind);
        scene_=make_texture(device_.Get(),c.Width,c.Height,DXGI_FORMAT_R8G8B8A8_UNORM,bind);
        width_=c.Width;
        height_=c.Height;
    }
    if (zw_!=z.Width || zh_!=z.Height || reversed_!=reversed || id<id_) reset();
    if (ready_ && id==id_) return scene_.srv.Get();   // delayed original or repaint
    zw_=z.Width;
    zh_=z.Height;
    reversed_=reversed;
    const Params params{width_,height_,zw_,zh_,std::clamp((height_+120)/240,2u,9u),
                        reversed,!ready_,!pending_};
    ctx->UpdateSubresource(params_.Get(),0,nullptr,&params,0,0);
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0,1,params_.GetAddressOf());
    const auto pass=[&](ID3D11ComputeShader* cs,UINT x,UINT y,ID3D11UnorderedAccessView* output,
                        ID3D11ShaderResourceView* regions=nullptr) {
        ID3D11ShaderResourceView* inputs[]{whole,depth,evidence_[previous_].srv.Get(),regions};
        ID3D11UnorderedAccessView* outputs[]{output,count_.uav.Get(),
            cs==scan_.Get() ? positions_.uav.Get() : nullptr};
        ctx->CSSetShader(cs,nullptr,0);
        ctx->CSSetShaderResources(0,4,inputs);
        if (cs==remove_.Get()) ctx->CSSetShaderResources(5,1,positions_.srv.GetAddressOf());
        ctx->CSSetUnorderedAccessViews(0,3,outputs,nullptr);
        ctx->Dispatch(x,y,1);
        ID3D11UnorderedAccessView* none[3]{};
        ctx->CSSetUnorderedAccessViews(0,3,none,nullptr);
    };
    pass(scan_.Get(),gx,gy,evidence_[1-previous_].uav.Get());
    previous_=1-previous_;
    pass(regions_.Get(),(gx+7)/8,(gy+7)/8,region_.uav.Get());
    pass(join_.Get(),(gx+7)/8,(gy+7)/8,labels_.uav.Get(),region_.srv.Get());
    if (!pending_) {
        const UINT zero[4]{};
        ctx->ClearUnorderedAccessViewUint(count_.uav.Get(),zero);
    }
    pass(remove_.Get(),gx,gy,scene_.uav.Get(),labels_.srv.Get());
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
    ctx->Unmap(staging_.Get(),0);
    pending_=false;
    return pixels;
}

}  // namespace sj3d
