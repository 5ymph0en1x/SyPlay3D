#include "relief/hud_text.h"
#include "relief/embedded_hud.h"
#include <cstring>

namespace sj3d {
using namespace std::chrono_literals;

HudText::HudText(ID3D11Device* device,const ShaderLibrary& shaders,bool windows)
    : device_(device), sample_(shaders.compute(device,"embedded_hud.hlsl","TextSample")),
      match_(shaders.compute(device,"embedded_hud.hlsl","TextMatch")),
      windows_(windows), worker_(&HudText::work,this) {}

HudText::~HudText() {
    {
        std::lock_guard lock(mutex_);
        stop_=true;
    }
    wake_.notify_one();
    worker_.join();
}

void HudText::work() {
    SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
    std::unique_lock lock(mutex_);
    for (;;) {
        wake_.wait(lock,[this]{ return stop_ || input_.has_value(); });
        if (stop_) return;
        auto job=std::move(*input_);
        input_.reset();
        lock.unlock();
        TextReading result;
        try { result=read_text(job.pixels,job.w,job.h,windows_); }
        catch (...) {} // Unavailable OCR must never end the stereo session.
        lock.lock();
        output_=std::move(result);
    }
}

void HudText::reset() {
    previous_.count=current_.count=0;
    previous_.windows_boxes=current_.windows_boxes=0;
    copying_=false;
    discard_=running_;
    sampled_={};
}

void HudText::fit(UINT width,UINT height) {
    if (width==width_ && height==height_) return;
    reset();
    constexpr UINT bind=D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    snapshot_=make_texture(device_.Get(),width,height,DXGI_FORMAT_R8_UNORM,bind);
    for (auto* ref:{&previous_,&current_}) {
        ref->grey=make_texture(device_.Get(),width,height,DXGI_FORMAT_R8_UNORM,bind);
        ref->boxes=make_texture(device_.Get(),kMaxTextBoxes,1,DXGI_FORMAT_R32G32B32A32_UINT,
                                D3D11_BIND_SHADER_RESOURCE);
    }
    mask_=make_texture(device_.Get(),(width+31)/32,height,DXGI_FORMAT_R32_UINT,bind);
    D3D11_TEXTURE2D_DESC desc{};
    snapshot_.tex->GetDesc(&desc);
    desc.BindFlags=0;
    desc.Usage=D3D11_USAGE_STAGING;
    desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
    staging_.Reset();
    check(device_->CreateTexture2D(&desc,nullptr,&staging_),"HUD text readback");
    width_=width;
    height_=height;
}

ID3D11ShaderResourceView* HudText::update(ID3D11DeviceContext* ctx,UINT width,UINT height,
        ID3D11ShaderResourceView* guide,ID3D11ShaderResourceView* depth,
        ID3D11ShaderResourceView* behind,ID3D11ShaderResourceView* positions) {
    if (width>4096 || height>4096) { reset(); return nullptr; }
    fit(width,height);
    const auto now=Clock::now();
    constexpr auto lifetime=1500ms;
    if (running_) {
        std::optional<TextReading> done;
        {
            std::unique_lock lock(mutex_,std::try_to_lock);
            if (lock) done.swap(output_);
        }
        if (done) {
            running_=false;
            if (!discard_ && now-sampled_<lifetime) {
                ++readings_;
                available_=done->windows_available;
                // A new reading can truncate a word over a changing
                // background. Retain one prior observation, never its mask.
                if (!done->boxes.empty()) {
                    std::swap(previous_,current_);
                    current_.windows_boxes=done->windows_boxes;
                    current_.count=UINT(done->boxes.size());
                    current_.sampled=sampled_;
                    std::swap(snapshot_,current_.grey);
                    D3D11_BOX area{0,0,0,current_.count,1,1};
                    ctx->UpdateSubresource(current_.boxes.tex.Get(),0,&area,done->boxes.data(),
                                           current_.count*sizeof(TextBox),0);
                }
            }
        }
    }
    for (auto* ref:{&previous_,&current_})
        if (ref->count && now-ref->sampled>=lifetime) ref->count=ref->windows_boxes=0;
    if (copying_ && now-sampled_>=lifetime) copying_=false;
    if (copying_) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const HRESULT hr=ctx->Map(staging_.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if (hr!=DXGI_ERROR_WAS_STILL_DRAWING) {
            check(hr,"HUD text snapshot");
            Job job{{},width,height};
            try {
                job.pixels.resize(size_t(width)*height);
                for (UINT y=0;y<height;++y)
                    std::memcpy(job.pixels.data()+size_t(y)*width,
                        static_cast<const uint8_t*>(mapped.pData)+size_t(y)*mapped.RowPitch,width);
            } catch (...) {
                ctx->Unmap(staging_.Get(),0);
                throw;
            }
            ctx->Unmap(staging_.Get(),0);
            {
                std::lock_guard lock(mutex_);
                input_=std::move(job);
            }
            wake_.notify_one();
            copying_=discard_=false;
            running_=true;
        }
    }
    if (!running_ && !copying_ && (sampled_==Clock::time_point{} || now-sampled_>=500ms)) {
        EmbeddedHud::pass(ctx,sample_.Get(),(width+7)/8,(height+7)/8,{guide},{snapshot_.uav.Get()});
        ctx->CopyResource(staging_.Get(),snapshot_.tex.Get());
        sampled_=now;
        copying_=true;
    }
    if (!current_.count) return nullptr;
    const UINT zeros[4]{};
    ctx->ClearUnorderedAccessViewUint(mask_.uav.Get(),zeros);
    for (const auto* ref:{&current_,&previous_}) if (ref->count)
        EmbeddedHud::pass(ctx,match_.Get(),ref->count,1,
            {guide,depth,behind,ref->grey.srv.Get(),ref->boxes.srv.Get(),positions},{mask_.uav.Get()});
    return mask_.srv.Get();
}

std::string HudText::status() const {
    return std::string(!readings_ ? "waiting" : available_ ? "Windows+local" : "local")+
        ", readings "+std::to_string(readings_)+", Windows boxes "+std::to_string(current_.windows_boxes)+
        ", total boxes "+std::to_string(current_.count)+", prior boxes "+std::to_string(previous_.count);
}
} // namespace sj3d
