#include "relief/inertia.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sj3d {

ReliefClock::Step ReliefClock::tick(uint64_t id, double ms, bool depth,
                                    double gpu_ms, double budget_ms) {
    if (!id || !std::isfinite(ms) || ms<=0) { reset(); return {}; }
    if (same(id,ms)) return {};
    if (id<=id_ || ms<=ms_ || ms-ms_>500.) reset();
    const double dt=id_ ? ms-ms_ : 0.;
    id_=id;
    ms_=ms;
    if (depth) {
        const double since=reference_ ? ms-reference_ : 0.;
        const bool fresh=!reference_ || dt>180.;
        if (fresh) {
            returns_=0;
            last_return_=0;
        } else if (missing_) {
            returns_=last_return_ && ms-last_return_<=1000. ? std::min(2u,returns_+1) : 1;
            last_return_=ms;
        }
        // Never credit a whole outage to one returning measurement. The
        // shader accumulates only these measured intervals while unlocked.
        // A slow but uninterrupted stream still supplies real depth.
        // The short continuity test only applies across missing depth.
        const float credit=fresh || (missing_ && since>70.) ? 0.f : float(std::min(33.333,dt));
        reference_=ms;
        missing_=false;
        return {Mode::Save,float(since),0,credit,fresh};
    }
    if (!reference_) return {};
    if (!missing_) {
        const double budget=std::clamp(budget_ms,4.,50.);
        const double load=std::isfinite(gpu_ms) && std::isfinite(budget) ?
            std::clamp((gpu_ms/budget-.70)/.55,0.,1.) : 1.;
        const bool burst=returns_>=2 && ms-last_return_<=1000.;
        // Freeze the deadline once. Load and repeated losses only affect
        // how long a verified match is usable, never its disparity.
        window_=float((burst ? 180. : 150.)*(1.-.45*load));
        missing_=true;
    }
    const double age=ms-reference_;
    if (age>=window_) {
        reference_=0;
        return {Mode::Expire,float(age),window_};
    }
    return {Mode::Track,float(age),window_};
}

namespace {
struct InertiaCB {
    int32_t size[2], grid[2];
    float age, hold, credit;
    uint32_t hud, hdr, fresh, mode, picture;
};
static_assert(sizeof(InertiaCB)==48);
constexpr UINT bind = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_SHADER_RESOURCE;
}

AdaptiveRelief::AdaptiveRelief(ID3D11Device* device, const ShaderLibrary& shaders)
    : device_(device),
      save_(shaders.compute(device,"inertia.hlsl","CS_Save")),
      camera_(shaders.compute(device,"inertia.hlsl","CS_Camera")),
      match_(shaders.compute(device,"inertia.hlsl","CS_Match")),
      decide_(shaders.compute(device,"inertia.hlsl","CS_Decide")),
      move_(shaders.compute(device,"inertia.hlsl","CS_Move")),
      resolve_(shaders.compute(device,"inertia.hlsl","CS_Resolve")),
      protect_(shaders.compute(device,"inertia.hlsl","CS_Protect")) {
    const D3D11_BUFFER_DESC desc={sizeof(InertiaCB),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
    check(device->CreateBuffer(&desc,nullptr,&cb_), "inertia constants");
    const uint32_t zeros[17]={};
    state_=make_texture(device,17,1,DXGI_FORMAT_R32_UINT,bind,zeros,sizeof(zeros));
    votes_=make_texture(device,2,1,DXGI_FORMAT_R32_UINT,bind);
    D3D11_TEXTURE2D_DESC cpu{};
    state_.tex->GetDesc(&cpu);
    cpu.Usage=D3D11_USAGE_STAGING;
    cpu.BindFlags=0;
    cpu.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    // The counters are optional and never consulted to drive presentation.
    for (auto& copy:readback_) device->CreateTexture2D(&cpu,nullptr,&copy);
}

void AdaptiveRelief::reset() {
    clock_.reset();
    step_={};
    whole_=nullptr;
}

void AdaptiveRelief::begin(uint64_t id, double ms, bool depth, unsigned colour_space,
                           double gpu_ms, double budget_ms, uint32_t width, uint32_t height,
                           ID3D11ShaderResourceView* whole, Hud hud, bool relayed, bool acquired) {
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    whole->GetDesc(&view);
    const bool hdr=view.Format==DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (space_!=colour_space || hdr_!=hdr || width_!=width || height_!=height) reset();
    if (width_!=width || height_!=height) {
        reference_=make_texture(device_.Get(),width,height,DXGI_FORMAT_R16G16B16A16_FLOAT,bind);
        camera_motion_=make_texture(device_.Get(),(width+127)/128,(height+127)/128,DXGI_FORMAT_R32_UINT,bind);
        motion_=make_texture(device_.Get(),(width+15)/16,(height+15)/16,DXGI_FORMAT_R16G16B16A16_FLOAT,bind);
        proposal_=make_texture(device_.Get(),width,height,DXGI_FORMAT_R32_FLOAT,bind);
        pin_=make_texture(device_.Get(),width,height,DXGI_FORMAT_R8_UNORM,bind);
        width_=width;
        height_=height;
    }
    space_=colour_space;
    hdr_=hdr;
    whole_=whole;
    hud_=hud;
    picture_=uint32_t(id);
    repeat_=clock_.same(id,ms);
    if (repeat_) return;
    if (!acquired) { step_={}; return; }
    if (!depth && relayed) ++relayed_;
    step_=clock_.tick(id,ms,depth,gpu_ms,budget_ms);
    if (!depth && step_.mode!=ReliefClock::Mode::Track) ++flat_;
}

void AdaptiveRelief::constants(ID3D11DeviceContext* ctx) {
    const InertiaCB cb={{int(width_),int(height_)},{int((width_+15)/16),int((height_+15)/16)},
                        step_.age,step_.hold,step_.credit,uint32_t(hud_),hdr_,step_.fresh,uint32_t(step_.mode),picture_};
    ctx->ClearState();
    ctx->UpdateSubresource(cb_.Get(),0,nullptr,&cb,0,0);
    ctx->CSSetConstantBuffers(0,1,cb_.GetAddressOf());
}

void AdaptiveRelief::pass(ID3D11DeviceContext* ctx, ID3D11ComputeShader* cs,
                           std::initializer_list<ID3D11ShaderResourceView*> reads,
                           std::initializer_list<ID3D11UnorderedAccessView*> writes, UINT x, UINT y) {
    ctx->CSSetShaderResources(0,UINT(reads.size()),reads.begin());
    ctx->CSSetUnorderedAccessViews(0,UINT(writes.size()),writes.begin(),nullptr);
    ctx->CSSetShader(cs,nullptr,0);
    ctx->Dispatch(x,y,1);
    ID3D11ShaderResourceView* const in[4]={};
    ID3D11UnorderedAccessView* const out[2]={};
    ctx->CSSetShaderResources(0,4,in);
    ctx->CSSetUnorderedAccessViews(0,2,out,nullptr);
}

void AdaptiveRelief::decide(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* votes) {
    if (repeat_) return;
    pass(ctx,decide_.Get(),{votes},{state_.uav.Get()},1,1);
    // Keep diagnostics asynchronous, even during long runs of colour-only frames.
    poll(ctx);
    // On a burst keep the oldest copies available for polling, but
    // replace the tail with the latest *cumulative* counters. Otherwise
    // the final state of a short incident can disappear from the log.
    const auto next=(read_+std::min(queued_,kCopies-1))%kCopies;
    if (readback_[next]) {
        ctx->CopyResource(readback_[next].Get(),state_.tex.Get());
        queued_=std::min(kCopies,queued_+1);
    }
}

void AdaptiveRelief::save(ID3D11DeviceContext* ctx, ID3D11ShaderResourceView* scene, const Texture& disparity) {
    if (step_.mode!=ReliefClock::Mode::Save) {
        constexpr float zeros[4]={};
        ctx->ClearUnorderedAccessViewFloat(disparity.uav.Get(),zeros);
        return;
    }
    constants(ctx);
    decide(ctx);
    pass(ctx,save_.Get(),{whole_,scene,state_.srv.Get()},{reference_.uav.Get(),disparity.uav.Get()},
         (width_+7)/8,(height_+7)/8);
    ctx->ClearState();
}

bool AdaptiveRelief::track(ID3D11DeviceContext* ctx, const Texture& disparity) {
    if (step_.mode==ReliefClock::Mode::Expire && !repeat_) {
        constants(ctx);
        decide(ctx);
        ctx->ClearState();
    }
    if (step_.mode!=ReliefClock::Mode::Track) return false;
    if (repeat_) return true; // the original disparity and protection mask are still bound to this pair
    constants(ctx);
    constexpr UINT zeros[4]={};
    ctx->ClearUnorderedAccessViewUint(votes_.uav.Get(),zeros);
    pass(ctx,camera_.Get(),{whole_,reference_.srv.Get()},{camera_motion_.uav.Get()},
         (width_+127)/128,(height_+127)/128);
    pass(ctx,match_.Get(),{whole_,reference_.srv.Get(),camera_motion_.srv.Get()},
         {motion_.uav.Get(),votes_.uav.Get()},
         (width_+127)/128,(height_+127)/128);
    decide(ctx,votes_.srv.Get());
    pass(ctx,move_.Get(),{whole_,reference_.srv.Get(),state_.srv.Get(),motion_.srv.Get()},
         {proposal_.uav.Get()},(width_+7)/8,(height_+7)/8);
    pass(ctx,resolve_.Get(),{whole_,proposal_.srv.Get()},
         {disparity.uav.Get(),pin_.uav.Get()},(width_+7)/8,(height_+7)/8);
    ctx->ClearState();
    ++attempts_;
    return true;
}

void AdaptiveRelief::protect(ID3D11DeviceContext* ctx, const Texture* eyes) {
    constants(ctx);
    pass(ctx,protect_.Get(),{whole_,pin_.srv.Get()},{eyes[0].uav.Get(),eyes[1].uav.Get()},
         (width_+7)/8,(height_+7)/8);
    ctx->ClearState();
}

void AdaptiveRelief::poll(ID3D11DeviceContext* ctx) {
    while (queued_) {
        auto* copy=readback_[read_].Get();
        D3D11_MAPPED_SUBRESOURCE map{};
        if (FAILED(ctx->Map(copy,0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&map))) break;
        const auto* v=static_cast<const uint32_t*>(map.pData);
        locked_=v[0]; tracked_=v[1]; measured_=v[2]; rejected_=v[3];
        last_age_=v[4]*.1f; last_coast_=v[5]*.1f; last_gain_=v[6]*.01f; last_gap_=v[7];
        locks_=v[10]; drops_=v[11]; vetoes_=v[12]; expiries_=v[13]; waiting_=v[14];
        last_change_=v[15]; last_seen_=v[16];
        ctx->Unmap(copy,0);
        read_=(read_+1)%kCopies;
        --queued_;
    }
}

std::string AdaptiveRelief::report(ID3D11DeviceContext* ctx) {
    poll(ctx);
    char text[512];
    std::snprintf(text,sizeof(text),"Relief inertia: attempts %u tracked %u fading 0 rejected %u "
        "pending %u flat_without_tracking %u relayed %u last_attempt %u age_ms %.1f hold_ms %.1f gain_pct %.2f "
        "locked %u locks %u drops %u vetoes %u expiries %u measured_on %u measured_wait %u last_change %u sampled %u",
        attempts_,tracked_,rejected_,attempts_-tracked_-rejected_,flat_,
        relayed_,last_gap_,last_age_,last_coast_,last_gain_,
        step_.mode==ReliefClock::Mode::Off ? 0u : locked_,locks_,drops_,vetoes_,expiries_,
        measured_,waiting_,last_change_,last_seen_);
    return text;
}

} // namespace sj3d
