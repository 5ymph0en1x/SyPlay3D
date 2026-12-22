#include <algorithm>
#include <cmath>
#include <DirectXPackedVector.h>
#include "check.h"
#include "relief/inertia.h"
#include "scene/scene.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

TEST(inertia_clock_follows_original_time_and_load) {
    using Mode=ReliefClock::Mode;
    for (double hz : {30.,60.,120.,144.,240.}) {
        const double dt=1000./hz;
        ReliefClock clock;
        for (int i=1;i<=40;i++) clock.tick(i,dt*i,true,1.,dt);
        auto loaded=clock;
        CHECK(loaded.tick(41,dt*41,false,dt*1.3,dt).hold<85);
        const double start=40*dt;
        CHECK(clock.tick(41,start+12,false,1.,dt).hold==150);
        CHECK(clock.tick(42,start+149,false,dt*2,dt).mode==Mode::Track);
        CHECK(clock.tick(43,start+151,false,1.,dt).mode==Mode::Expire);
        CHECK(clock.tick(44,start+152,false,1.,dt).mode==Mode::Off);
        CHECK(clock.tick(45,start+170,true,1.,dt).fresh);
        CHECK(clock.tick(46,start+170+dt,true,1.,dt).credit>0);
    }
}

TEST(inertia_clock_no_recharge_from_copies_or_missing_frames) {
    using Mode=ReliefClock::Mode;
    ReliefClock clock;
    CHECK(clock.tick(1,100,true,0,16).fresh);
    for (int i=0;i<30;i++) CHECK(clock.tick(1,100,true,0,16).mode==Mode::Off);
    CHECK(clock.tick(2,116,false,0,16).credit==0);
    CHECK(clock.tick(3,132,true,0,16).credit==16);
    CHECK(clock.tick(4,148,false,0,16).hold==150);
    CHECK(clock.tick(5,164,true,0,16).credit==16);
    CHECK(clock.tick(6,270,false,0,16).hold==180);
    CHECK(clock.tick(7,300,false,0,16).age==136);
    CHECK(clock.tick(8,344,false,0,16).mode==Mode::Expire);
    CHECK(clock.tick(9,345,true,0,16).credit==0);
    CHECK(clock.tick(1,40,false,0,16).mode==Mode::Off);
    CHECK(clock.tick(2,50,true,0,16).fresh);
}

namespace {
constexpr int w=256, h=128;
struct Bench {
    ID3D11Device* device=gpu().device.Get();
    ID3D11DeviceContext* ctx=gpu().ctx.Get();
    ReliefRenderer renderer{device,shaders()};
    AdaptiveRelief inertia{device,shaders()};
    ReliefSettings s;
    Texture depth,colour;
    uint64_t id=0;
    double ms=1000;
    Bench() {
        s.relief=.03125f;
        s.soft=.025f;
        s.hard=.05f;
        std::vector<float> z(w*h);
        for (int p=0;p<w*h;++p) z[p]=p%w<128 ? .0375f : .0125f;
        depth=make_texture(device,w,h,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,z.data(),4*w);
    }
    // Two textured planes and a stationary text marker. A new magenta
    // object appears only after the capture has stopped supplying depth.
    void picture(int shift=0, bool marker=false, bool cut=false, bool hdr=false, int dy=0) {
        std::vector<uint8_t> rgb(w*h*4);
        for (int p=0;p<w*h;p++) {
            const int x=p%w, y=p/w;
            uint32_t v=uint32_t(((y-dy+h)%h)*w+(x-shift+w)%w);
            v=(v^(v>>7))*2654435761u;
            const bool object=marker && x>=86 && x<100 && y>=70 && y<80;
            for (int k=0;k<3;++k)
                rgb[4*p+k]=cut ? 0 : object ? (k==1 ? 0 : 255) : uint8_t(36+((v>>(k*8))&127));
            rgb[4*p+3]=(x>=49 && x<=52 && y>=25 && y<=45) ? 255 : 0;
        }
        if (hdr) {
            using namespace DirectX::PackedVector;
            std::vector<HALF> data(rgb.size());
            for (size_t i=0;i<rgb.size();++i) data[i]=XMConvertFloatToHalf(rgb[i]/64.f);
            colour=make_texture(device,w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,
                                D3D11_BIND_SHADER_RESOURCE,data.data(),8*w);
        } else {
            colour=make_texture(device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                                D3D11_BIND_SHADER_RESOURCE,rgb.data(),4*w);
        }
    }
    void draw(bool original_depth, double dt=16, unsigned space=0, bool relayed=false) {
        ms+=dt;
        auto* now=colour.srv.Get();
        inertia.begin(++id,ms,original_depth,space,3,16,w,h,now,AdaptiveRelief::Hud::Embedded,relayed);
        auto settings=s;
        if (!original_depth) settings.relief=0;
        renderer.render(ctx,now,original_depth ? depth.srv.Get() : nullptr,DepthLayout(true),
                        settings,float(dt),nullptr,{id,ms,space,true},nullptr,&inertia);
    }
    void warm(bool hdr=false) {
        picture(0,false,false,hdr);
        for (int i=0;i<16;++i) draw(true);
    }
    float d(int x=100,int y=62) {
        return grab_floats(renderer.disparity().tex.Get())[w*y+x];
    }
    Image eye(int i) { return grab(renderer.eye(i).tex.Get()); }
    void flat() {
        Image src=grab(colour.tex.Get());
        CHECK(worst(src,eye(0))==0);
        CHECK(worst(src,eye(1))==0);
    }
};
}

TEST(inertia_single_tracking_hole_respects_depth_and_interface) {
    Bench b;
    b.picture();
    const auto set=[&](int x,int y,uint8_t v,uint8_t alpha=0) {
        const D3D11_BOX box{UINT(x),UINT(y),0,UINT(x+1),UINT(y+1),1};
        const uint8_t rgb[]={v,v,v,alpha};
        b.ctx->UpdateSubresource(b.colour.tex.Get(),0,&box,rgb,4,0);
    };
    for (int x:{80,100,110,127,160}) {
        for (int i=-1;i<=1;i++) for (int j=-1;j<=1;j++) set(x+i,62+j,110);
        set(x,62,47,x==110 ? 255 : 0);
    }
    set(101,62,47);
    for (int i=0;i<16;++i) b.draw(true);
    for (int x:{80,100,101,110,127,160}) set(x,62,110);
    b.draw(false);
    CHECK(std::abs(b.d(80)-4.f)<.01f && std::abs(b.d(160)+4.f)<.01f);
    CHECK(b.d(100)==0 && b.d(101)==0 && b.d(110)==0 && b.d(127)==0);
}

TEST(inertia_one_deadline_for_delayed_and_continuous_colour) {
    Bench late,continuous;
    late.warm();
    continuous.warm();
    for (int i=0;i<5;++i) continuous.draw(false,16,0,true);
    continuous.draw(false,20,0,true);
    late.draw(false,100);
    CHECK(std::abs(late.d()-4)<.01f);
    CHECK(std::abs(continuous.d()-late.d())<.001f);
    CHECK(continuous.inertia.report(continuous.ctx).find(
        "relayed 6 last_attempt 22 age_ms 100.0 hold_ms 150.0 gain_pct 100.00")!=std::string::npos);
    for (int i=0;i<5;++i) {
        continuous.draw(false,16,0,true);
        late.draw(false);
        if (i<4) CHECK(std::abs(continuous.d()-late.d())<.001f);
    }
    continuous.flat();
    late.flat();
}

TEST(inertia_repeated_short_gaps_keep_gain_without_extending_expiry) {
    Bench b;
    b.warm();
    for (int i=0;i<25;++i) {
        b.draw(false,16,0,true);
        CHECK(std::abs(b.d()-4)<.01f);
        b.draw(true);
        CHECK(std::abs(b.d()-4)<.01f);
    }
    b.draw(false,120,0,true);
    CHECK(std::abs(b.d()-4)<.01f);
    b.draw(false,46.6,0,true);
    CHECK(std::abs(b.d()-4)<.01f);
    b.draw(false,13.4,0,true);
    b.flat();
    b.draw(true);
    CHECK(b.d()==0);
}

TEST(inertia_rebuilds_after_expiry_with_alternating_measured_frames) {
    Bench b;
    b.warm();
    b.draw(false,190,0,true);
    b.flat();
    float previous=0;
    for (int i=0;i<12;++i) {
        b.draw(true);
        const auto value=b.d();
        if (i<2) CHECK(value==0);
        CHECK(value>=previous && (value==0 || std::abs(value-4)<.01f));
        b.draw(false,16,0,true);
        CHECK(std::abs(b.d()-value)<.001f);
        previous=value;
    }
    CHECK(std::abs(previous-4)<.01f);
}

TEST(inertia_reprojects_moving_planes_keeps_new_pixels_and_pins_hud) {
    Bench b;
    b.warm();
    CHECK(std::abs(b.d()-4)<.01f);
    b.picture(16,true);
    b.draw(false);
    CHECK(std::abs(b.d(136)-4)<.01f);
    CHECK(std::abs(b.d(160)+4)<.01f);
    const auto src=grab(b.colour.tex.Get()),left=b.eye(0),right=b.eye(1);
    CHECK(worst(left,right)>30);
    for (int c=0;c<3;c++) {
        CHECK(left.at(100,62)[c]==src.at(98,62)[c]);
        CHECK(right.at(100,62)[c]==src.at(102,62)[c]);
        for (auto* image : {&left,&right}) {
            CHECK(image->at(50,30)[c]==src.at(50,30)[c]);
            CHECK(image->at(90,73)[c]==src.at(90,73)[c]);
        }
    }
    CHECK(b.inertia.report(b.ctx).find("tracked 1 ")!=std::string::npos);
}

TEST(inertia_binary_acquisition_deadline_and_relock) {
    Bench b;
    b.picture();
    for (int i=0;i<4;i++) { b.draw(true); b.flat(); }
    b.draw(true);
    CHECK(std::abs(b.d()-4)<.01f);
    b.draw(false,82.2);
    CHECK(std::abs(b.d()-4)<.01f);
    b.draw(false,67.8);
    b.flat();
    for (int i=0;i<7;i++) { b.draw(true); b.flat(); }
    b.draw(true);
    CHECK(std::abs(b.d()-4)<.01f);
    const auto report=b.inertia.report(b.ctx);
    std::puts(report.c_str());
    CHECK(report.find("locked 1 locks 2 drops 1 vetoes 0 expiries 1")!=std::string::npos);
}

TEST(inertia_slow_measured_stream_and_high_refresh_recovery) {
    Bench b;
    b.picture();
    for (int i=0;i<4;i++) b.draw(true,80);
    CHECK(std::abs(b.d()-4)<.01f);
    for (double hz : {60.,120.,144.,240.}) {
        b.draw(false,190);
        b.flat();
        const double dt=1000./hz;
        const int n=int(std::ceil(.12*hz))+2;
        for (int i=0;i<n;++i) {
            b.draw(true,dt);
            b.draw(false,dt,0,true);
        }
        CHECK_MSG(std::abs(b.d()-4)<.01f,"failed to lock at %.0f Hz",hz);
    }
}

TEST(inertia_repeated_exposures_do_not_rearm_after_a_cut) {
    Bench b;
    b.warm();
    for (int i=0;i<8;i++) {
        b.picture(0,false,true);
        b.draw(false,16,0,true);
        b.flat();
        b.picture();
        b.draw(true);
        b.flat();
        for (int k=0;k<8;k++) {
            // A repaint with the same time and ID is never new evidence.
            b.inertia.begin(b.id,b.ms,true,0,3,16,w,h,b.colour.srv.Get(),
                            AdaptiveRelief::Hud::Embedded,false,false);
            b.renderer.render(b.ctx,b.colour.srv.Get(),b.depth.srv.Get(),DepthLayout(true),b.s,
                              16,nullptr,{b.id,b.ms,0,false},nullptr,&b.inertia);
        }
        b.flat();
    }
    const auto report=b.inertia.report(b.ctx);
    CHECK(report.find("locked 0 locks 1 drops 1 vetoes 1")!=std::string::npos);
    CHECK(report.find("measured_wait 12 ")!=std::string::npos);
    for(int i=0;i<8;i++) b.draw(true);
    CHECK(std::abs(b.d()-4)<.01f);
}

TEST(inertia_light_changes_keep_both_planes_rigid) {
    Bench b;
    b.warm();
    const auto original=grab(b.colour.tex.Get()).px;
    for (int step=0;step<3;++step) {
        auto rgb=original;
        for(int y=16;y<112;++y) for(int x=64;x<192;++x) if ((x+y)%3==step)
            for(int c=0;c<3;c++) rgb[4*(y*w+x)+c]+=24;
        b.colour=make_texture(b.device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                              D3D11_BIND_SHADER_RESOURCE,rgb.data(),4*w);
        b.draw(false,16,0,true);
        const auto d=grab_floats(b.renderer.disparity().tex.Get());
        int incorrect=0;
        for(int y=16;y<112;++y) for(int x=64;x<192;++x)
            if(std::abs(d[y*w+x]-(x<128?4.f:-4.f))>.01f) ++incorrect;
        CHECK_MSG(!incorrect,"%d incorrect disparities in lighting phase %d",incorrect,step);
    }
}

TEST(inertia_independent_motion_does_not_move_the_depth_edge_to_a_tile_boundary) {
    Bench b;
    b.warm();
    const auto original=grab(b.colour.tex.Get()).px;
    for (int shift : {4,8,12,16}) {
        auto rgb=original;
        // The near plane slides across a static background. Both planes
        // share a motion tile at their boundary, but never a disparity.
        for (int y=0;y<h;y++) for (int x=shift;x<128+shift;x++)
            for (int k=0;k<4;k++) rgb[4*(y*w+x)+k]=original[4*(y*w+x-shift)+k];
        b.colour=make_texture(b.device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                              D3D11_BIND_SHADER_RESOURCE,rgb.data(),4*w);
        b.draw(false,16,0,true);
        const auto d=grab_floats(b.renderer.disparity().tex.Get());
        int wrong=0, pinned=0;
        for(int y=16;y<112;y++)for(int x=120;x<152;x++) {
            const auto v=d[y*w+x]*(x<128+shift?1:-1);
            if(v==0) ++pinned;
            else if(std::abs(v-4)>.01f) ++wrong;
        }
        std::printf("    independent %d px, %d wrong, %d pinned of 3072\n",shift,wrong,pinned);
        CHECK(wrong==0 && pinned<=30);
    }
}

TEST(inertia_rejects_cuts_latches_and_forgets_changed_sources) {
    Bench b;
    b.warm();
    b.picture(0,false,true);
    b.draw(false);
    b.flat();
    b.picture();
    b.draw(false);
    b.flat();
    CHECK(b.inertia.report(b.ctx).find("rejected 2 ")!=std::string::npos);
    b.draw(true);
    b.draw(false);
    b.flat();
    b.warm();
    b.draw(false,16,2);
    b.flat();
    b.warm();
    b.inertia.reset();
    b.draw(false);
    b.flat();
}

TEST(inertia_hdr_preserves_current_highlights_and_resets_on_sdr) {
    using namespace DirectX::PackedVector;
    Bench b;
    b.warm(true);
    b.picture(16,true,false,true);
    b.draw(false);
    CHECK(std::abs(b.d(136)-4)<.01f);
    for (int i=0;i<2;i++) {
        auto bytes=read_back(b.device,b.ctx,b.renderer.eye(i).tex.Get());
        CHECK(XMConvertHalfToFloat(reinterpret_cast<const HALF*>(bytes.data())[(w*73+90)*4])>3.9f);
    }
    b.picture();
    b.draw(false);
    b.flat();
}

TEST(inertia_diagonal_camera_pan_between_search_steps) {
    Bench b;
    b.warm();
    for (int shift : {3,7,11,15,19}) {
        b.picture(shift,false,false,false,-shift/3);
        b.draw(false);
        const float near_d=b.d(128+shift-2,50), far_d=b.d(128+shift+2,50);
        std::printf("    pan %d px, edge disparities %.3f %.3f\n",shift,near_d,far_d);
        // A newly exposed border must not weaken the interior.
        const float minimum=3.95f;
        CHECK_MSG(near_d>minimum,"lost plane at %d px",shift);
        CHECK_MSG(far_d<-minimum,"wrong plane at %d px",shift);
        CHECK(std::abs(near_d+far_d)<.01f);
    }
    b.warm();
    b.picture(19,false,false,false,-6);
    b.draw(false);
    CHECK(b.d(145,50)>3.95f && b.d(149,50)<-3.95f);
}

TEST(inertia_rejects_an_unrelated_textured_scene) {
    Bench b;
    b.warm();
    std::vector<uint8_t> rgb(w*h*4);
    uint32_t state=723;
    for (auto& v:rgb) {
        state=state*1664525u+1013904223u;
        v=uint8_t(36+(state>>25));
    }
    b.colour=make_texture(b.device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                          D3D11_BIND_SHADER_RESOURCE,rgb.data(),4*w);
    b.draw(false);
    b.flat();
    CHECK(b.inertia.report(b.ctx).find("rejected 1 ")!=std::string::npos);
}

TEST(inertia_native_overlay_remains_at_screen_depth) {
    Bench b;
    b.picture();
    const auto clean=b.colour;
    auto rgb=grab(clean.tex.Get()).px;
    for (int y=18;y<50;y++) for (int x=50;x<54;x++)
        rgb[(w*y+x)*4]=240;
    b.colour=make_texture(b.device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                          D3D11_BIND_SHADER_RESOURCE,rgb.data(),4*w);
    for (int i=0;i<16;++i) {
        b.ms+=16;
        b.inertia.begin(++b.id,b.ms,true,0,3,16,w,h,b.colour.srv.Get(),AdaptiveRelief::Hud::Native);
        b.renderer.render(b.ctx,clean.srv.Get(),b.depth.srv.Get(),DepthLayout(true),b.s,16,
                          nullptr,{b.id,b.ms,0,true},nullptr,&b.inertia);
    }
    b.draw(false);
    CHECK(b.d(50,27)==0);
    CHECK(std::abs(b.d(70,27)-4)<.01f);
    CHECK(b.eye(0).at(50,27)[0]==240 && b.eye(1).at(50,27)[0]==240);
}

TEST(inertia_scene_timing_1440p) {
    if (use_warp() || !std::getenv("SJ3D_GPU_BENCH")) return;
    auto* dev=gpu().device.Get();
    auto* ctx=gpu().ctx.Get();
    Scene scene(dev,shaders());
    AdaptiveRelief inertia(dev,shaders());
    ReliefRenderer renderer(dev,shaders());
    ComPtr<ID3D11Query> disjoint,begin,end;
    D3D11_QUERY_DESC q={D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    check(dev->CreateQuery(&q,&disjoint),"inertia benchmark clock");
    q.Query=D3D11_QUERY_TIMESTAMP;
    check(dev->CreateQuery(&q,&begin),"inertia benchmark begin");
    check(dev->CreateQuery(&q,&end),"inertia benchmark end");
    std::vector<double> samples[3];
    for (int i=1;i<=66;++i) {
        const int mode=i<=18 ? 0 : (i<=33 || i%3!=0) ? 1 : 2;
        const bool real=mode!=2;
        SceneView v;
        v.time=1.f+.016f*i;
        v.jitter_x=real ? 0.f : 7.f;
        scene.render(ctx,2560,1440,v);
        auto* now=scene.color().srv.Get();
        ReliefSettings settings;
        if (!real) settings.relief=0;
        if (mode) inertia.begin(i,1000.+16*i,real,0,2,16,2560,1440,now,AdaptiveRelief::Hud::None);
        ctx->Begin(disjoint.Get());
        ctx->End(begin.Get());
        renderer.render(ctx,now,real ? scene.depth().srv.Get() : nullptr,{},settings,16,
                        nullptr,{uint64_t(i),1000.+16*i,0,true},nullptr,mode ? &inertia : nullptr);
        ctx->End(end.Get());
        ctx->End(disjoint.Get());
        ctx->Flush();
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
        const auto until=GetTickCount64()+3000;
        HRESULT result;
        do {
            result=ctx->GetData(disjoint.Get(),&clock,sizeof(clock),D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result==S_FALSE) Sleep(1);
        } while (result==S_FALSE && GetTickCount64()<until);
        if (result!=S_OK) { CHECK(result==S_OK); return; }
        UINT64 a=0,b=0;
        if (i<=3 || (i>18 && i<=33) || clock.Disjoint || !clock.Frequency ||
            ctx->GetData(begin.Get(),&a,sizeof(a),0)!=S_OK ||
            ctx->GetData(end.Get(),&b,sizeof(b),0)!=S_OK) continue;
        samples[mode].push_back(1000.*double(b-a)/double(clock.Frequency));
    }
    for (int i=0;i<3;i++) {
        auto& times=samples[i];
        CHECK(times.size()>=10);
        if (times.empty()) continue;
        std::sort(times.begin(),times.end());
        std::printf("    1440p %s median %.3f ms max %.3f ms\n",
            i==0?"baseline":i==1?"measured":"gap",times[times.size()/2],times.back());
    }
    const auto report=inertia.report(ctx);
    std::puts(report.c_str());
    CHECK(report.find("attempts 11 ")!=std::string::npos);
    CHECK(report.find("rejected 0 ")!=std::string::npos);
}
