#include "relief/framegen.h"

#include <cmath>

namespace sj3d {

FrameCadence::Action FrameCadence::next(uint64_t id, double time_ms, double refresh_ms) {
    const double gap = time_ms-last_time_;
    const bool consecutive = last_id_ && id==last_id_+1;
    last_id_ = id;
    last_time_ = time_ms;
    // Require two consistent intervals. At full rate even storing history
    // would be wasted bandwidth. Gaps and pauses invalidate the prediction.
    if (!consecutive || !(refresh_ms>0 && gap>=1.8*refresh_ms && gap<=100)) {
        previous_gap_ = 0;
        return Action::Skip;
    }
    const bool steady = std::abs(previous_gap_-gap) <= .25*gap;
    previous_gap_ = gap;
    return steady ? Action::Interpolate : Action::Seed;
}

namespace {
struct Params {
    uint32_t w, h, zw, zh, gx, gy, reversed, pad;
};
static_assert(sizeof(Params)==32);

D3D11_TEXTURE2D_DESC shape(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    ComPtr<ID3D11Texture2D> texture;
    view->GetResource(&resource);
    check(resource.As(&texture),"framegen input");
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    return desc;
}
}  // namespace

FrameGenerator::FrameGenerator(ID3D11Device* device,const ShaderLibrary& shaders, Backend backend)
    : device_(device), store_(shaders.compute(device,"framegen.hlsl","Store")),
      match_(backend==Backend::Nvidia ? shaders.compute(device,"framegen.hlsl","NvidiaMotion")
                                     : shaders.compute(device,"flow_reference.hlsl","Match")),
      check_cut_(shaders.compute(device,"framegen.hlsl","CheckCut")),
      synthesize_(shaders.compute(device,"framegen.hlsl","Synthesize")) {
    if (backend==Backend::Nvidia) luma_=shaders.compute(device,"framegen.hlsl","Luma");
    const D3D11_BUFFER_DESC desc{sizeof(Params),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    check(device->CreateBuffer(&desc,nullptr,&params_),"framegen constants");
}

bool FrameGenerator::push(ID3D11DeviceContext* ctx,ID3D11ShaderResourceView* scene,
                          ID3D11ShaderResourceView* z,DepthLayout layout,bool interpolate) {
    if (!scene || !z) { reset(); return false; }
    const auto c=shape(scene), d=shape(z);
    if (c.SampleDesc.Count!=1 || d.SampleDesc.Count!=1 ||
        c.ArraySize!=1 || d.ArraySize!=1 || d.Format!=DXGI_FORMAT_R32_FLOAT ||
        uint64_t(c.Width)*c.Height>4096*2304) { reset(); return false; }
    if (layout!=layout_ || zw_!=d.Width || zh_!=d.Height) reset();
    layout_=layout;
    zw_=d.Width;
    zh_=d.Height;
    const UINT gx=(c.Width+7)/8, gy=(c.Height+7)/8;
    if (w_!=c.Width || h_!=c.Height) {
        reset();
        nvidia_.reset();
        if (luma_) nvidia_=std::make_unique<NvidiaFlow>(device_.Get(),ctx,c.Width,c.Height);
        constexpr UINT bind=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        auto make=[&](DXGI_FORMAT f) { return make_texture(device_.Get(),c.Width,c.Height,f,bind); };
        previous_=make(DXGI_FORMAT_R8G8B8A8_UNORM);
        previous_z_=make(DXGI_FORMAT_R32_FLOAT);
        color_=make(DXGI_FORMAT_R8G8B8A8_UNORM);
        depth_=make(DXGI_FORMAT_R32_FLOAT);
        flow_=make_texture(device_.Get(),gx,gy,DXGI_FORMAT_R32G32B32A32_FLOAT,bind);
        cut_=make_texture(device_.Get(),1,1,DXGI_FORMAT_R32_FLOAT,bind);
        w_=c.Width;
        h_=c.Height;
    }
    const Params params{w_,h_,zw_,zh_,gx,gy,layout.reversed?1u:0u,0};
    ctx->UpdateSubresource(params_.Get(),0,nullptr,&params,0,0);
    const bool synthesize=valid_ && interpolate;
    const auto dispatch=[&](ID3D11ComputeShader* cs,UINT x,UINT y,UINT count,UINT slot,
                            ID3D11UnorderedAccessView* out,ID3D11UnorderedAccessView* second=nullptr) {
        ID3D11ShaderResourceView* inputs[]{scene,z,previous_.srv.Get(),previous_z_.srv.Get(),
                                          flow_.srv.Get(),cut_.srv.Get()};
        ID3D11UnorderedAccessView* outputs[]{out,second};
        ctx->CSSetShader(cs,nullptr,0);
        ctx->CSSetConstantBuffers(0,1,params_.GetAddressOf());
        ctx->CSSetShaderResources(0,count,inputs);
        if (nvidia_ && cs==match_.Get()) {
            ID3D11ShaderResourceView* vectors[]{nvidia_->vectors(0),nvidia_->vectors(1)};
            ctx->CSSetShaderResources(6,2,vectors);
        }
        ctx->CSSetUnorderedAccessViews(slot,second?2:1,outputs,nullptr);
        ctx->Dispatch(x,y,1);
        ctx->ClearState();
    };
    ctx->ClearState();
    if (synthesize) {
        if (nvidia_) {
            dispatch(luma_.Get(),gx,gy,4,4,nvidia_->input(0),nvidia_->input(1));
            nvidia_->execute();
        }
        dispatch(match_.Get(),(gx+7)/8,(gy+7)/8,4,2,flow_.uav.Get());
        dispatch(check_cut_.Get(),1,1,5,3,cut_.uav.Get());
        dispatch(synthesize_.Get(),gx,gy,6,0,color_.uav.Get(),depth_.uav.Get());
    }
    dispatch(store_.Get(),gx,gy,2,0,previous_.uav.Get(),previous_z_.uav.Get());
    valid_=true;
    return synthesize;
}

}  // namespace sj3d
