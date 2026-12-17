// Temporal power on *admitted* originals. All direct readbacks are confined to tests.
#include "check.h"
#include "relief_for_tests.h"
#include "apps/motion_archive.h"
#include "core/relief_scanner.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <cmath>
#include <memory>
#include <limits>

using namespace sj3d;
using namespace sj3d::test;
namespace {
constexpr int W=160,H=90;
struct Rig {
    std::vector<uint32_t> rgb;
    std::vector<float> z;
    Texture colour,depth;
    ReliefRenderer renderer;
    ReliefSettings s;
    DepthLayout layout{true};
    int width,height;
    explicit Rig(int w=W,int h=H):rgb(w*h),z(w*h,.02f),renderer(gpu().device.Get(),shaders()),width(w),height(h) {
        s.bubbles=true;
        s.convergence_q=.025f;
        s.relief=.035f;
        s.soft=.02f;
        s.hard=.05f;
        for(int i=0;i<w*h;++i) rgb[i]=pattern(i%w,i/w);
        colour=make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE);
        depth=make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE);
    }
    static uint32_t pattern(int x,int y) {
        unsigned a=unsigned(x)*0x9e3779b9u+unsigned(y)*0x98765321u;
        return 0xff000000u|((a^(a>>13))&0xffffffu);
    }
    void draw(uint64_t id,double ms,bool flat=false,bool acquired=true,unsigned source=1,
              ID3D11ShaderResourceView* guide=nullptr) {
        auto* ctx=gpu().ctx.Get();
        ctx->UpdateSubresource(colour.tex.Get(),0,nullptr,rgb.data(),4*width,0);
        ctx->UpdateSubresource(depth.tex.Get(),0,nullptr,z.data(),4*width,0);
        renderer.render(ctx,colour.srv.Get(),flat?nullptr:depth.srv.Get(),layout,s,40.f,nullptr,
                        {id,ms,source,acquired},guide);
    }
    std::vector<float> tracks(){
        auto* t=renderer.bubble_tracks();
        if(!t)throw GpuError("missing bubble state");
        return grab_floats(t->tex.Get());
    }
    std::vector<float> disparity(){return grab_floats(renderer.disparity().tex.Get());}
    Image eye(int i){return grab(renderer.eye(i).tex.Get());}
    void cold(){
        const auto v=tracks();
        CHECK(std::all_of(v.begin(),v.end(),[](float a){return a==0;}));
    }
};
constexpr int middle=45*W+80;
} // namespace

TEST(lab_current_original_power_both_eyes_duplicate_masks_and_rollback) {
    Rig a,b;
    a.s.regional=b.s.regional=true;
    SurfaceHints hints;
    auto& t=hints.tag;
    t.stamp=t.token=t.generation=1;t.width=t.dw=W;t.height=t.dh=H;t.reversed=1;
    auto& c=hints.lab.config;
    a.s.surfaces=&hints;
    for(unsigned i=1;i<=12;++i) {
        c={i,1};c.value[BubbleConfig::Power]=35;
        t.picture=i==6?i-1:i;
        if(i==7)c.bank=0;
        if(i==8)c.value[BubbleConfig::Inertia]=0;
        if(i==9)t.dw=W-1;else t.dw=W;
        a.s.excluded_region=b.s.excluded_region=i==10?1u<<6:0;
        a.draw(i,1000.+40*i,i==11);b.draw(i,1000.+40*i,i==11);
        const auto da=a.disparity(),db=b.disparity();
        if(i>=6 && i<=9)CHECK(da==db);
        if(i==10)CHECK(da[middle+10]==0);
        if(i==11)CHECK(!worst(a.eye(0),a.eye(1)) && !a.renderer.bubble_tracks());
        if(i==5) {
            CHECK(std::abs(da[middle])<std::abs(db[middle]) && da[middle]*db[middle]>0);
            auto left=a.eye(0),right=a.eye(1);
            CHECK(worst(left,b.eye(0)) && worst(right,b.eye(1)));
            c.bank=0;
            a.draw(i,1000.+40*i,false,false);
            CHECK(da==a.disparity() && !worst(left,a.eye(0)) && !worst(right,a.eye(1)));
        }
    }
}

TEST(surface_memory_bubbles_current_plane_only_both_eyes_and_reset) {
    Rig a,b;
    a.s.regional=b.s.regional=true;
    SurfaceHints hints;
    auto& t=hints.tag;
    t.stamp=t.token=t.generation=1;t.width=t.dw=W;t.height=t.dh=H;t.reversed=1;
    t.usable=SurfaceHints::count;
    a.s.surfaces=&hints;
    for(unsigned i=1;i<=16;++i) {
        std::fill(a.rgb.begin(),a.rgb.end(),i%2?0xff444444:0xffdddddd);
        b.rgb=a.rgb;
        const bool changed=i==11;
        std::fill(a.z.begin(),a.z.end(),changed?.055f:.02f);b.z=a.z;
        for(auto& p:hints.patches)p={.02f,0,0,.92f};
        t.picture=i==12?i-1:i;
        t.dw=i==13?W-1:W;
        if(i==14)for(auto& p:hints.patches)p.support=std::numeric_limits<float>::quiet_NaN();
        a.s.excluded_region=b.s.excluded_region=i==10?1u<<6:0;
        a.draw(i,1000.+40*i,i==15);b.draw(i,1000.+40*i,i==15);
        const auto da=a.disparity(),db=b.disparity();
        if(i>=2 && i<=9)CHECK(std::abs(da[middle])>std::abs(db[middle]));
        if(i==10)CHECK(da[middle+10]==0 && db[middle+10]==0);
        if(i==1 || i>=11)CHECK(da==db);
        if(i==15)CHECK(!worst(a.eye(0),a.eye(1)));
        else CHECK(a.tracks()==b.tracks());
        for(int p=0;p<W*H;++p)CHECK(std::isfinite(da[p]) && da[p]*db[p]>=0);
        if(i==9) {
            const auto eye=a.eye(0);
            t.picture=0;
            a.draw(i,1000.+40*i,false,false);
            CHECK(da==a.disparity() && !worst(eye,a.eye(0)));
        }
    }
}

TEST(scanner_counts_only_next_original_and_separates_manual_gaps) {
    ReliefScanner s;
    s.shown(1,false);
    s.shown(4,true);
    CHECK(s.current().phase==ReliefScanner::Established);
    CHECK(!s.shown(4,false).accepted && !s.shown(2,false).accepted);
    const auto p=s.current();
    s.denied(5);
    const auto loss=s.shown(7,false);
    CHECK(loss.loss && loss.warning && loss.forecast.risk==p.risk);
    CHECK(!s.shown(10,false).scored);
    CHECK(s.shown(12,true).returned);
    CHECK(s.current().phase==ReliefScanner::FirstReturn && !s.current().history.trials);
    CHECK(!s.shown(15,true).loss && s.current().phase==ReliefScanner::SecondReturn);
    s.shown(18,true,8);
    CHECK(s.current().phase==ReliefScanner::Partial);
    s.gap();
    CHECK(!s.shown(20,false).loss);
    CHECK(!s.shown(22,true).returned);
    CHECK(s.totals().global.losses==1 && s.totals().global.trials==3);
    s.reset();
    CHECK(!s.totals().stereo && !s.totals().global.trials);
}

TEST(scanner_learns_after_scoring_and_never_credits_a_late_warning) {
    ReliefScanner s;
    s.shown(1,true);
    for(unsigned i=2;i<150;++i)s.shown(i,true);
    s.shown(150,false);
    s.shown(151,true);
    const auto first=s.current();
    CHECK(first.risk==first.baseline && first.history.trials==0);
    const auto loss=s.shown(152,false);
    s.denied(151);
    CHECK(loss.forecast.risk==first.risk && !loss.warning && s.totals().late==1);
    s.shown(153,true);
    CHECK(s.current().history.trials==1 && s.current().history.losses==1);
    CHECK(s.current().risk>first.risk && !s.shown(154,true).warning);
    CHECK(s.totals().phases[ReliefScanner::FirstReturn].trials==2);
}

TEST(scanner_matches_delayed_meters_without_inventing_a_zero) {
    ReliefScanner s;
    std::array<uint32_t,36> cells{};
    cells[0]=10;cells[1]=500;cells[2]=250;
    s.shown(1,true);
    s.shown(3,false);
    s.power(1,0,cells);
    s.power(1,0,cells);
    s.shown(4,true,1);
    s.power(4,1,cells);
    CHECK(s.totals().maskErrors==1 && s.totals().unpaired==1);
    s.shown(5,true);
    cells[2]=0;
    s.power(5,0,cells);
    s.shown(6,true);
    cells[1]=0;
    s.power(6,0,cells);
    s.shown(7,true);
    s.power(7,0,{});
    CHECK(s.totals().meters==4 && s.totals().zeroBefore==1 && s.totals().zeroAfter==1);
    CHECK(s.totals().unpaired==2 && s.totals().global.losses==1);
}

TEST(scanner_fixed_clock_preserves_both_eyes_through_loss_and_local_return) {
    Rig reference,observed;
    reference.s.regional=observed.s.regional=observed.s.audit_power=true;
    ReliefScanner scan;
    for(unsigned i=0;i<16;++i) {
        const auto id=100+5*i;
        const double ms=1000.+i*1000./24.;
        const bool flat=i==4 || i==5 || i==8;
        const unsigned mask=i==10 ? 2u : 0u;
        reference.s.excluded_region=observed.s.excluded_region=mask;
        for(int p=0;p<W*H;++p)
            reference.z[p]=observed.z[p]=(p%W<40+3*int(i))?.08f:.008f;
        if(i==4)scan.denied(id-1);
        reference.draw(id,ms,flat);
        observed.draw(id,ms,flat);
        const auto e=scan.shown(id,!flat,mask);
        CHECK(e.accepted && e.loss==(i==4 || i==8) && e.returned==(i==6 || i==9));
        CHECK(e.warning==(i==4));
        CHECK(reference.disparity()==observed.disparity());
        for(int side=0;side<2;++side)
            CHECK(!worst(reference.eye(side),observed.eye(side)));
        ReliefRenderer::PowerSample sample;
        while(observed.renderer.read_power(gpu().ctx.Get(),sample))
            scan.power(sample.original,sample.excluded,sample.cells);
    }
    const auto& t=scan.totals();
    CHECK(t.meters==13 && t.stereo==13 && !t.unpaired && !t.maskErrors);
    CHECK(t.global.losses==2 && t.returns==2 && t.warningLosses==1);
}

TEST(scanner_prepares_before_learning_and_releases_in_elapsed_time) {
    ReliefScanner s;
    for(unsigned i=1;i<=80;++i) {
        const auto plan=s.prepare(i,i*40.);
        CHECK(plan.damping==0);
        s.shown(i,true,0,plan);
    }
    s.shown(81,false);
    auto p=s.prepare(82,3280.);
    CHECK(p.prediction.phase==ReliefScanner::FirstReturn && !p.damping);
    s.shown(82,true,0,p);
    s.shown(83,false);
    p=s.prepare(84,3360.);
    CHECK(p.prediction.history.losses==1 && p.prediction.history.trials==1);
    CHECK(p.damping>0 && p.damping<1 && p.prediction.risk>p.prediction.baseline);
    s.shown(84,true,0,p);
    CHECK(s.prepare(84,3360.).damping==p.damping && !s.shown(84,true,0,p).accepted);
    auto next=s.prepare(85,3400.);
    CHECK(next.prediction.phase==ReliefScanner::SecondReturn && next.damping<p.damping);
    s.shown(85,true,0,next);
    auto direct=s.prepare(87,3480.);
    s.shown(86,true,0,s.prepare(86,3440.));
    CHECK(std::abs(s.prepare(87,3480.).damping-direct.damping)<1e-6);
    CHECK(!s.prepare(87,3700.).damping);
    CHECK(!s.prepare(87,std::numeric_limits<double>::quiet_NaN()).id);
    s.gap();
    CHECK(!s.prepare(88,3740.).damping && !s.shown(88,false).loss);
    s.reset();
    CHECK(!s.totals().global.trials);
}

TEST(scanner_anticipates_only_with_fresh_matching_evidence) {
    ReliefScanner s;
    for(unsigned i=1;i<=60;++i)s.shown(i,true,0,s.prepare(i,i*40.));
    s.watch(1,60,500,true);
    s.publication(2,61,510,1);
    CHECK(!s.prepare(65,2440.).witness);
    s.publication(1,62,511,0);
    CHECK(!s.prepare(65,2440.).witness);
    s.publication(1,63,760,2);
    CHECK(!s.prepare(65,2440.).witness);
    s.watch(1,64,775,true);
    s.publication(1,65,780,3);
    CHECK(!s.prepare(64,2440.).witness);
    auto p=s.prepare(65,2440.);
    CHECK(p.witness==65 && p.prediction.phase==ReliefScanner::Watch && p.damping==0);
    s.shown(65,true,0,p);
    s.shown(70,false);
    for(unsigned i=71;i<=80;++i)s.shown(i,true,0,s.prepare(i,i*40.));
    CHECK(!s.prepare(85,3240.).damping);
    s.watch(1,81,940,true);
    s.publication(1,82,952,4);
    p=s.prepare(85,3240.);
    CHECK(p.damping>0 && p.witness==82);
    s.clear_route();
    CHECK(!s.prepare(85,3240.).damping);
    s.watch(1,83,960,false);
    s.publication(1,84,970,5);
    CHECK(!s.prepare(85,3240.).damping);
    CHECK(s.prepare(85,3240.,1).prediction.phase==ReliefScanner::Partial);
}

TEST(scanner_current_depth_only_damping_bounds_and_repeat) {
    Rig a,b;
    a.s.regional=b.s.regional=true;
    b.s.audit_power=true;
    const double dt=1000./24.;
    double prior=0,actual=0;
    for(unsigned i=0;i<16;++i) {
        const unsigned id=i+1;
        const bool flat=i==5 || i==10;
        const unsigned mask=i==8?1u:0u;
        const double ms=1000.+i*dt;
        a.s.excluded_region=b.s.excluded_region=mask;
        b.s.scanner_damping=i==15 ? std::numeric_limits<float>::quiet_NaN() : 1.5f;
        a.draw(id,ms,flat);b.draw(id,ms,flat);
        const auto ref=a.disparity(),out=b.disparity();
        if(flat) {
            CHECK(!b.renderer.bubble_tracks() && !worst(b.eye(0),b.eye(1)));
            CHECK(std::all_of(out.begin(),out.end(),[](float v){return v==0;}));
            continue;
        }
        CHECK(a.tracks()==b.tracks());
        for(unsigned j=0;j<W*H;++j) {
            CHECK(std::isfinite(out[j]) && out[j]*ref[j]>=0);
            CHECK(std::abs(out[j])<=std::abs(ref[j])+.00001f);
            if(mask && j%W<40 && j/W<30)CHECK(!out[j]);
        }
        const float k=out[middle]/ref[middle];
        if(i==15)CHECK(out==ref);
        else CHECK(k>.70f && k<=.841f);
        if(i==6)CHECK(std::abs(k-.84f)<.001f);
        if(i==7)CHECK(k<.83f); // stronger reduction on maturing support
        if(i==9) {
            b.s.scanner_damping=0;
            b.draw(id,ms,false,false);
            CHECK(b.disparity()==out);
        }
        ReliefRenderer::PowerSample stats;
        CHECK(b.renderer.read_power(gpu().ctx.Get(),stats) && stats.original==id);
        prior+=std::abs(ref[middle]);actual+=std::abs(out[middle]);
    }
    CHECK(actual>0 && actual<prior);
}

TEST(regional_field_masks_each_tile_meters_both_eyes_and_resets) {
    Rig b;
    b.s.regional=true;
    b.s.audit_power=true;
    auto* ctx=gpu().ctx.Get();
    for(unsigned k=0;k<12;++k) {
        b.s.excluded_region=1u<<k;
        b.draw(k+1,1000.+k*1000./24);
        auto d=b.disparity(),t=b.tracks();
        const auto l=b.eye(0),r=b.eye(1);
        unsigned suppressed=0,active=0,shifted=0;
        for(int p=0;p<W*H;++p) {
            const int x=p%W,y=p/W;
            if(unsigned((3*y/H)*4+4*x/W)==k) {
                suppressed+=d[p]==0 && t[2*p]==0 && t[2*p+1]==0;
                shifted+=std::memcmp(l.at(x,y),r.at(x,y),3)!=0;
            } else active+=std::abs(d[p])>.01f;
        }
        CHECK_MSG(suppressed==1200 && !shifted && active>9000,"tile %u suppressed %u eye differences %u active %u",k,suppressed,shifted,active);
        ReliefRenderer::PowerSample stats;
        CHECK(b.renderer.read_power(ctx,stats));
        CHECK(stats.original==k+1 && stats.excluded==1u<<k);
        CHECK(stats.cells[3*k]!=0 && stats.cells[3*k+2]==0);
    }
    b.s.excluded_region=3;
    b.draw(13,1500.);
    CHECK(!b.renderer.bubble_tracks() && !worst(b.eye(0),b.eye(1)));
    b.s.regional=false;b.s.excluded_region=1;
    b.draw(14,1542.);
    CHECK(!b.renderer.bubble_tracks() && !worst(b.eye(0),b.eye(1)));
}

TEST(local_bubbles_hide_both_disputed_tiles_in_both_eyes) {
    Rig b;
    b.s.regional=b.s.audit_power=b.s.double_exclusion=true;
    auto* ctx=gpu().ctx.Get();
    unsigned id=0;
    for(unsigned a=0;a<12;++a)for(unsigned k=a+1;k<12;++k) {
        const auto mask=(1u<<a)|(1u<<k);
        b.s.excluded_region=mask;
        ++id;
        b.draw(id,1000.+id*1000./24);
        auto d=b.disparity(),t=b.tracks();
        const auto l=b.eye(0),r=b.eye(1);
        unsigned suppressed=0,active=0,shifted=0;
        for(int p=0;p<W*H;++p) {
            const int x=p%W,y=p/W;
            if(mask&(1u<<((3*y/H)*4+4*x/W))) {
                suppressed+=d[p]==0 && t[2*p]==0 && t[2*p+1]==0;
                shifted+=std::memcmp(l.at(x,y),r.at(x,y),3)!=0;
            } else active+=std::abs(d[p])>.01f;
        }
        CHECK_MSG(suppressed==2400 && !shifted && active>6500,
                  "mask %x suppressed %u moved %u active %u",mask,suppressed,shifted,active);
        ReliefRenderer::PowerSample stats;
        CHECK(b.renderer.read_power(ctx,stats));
        CHECK(stats.original==id && stats.excluded==mask && !stats.cells[3*a+2] && !stats.cells[3*k+2]);
    }
    b.s.excluded_region=7;
    b.draw(67,4000.);
    CHECK(!b.renderer.bubble_tracks() && !worst(b.eye(0),b.eye(1)));
}

TEST(regional_projection_stays_flat_inside_every_mask_native_scaled_odd) {
    auto* ctx=gpu().ctx.Get();
    auto* device=gpu().device.Get();
    ReliefRenderer renderer(device,shaders());
    ReliefSettings s;
    s.regional=s.audit_power=s.bubbles=true;
    s.relief=.035f;s.convergence_q=.025f;s.soft=.02f;s.hard=.05f;s.follow=false;
    for(auto dims: {std::array<int,4>{1920,1080,1920,1080},{1920,1080,1280,720},{641,359,517,301}}) {
        auto [w,h,dw,dh]=dims;
        renderer.restart();
        auto colour=make_texture(device,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE);
        auto depth=make_texture(device,dw,dh,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE);
        std::vector<uint32_t> rgb(w*h);
        std::vector<float> z(dw*dh);
        for(unsigned p=0;p<rgb.size();++p)rgb[p]=0xff000000u|((p*0x98765321u^(p*6581u>>3))&0xffffff);
        ctx->UpdateSubresource(colour.tex.Get(),0,nullptr,rgb.data(),w*4,0);
        unsigned excluded=0,altered=0,moved=0;
        for(unsigned k=0;k<12;++k) {
            // Deliberately put an extreme foreground inside the forbidden
            // tile, with intervening near and far layers on all four sides.
            s.excluded_region=1u<<k;
            for(int y=0;y<dh;++y)for(int x=0;x<dw;++x) {
                unsigned bit=4*(3*y/dh)+4*x/dw;
                z[y*dw+x]=bit==k ? .99f : ((x/83+y/97)&1) ? .008f : .042f;
            }
            ctx->UpdateSubresource(depth.tex.Get(),0,nullptr,z.data(),dw*4,0);
            renderer.render(ctx,colour.srv.Get(),depth.srv.Get(),{true},s,1000.f/24,nullptr,
                            {k+1,1000.+k*1000./24,1,true});
            auto l=grab(renderer.eye(0).tex.Get()),r=grab(renderer.eye(1).tex.Get());
            auto d=grab_floats(renderer.disparity().tex.Get());
            ReliefRenderer::PowerSample stats;
            CHECK(renderer.read_power(ctx,stats) && stats.original==k+1 && stats.excluded==1u<<k &&
                  stats.cells[3*k] && !stats.cells[3*k+2]);
            for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
                const int p=y*w+x;
                if(unsigned(4*(3*y/h)+4*x/w)==k) {
                    ++excluded;
                    altered+=d[p]!=0 || std::memcmp(l.at(x,y),&rgb[p],3) || std::memcmp(r.at(x,y),&rgb[p],3);
                } else moved+=std::memcmp(l.at(x,y),r.at(x,y),3)!=0;
            }
        }
        CHECK_MSG(!altered && excluded==unsigned(w*h) && moved>unsigned(7*w*h),
                  "%dx%d depth %dx%d excluded %u altered %u outside %u",w,h,dw,dh,excluded,altered,moved);
    }
}

TEST(regional_field_stable_guide_preserves_unaffected_surface) {
    Rig b,guide;
    b.s.regional=true;
    gpu().ctx->UpdateSubresource(guide.colour.tex.Get(),0,nullptr,guide.rgb.data(),4*W,0);
    const auto full=std::abs(b.s.relief*W*(.02f/b.s.convergence_q-1.f));
    for(unsigned i=0;i<31;++i) {
        b.s.excluded_region=(i==11 || i==12) ? 1u : 0u;
        // The separate HUD treatment can change the input to the eyes.
        // The motion guide is identical on each original, including re-entry.
        b.rgb=guide.rgb;
        if(!b.s.excluded_region)for(auto& c:b.rgb)c^=0xffffffu;
        b.draw(i+1,1000.+i*1000./24,false,true,1,guide.colour.srv.Get());
        if(i>=11) CHECK(std::abs(b.disparity()[middle])/full>.99f);
        if(i>=13) {
            const double u=-std::expm1(-(double(i)-13.)*1000./24/74);
            const double expected=.45+.55*u*(.20+.80*u);
            const auto d=b.disparity();
            CHECK(std::abs(std::abs(d[15*W+20])/full-expected)<.001f);
            CHECK(std::abs(std::abs(d[15*W+40])/full-expected)<.001f);
        }
    }
}

TEST(regional_field_progressive_start_and_no_depth) {
    Rig b;
    b.s.regional=true;
    const auto full=std::abs(b.s.relief*W*(.02f/b.s.convergence_q-1.f));
    for(unsigned i=0;i<14;++i) {
        const double ms=i*1000./24;
        b.draw(i+1,1000.+ms);
        const double u=-std::expm1(-ms/74.);
        const auto expected=.45+.55*u*(.20+.80*u);
        CHECK(std::abs(std::abs(b.disparity()[middle])/full-expected)<.0001);
    }
    b.draw(15,1590.,true);
    CHECK(!b.renderer.bubble_tracks() && !worst(b.eye(0),b.eye(1)));
    b.draw(16,1632.);
    CHECK(std::abs(std::abs(b.disparity()[middle])/full-.45)<.0001);
}

TEST(bubble_field_tracks_translation_both_ways_and_rejects_occluded_history) {
    Rig b;
    // A textured foreground slides to the right, exposing an unrelated rear plane.
    const auto panel=[&](int t){
        for(int y=0;y<H;++y)for(int x=0;x<W;++x){
            int p=y*W+x;
            const bool wall=x>=50+t&&x<94+t&&y>=10&&y<80;
            b.z[p]=wall?.043f:.012f;
            b.rgb[p]=wall?Rig::pattern(x-t,y):Rig::pattern(x+200,y);
        }
    };
    panel(0);b.draw(1,1000);b.cold();
    for(int i=1;i<=8;++i){panel(i);b.draw(1+i,1000+i*40.);}
    const auto v=b.tracks();
    int translated=0,claimed=0;
    float most=0;
    for(int y=12;y<78;++y)for(int x=60;x<100;++x){
        const int i=y*W+x;
        translated+=v[2*i+1]==float(i)&&v[2*i]>.93f;
    }
    // What the panel uncovers is more of the rear plane beside it: it has that plane's
    // strength, never a predecessor, and never more than the plane has earned.
    for(int y=12;y<78;++y){
        claimed+=v[2*(y*W+57)+1]!=0;
        most=std::max(most,v[2*(y*W+57)]-v[2*(y*W+40)]);
    }
    std::printf("    translation 1 cell: %d/2640, predecessors on reveal %d/66\n",translated,claimed);
    CHECK(translated==2640 && !claimed && most<=.001f);
    // Whole-picture translation by two in x and one in y, including slopes.
    b.renderer.restart();
    for(int k=0;k<=1;k++){
        for(int y=0;y<H;++y)for(int x=0;x<W;++x){
            b.rgb[y*W+x]=Rig::pattern(x-2*k,y-k);
            b.z[y*W+x]=.012f+.0002f*(x-2*k);
        }
        b.draw(k+1,2000+40.*k);
    }
    const auto u=b.tracks();
    CHECK(u[2*middle+1]==float(middle-W-2+1));
    CHECK(u[2*middle]>.3f);
    // A source can't donate twice when its copy has two equal destinations.
    for(int i=0;i<W*H;++i) b.rgb[i]=0xff000000u;
    std::fill(b.z.begin(),b.z.end(),.03f);
    b.rgb[middle]=0xffff0000u;
    b.draw(3,2080);b.draw(4,2120);
    b.rgb[middle]=0xff000000u;
    b.rgb[middle-1]=b.rgb[middle+1]=0xffff0000u;
    b.draw(5,2160);
    const auto dup=b.tracks();
    CHECK(!dup[2*(middle-1)+1]&&!dup[2*(middle+1)+1]);
}

TEST(bubble_field_new_surface_cannot_pump_the_wall_and_maturation_uses_time) {
    Rig b;
    std::fill(b.z.begin(),b.z.end(),.036f);
    b.draw(1,1000);
    const auto first=b.disparity()[middle];
    b.draw(2,1040);
    const float after40=b.disparity()[middle];
    CHECK(after40>first && first>0);
    for(int i=3;i<=14;++i)b.draw(i,1000.+40.*(i-1));
    const auto previous=b.disparity();
    // A cut on the right, with a different near plane. The other side
    // stays hot and the new patch starts attenuated at its own disparity.
    for(int y=0;y<H;++y)for(int x=80;x<W;++x)b.z[y*W+x]=.060f;
    b.draw(15,1560);
    auto a=b.disparity(),state=b.tracks();
    CHECK(state[2*(middle-20)]>.99f&&state[2*(middle+20)]==0);
    CHECK(std::abs(a[middle-20]-previous[middle-20])<.01f);
    const float acquired=a[middle+20];
    CHECK(acquired>a[middle-20]);
    for(int i=16;i<=25;++i)b.draw(i,1000.+40.*(i-1));
    const auto warm=b.disparity();
    CHECK(acquired<.8f*warm[middle+20]);
    CHECK(warm[middle+20]<b.s.hard*W);
    CHECK(worst(b.eye(0),b.eye(1))>0);
    // A changing coloured rectangle on a single plane must not emboss a logo.
    for(int y=30;y<60;y++)for(int x=35;x<45;x++)b.rgb[y*W+x]^=0x00ffffff;
    b.draw(26,2000);
    a=b.disparity();
    float error=0;
    for(int y=8;y<H-8;++y)for(int x=22;x<76;++x)
        error=std::max(error,std::abs(a[y*W+x]-a[middle-20]));
    CHECK(error<.001f);
    std::printf("    immobile wall variation %.6f px, new surface %.3f -> %.3f px\n",
                error,acquired,warm[middle+20]);
    b.renderer.restart();
    b.draw(1,3000);
    for(int i=1;i<=4;++i)b.draw(1+i,3000.+10.*i);
    CHECK(std::abs(b.disparity()[middle-20]-after40)<.001f);
}

TEST(bubble_field_gap_duplicate_restart_layout_and_bypass) {
    Rig b;
    b.draw(1,1000);b.draw(2,1040);
    const auto old=b.tracks(),d=b.disparity();
    CHECK(old[2*middle]>.3f);
    b.draw(2,1040,false,false);
    CHECK(old==b.tracks()&&d==b.disparity());
    b.draw(2,1040);CHECK(old==b.tracks());
    b.draw(3,1080,true);
    CHECK(!b.renderer.bubble_tracks());
    const auto gap=b.disparity();
    CHECK(std::all_of(gap.begin(),gap.end(),[](float v){return v==0;}));
    CHECK(b.eye(0).px==b.eye(1).px);
    b.draw(4,1120);b.cold();
    b.draw(6,1160);CHECK(b.tracks()[2*middle]>0);
    b.draw(7,1500);b.cold();
    b.draw(8,1540);b.draw(3,1580);b.cold();
    b.draw(4,1620);b.draw(5,1610);b.cold();
    b.draw(6,1660);b.draw(7,1700,false,true,2);b.cold();
    b.draw(8,1740,false,true,2);b.renderer.restart();b.draw(9,1780,false,true,2);b.cold();
    b.layout=DepthLayout(false);
    b.draw(10,1820,false,true,2);b.cold();
    b.draw(11,1860,false,true,2);
    b.s.relief=0;b.draw(12,1900);CHECK(!b.renderer.bubble_tracks());
    b.s.relief=.015f;b.s.bubbles=false;b.draw(13,1940);
    const auto ref=b.disparity();const auto l=b.eye(0),r=b.eye(1);
    b.s.bubbles=true;b.draw(0,0);
    CHECK(!b.renderer.bubble_tracks()&&b.disparity()==ref);
    CHECK(b.eye(0).px==l.px&&b.eye(1).px==r.px);
}

TEST(bubble_field_odd_grid_near_far_held_and_bounded_eyes) {
    Rig b(451,257);
    b.layout=DepthLayout(true,.8f,.9f);
    for(int y=0;y<257;++y)for(int x=0;x<451;++x)
        b.z[451*y+x]=x<170?.01f:x<238?.025f:x<350?.08f:.86f;
    b.s.bubbles=false;b.draw(1,1000);
    const auto baseline=b.disparity();
    b.s.bubbles=true;
    for(int i=0;i<6;++i){
        b.draw(i+2,1040.+40.*i);
        const auto d=b.disparity();
        bool safe=true;
        for(size_t p=0;p<d.size();++p){
            safe &= std::isfinite(d[p])&&std::abs(d[p])<=std::abs(baseline[p])+.0001f &&
                    baseline[p]*d[p]>=0;
            if(p%451>=360)safe &= d[p]==baseline[p];
        }
        CHECK(safe);
        if(!i)std::printf("    zero plane: base %.9f regulated %.9f px\n",baseline[100*451+200],d[100*451+200]);
        CHECK(std::abs(baseline[100*451+200])<.00001f && std::abs(d[100*451+200])<.00001f);
        CHECK(d[100*451+80]<0&&d[100*451+300]>0);
    }
}

TEST(bubble_field_preserves_order_for_a_revealed_floor_and_a_side_wall) {
    Rig b;
    for (int pass=0;pass<4;++pass) {
        const bool reversed=pass<2,vertical=pass%2==0;
        b.layout=DepthLayout(reversed);
        b.renderer.restart();
        const auto hw=[&](float v){return reversed?v:1-v;};
        for(bool behind:{false,true}){
            b.renderer.restart();
            std::fill(b.z.begin(),b.z.end(),hw(behind?.012f:.047f));
            b.draw(1,1000);b.draw(2,1120);b.draw(3,1240);b.draw(4,1360);
            for (int y=0;y<H;++y)for(int x=0;x<W;++x)
                if (vertical?y>=45:x>=80)b.z[y*W+x]=hw(behind?.010f:.050f);
            b.draw(5,1400);
            const auto v=b.disparity();
            float a=v[middle-(vertical?W:1)*12],c=v[middle+(vertical?W:1)*12];
            CHECK(behind?(c<a&&a<0):(c>a&&a>0));
        }
    }
}

TEST(bubble_field_recoveries_stay_bounded_at_24Hz_and_missing_data_stay_flat) {
    Rig b;
    b.s.relief=.015f;
    std::fill(b.z.begin(),b.z.end(),.008f);
    const double period=1000./24.;
    double now=1000;
    uint64_t id=1;
    b.s.bubbles=false;b.draw(id++,now);
    const auto base=b.disparity()[middle];
    b.s.bubbles=true;
    for(int hold:{46,32,47,47,32,47}){
        now+=period;
        b.draw(id++,now,true);
        CHECK(!b.renderer.bubble_tracks()&&b.disparity()[middle]==0);
        now+=period;
        b.draw(id++,now);b.cold();
        const float initial=b.disparity()[middle]/base;
        CHECK(std::abs(initial-.45f)<.00001f);
        if(hold>period){
            b.draw(id++,now+period);
            const float next=b.disparity()[middle]/base;
            CHECK(next>initial&&next<.65f);
        }
        now+=hold;
    }
    for(int i=0;i<16;++i){now+=period;b.draw(id++,now);}
    CHECK(std::abs(b.disparity()[middle]/base-1)<.002f);
}

TEST(bubble_field_nonuniform_sampling_and_a_smaller_depth_map) {
    Rig b(321,181);
    const int w=160,h=90;
    b.depth=make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE);
    for(int y=0;y<h;++y)for(int x=0;x<w;++x)b.z[y*b.width+x]=x<80?.01f:.045f;
    for(int t=0;t<6;t++){
        b.draw(t+1,1000.+t*40.);
        const auto d=b.disparity();
        CHECK(d[90*321+154]<0&&d[90*321+166]>0);
        CHECK(std::all_of(d.begin(),d.end(),[](float v){return std::isfinite(v);}));
    }
    b.depth=make_texture(gpu().device.Get(),321,181,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE);
    b.draw(7,1240);b.cold();
}

// The strength belongs to the surface, not to the cell that looks at it. Bars before a
// wall slide under the grid by what is no whole number of cells: once settled, nothing
// may change but the place of things.
TEST(bubble_field_strength_stays_on_surfaces_that_slide_under_the_grid) {
    constexpr int w=1120,h=200;
    for(const int speed:{1,5,11}) {
        Rig b(w,h);
        b.s.regional=true;
        const auto bar=[](int x){return x%83<9||x%83==40;};       // wide, and of one pixel
        const auto scene=[&](int t){
            for(int y=0;y<h;++y)for(int x=0;x<w;++x){
                const int at=x+t;
                b.z[y*w+x]=bar(at)?.040f:.026f+.000002f*at;
                b.rgb[y*w+x]=Rig::pattern(at/3,y/3);
            }
        };
        std::vector<float> was;
        size_t jumps=0,seen=0;
        float weakest=1e9f,strongest=0;
        for(int n=0;n<24;++n){
            scene(speed*n);
            b.draw(n+1,1000+42.*n);
            const auto now=b.disparity();
            for(int y=8;n>16&&y<h-8;++y)for(int x=100;x<w-120;++x){
                const size_t i=y*w+x;
                jumps+=std::abs(now[i]-was[i+speed])>.25f;
                ++seen;
                if(bar(x+speed*n)){
                    weakest=std::min(weakest,now[i]);
                    strongest=std::max(strongest,now[i]);
                }
            }
            was=now;
        }
        std::printf("    %2d pixels a picture: %.3f %% of the disparities jump, bars %.2f to %.2f px\n",
                    speed,100.*jumps/seen,weakest,strongest);
        CHECK(jumps*1000<seen);
        CHECK(weakest>.9f*strongest);
    }
}

TEST(bubble_field_grid_is_fine_at_every_size) {
    for(const auto [w,h]:{std::pair{2560,1440},{1920,1080},{3840,2160},{1080,1920}}) {
        Rig b(w,h);
        b.draw(1,1000);
        D3D11_TEXTURE2D_DESC d;
        b.renderer.bubble_tracks()->tex->GetDesc(&d);
        CHECK_MSG(std::max(d.Width,d.Height)>=640&&std::max(d.Width,d.Height)<=768,
                  "%dx%d: %ux%u cells",w,h,d.Width,d.Height);
    }
}
