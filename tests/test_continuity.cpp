// Trace one sequence all the way from a stamped D3D12 pair to both eyes
// and the frame-packed D3D11 target. Synchronous readbacks are test-only.
#include "bridge12_for_tests.h"
#include "bridge/surface_channel.h"
#include "apps/grid_assist.h"
#include "core/surface_memory.h"
#include "cloud_scene.h"
#include "core/colour_columns.h"
#include "core/depth_cloud.h"
#include <limits>
#include "addon/depth_follow.h"
#include "relief/packer.h"
#include "relief/relief.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cstdlib>

using namespace sj3d;
using namespace sj3d::test;
namespace {
constexpr int W=320,H=180;
constexpr auto copyState=D3D12_RESOURCE_STATE_COPY_DEST;

// Near panels leave the field, revealing a second plane with a different
// apparent speed. Discontinuities are rasterised independently for RGB and Z.
struct Field {
    std::vector<uint32_t> rgb;
    std::vector<float> z;
    Field(int t,int fault) : rgb(W*H), z(W*H) {
        auto surface=[](int x,int y,int frame) {
            const int s=std::min(frame,46);
            const int half=20+2*s;
            const int panel=x<W/2-half || x>=W/2+half;
            const int row=(y+3)/23;
            const int shift=panel ? 2*s : s;
            const int u=(x+shift+7*row+13*panel)%42;
            return 2*panel+int(u<12+row%5);
        };
        for(int y=0;y<H;++y)for(int x=0;x<W;++x){
            int p=y*W+x;
            const int c=surface(x,y,t);
            int d=surface(x,y,fault==1?t-1:t);
            if(fault==2)d=surface((x+15)%W,y,t);
            if(fault==5 && x<W/2)d=surface(x,y,t-1);
            const unsigned intensity=t<16?70:5;
            const unsigned value=3+intensity*unsigned(c==2?1:c==1?2:c);
            rgb[p]=0xff000000u|(fault==3?0u:value*0x010101u);
            z[p]=(fault==6?.02f:.001f)*float(1<<d);
        }
    }
};

struct Output {
    Gpu& g;
    ShaderLibrary shaders;
    ReliefRenderer renderer,reference;
    Packer packer;
    Texture packed;
    explicit Output(Gpu& device):g(device),renderer(g.device.Get(),shaders),
        reference(g.device.Get(),shaders),packer(g.device.Get(),shaders) {
        const auto& layout=layout_of(Signal::Fp1080);
        packed=make_texture(g.device.Get(),layout.width,layout.height,DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                            D3D11_BIND_RENDER_TARGET);
    }
    void verify(const BridgeFrame& frame,const Field& a,bool pack,bool direct,float elapsed,bool bubbles=false,bool regional=false,
                const SurfaceHints* hints=nullptr) {
        ReliefSettings rs;
        rs.follow=true;rs.relief=frame.info.flat?0.f:.015f;
        rs.convergence_q=.005f;
        rs.bubbles=bubbles;
        rs.regional=regional;
        rs.surfaces=hints;
        rs.excluded_region=frame.info.excluded_region;
        rs.double_exclusion=frame.info.double_exclusion;
        const ReliefOriginal tag{frame.info.frame_id,1000.+double(frame.info.frame_id)*1000./24.,1,true};
        renderer.render(g.ctx.Get(),frame.color.Get(),frame.info.flat?nullptr:frame.depth.Get(),{true},rs,elapsed,nullptr,tag);
        if(bubbles) CHECK((renderer.bubble_tracks()!=nullptr)==!frame.info.flat);
        auto bytes=read_back(g.device.Get(),g.ctx.Get(),renderer.disparity().tex.Get());
        bool nonzero=false;
        for(size_t p=0;p<a.z.size();++p){
            float d=0;
            std::memcpy(&d,bytes.data()+p*4,4);
            CHECK(std::isfinite(d) && d>=-.015f*W-.001f && d<=rs.hard*W+.001f);
            if(rs.excluded_region&(1u<<(4*((p/W)*3/H)+(p%W)*4/W)))CHECK(d==0);
            nonzero|=std::abs(d)>.001f;
        }
        CHECK(nonzero!=frame.info.flat);
        auto eye=[&](int side){return read_back(g.device.Get(),g.ctx.Get(),renderer.eye(side).tex.Get());};
        const auto l=eye(0),r=eye(1);
        CHECK((l==r)==frame.info.flat);
        if (direct && !frame.info.flat) {
            // Same original, separate D3D11 textures. Neither the bridge
            // nor its convergence state supplies the reference renderer.
            const auto c=make_texture(g.device.Get(),W,H,DXGI_FORMAT_R8G8B8A8_UNORM,
                                      D3D11_BIND_SHADER_RESOURCE,a.rgb.data(),W*4);
            const auto z=make_texture(g.device.Get(),W,H,DXGI_FORMAT_R32_FLOAT,
                                      D3D11_BIND_SHADER_RESOURCE,a.z.data(),W*4);
            reference.render(g.ctx.Get(),c.srv.Get(),z.srv.Get(),{true},rs,elapsed,nullptr,tag);
            const auto grab=[&](const Texture& t){return read_back(g.device.Get(),g.ctx.Get(),t.tex.Get());};
            CHECK(bytes==grab(reference.disparity()));
            CHECK(l==grab(reference.eye(0)));
            CHECK(r==grab(reference.eye(1)));
        }
        if(!pack)return;
        packer.render(g.ctx.Get(),packed.rtv.Get(),Signal::Fp1080,renderer.eye_linear(0),renderer.eye_linear(1));
        const auto pair=read_back(g.device.Get(),g.ctx.Get(),packed.tex.Get());
        constexpr size_t stride=1920*4;
        CHECK(pair.size()==stride*2205);
        CHECK((std::memcmp(pair.data(),pair.data()+stride*1125,stride*1080)==0)==frame.info.flat);
        bool black=true;
        for(size_t k=stride*1080;k<stride*1125;k+=4)
            black&=(pair[k]|pair[k+1]|pair[k+2])==0;
        CHECK(black);
    }
};

void traverse(bool change,int fault,bool lost_copy=false,bool sparse=false,bool reveal=false,bool bubbles=false,bool regional=false) {
    Pair12 b(L"continuity_chain");
    if(regional)b.consumer.regional_depth(true);
    Output output(b.engine);
    if(bubbles) {
        output.renderer.prepare_bubbles();
        output.reference.prepare_bubbles();
    }
    CHECK(b.producer.start_signals());
    ComPtr<ID3D12CommandQueue> render;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"writer");
    StampWriter12 stamps;
    ComPtr<ID3D12Resource> marker,depth;
    DepthSurvey survey;
    DepthFollow follow;
    FrameWatch::Choice scene{};
    scene.depth=31;
    std::vector<DepthSurvey::Candidate> sources={{scene,DepthSite::AcrossQueuesSaved,true,true,0,8}};
    unsigned admitted=0,stereo=0,flat=0,invalid=0,returns=0,probes=0,missing=0;
    bool last=false;
    int displayed=-1;
    for(int t=0;t<66;++t){
        const uint64_t id=uint64_t(t+1);
        const double now=1000.+1000.*t/24.;
        if(lost_copy && t==29) {
            follow.held(id);
            BridgeFrame absent;
            CHECK(!b.consumer.acquire(b.engine.ctx.Get(),absent,0));
            ++missing;
            continue;
        }
        if(change && t==30)survey.forget_queues(true);
        const bool cut=fault==7 && t>=30;
        if(cut && t==30) {
            depth.Reset();
            sources[0].scene.depth=32;
        }
        const bool recover=survey.recent(now);
        const auto pick=survey.choose(sources,now,true,recover);
        auto* track=survey.tracked(sources,0);
        const auto token=track->token;
        const bool probe=pick.probe==0;
        const bool priv=pick.hold || (recover && !track->rejected && pick.show<0);
        auto m=follow.plan(track,true,pick.show==0,probe,id,now,b.producer.ready_to_recover(),
                           b.producer.continuous(),priv,nullptr,b.producer.mapped(token));
        if(m==FollowMode::Watch && (pick.hold || (recover && !track->rejected)))m=FollowMode::Off;
        const bool deliver=pick.show==0 || conditional(m);
        const bool watching=m==FollowMode::Watch || (m==FollowMode::Search && !probe);
        const int error=t==(reveal?63:30)?fault:0;
        if(lost_copy && t==30)CHECK(m==FollowMode::Reconnect);
        if(cut && !track->validated)CHECK(!conditional(m));
        Field a(cut?65-t:t,error);
        if (reveal && t>=60) {
            // The camera has settled and the ordinary survey has just
            // withdrawn. One wall opens locally while the rest stays put.
            if (t==60) CHECK(m==FollowMode::Continue);
            for (int y=26;y<38;++y) for (int x=90;x<102;++x) {
                const int p=y*W+x;
                if (x/2-45<t-60) a.rgb[p]=0xff090909u;
                if (x/2-45<t-60-int(error==8)) a.z[p]=.00025f;
            }
            if (t%2==0) a.z[91*W+161]=std::nextafter(a.z[91*W+161],1.f);
        }
        if (sparse) {
            // Same geometry throughout. After normal validation only one
            // in three boundaries still has visible colour contrast.
            for (int y=0;y<H;++y) for (int x=0;x<W;++x) {
                const int u=x/2+std::min(t,46)+3*(y/28);
                const int n=u/10;
                const int z=(u-int(error==5 && x<W/2))/10;
                a.z[y*W+x]=(z&1) ? .008f : .002f;
                const unsigned c=t<16 ? ((n&1)?200:3) : (((n/3)&1)?18:5);
                a.rgb[y*W+x]=0xff000000u|c*0x010101u;
            }
            if (t==30) CHECK(m==FollowMode::Continue);
        }
        auto color=b.game.texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                  a.rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
        auto upload=b.game.texture(W,H,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,a.z.data(),4,
                                   depth ? D3D12_RESOURCE_STATE_COPY_SOURCE : copyState);
        b.game.begin();
        if (depth) b.game.list->CopyResource(depth.Get(),upload.Get());
        else depth=upload; // one physical lifetime, including across token changes
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run(); b.game.finish();
        using Pic=BridgeProducer12::Picture;
        const Pic z{depth.Get(),copyState};
        const DepthProbe12 test{token,depth.Get(),copyState,true};
        const bool join=deliver || watching || probe;
        if(priv && !probe && !deliver){++missing;continue;}
        const auto sent=b.producer.publish(b.game.queue.Get(),{color.Get(),D3D12_RESOURCE_STATE_PRESENT},
            deliver?z:Pic{},{id,int64_t(now),true},Extra::None,{},0,probe?test:DepthProbe12{},
            join?render.Get():nullptr,join?Stamp12{marker.Get(),stamp+unsigned(error==4)}:Stamp12{},
            priv,{1,cut?22u:21u,token,true,false,
                  (pick.show>=0 || follow.observable(*track,now))?uintptr_t(render.Get()):0},
            token,m,watching?z:Pic{});
        CHECK_MSG(sent==Publish::Done,"frame %d %s",t,b.producer.last_error().c_str());
        if(sent!=Publish::Done)return;
        if(probe){survey.submitted(token,now);++probes;}
        if(!priv){
            if(pick.show==0)survey.delivered(now);
            else survey.end_recovery();
        }
        b.producer.finish();
        const auto result=b.producer.poll_probe();
        CHECK(bool(result)==(probe && error!=4));
        if(result){
            const auto* signal=result->signals?&*result->signals:nullptr;
            const auto* entry=survey.observe(token,result->geometry,now,signal);
            const auto& v=result->geometry;
            follow.checked(*entry,now,signal && !signal->flip && v.edges>=100 && v.coverage<.5f &&
                           !v.inverted_regions.mask && v.upright>v.flipped);
        }
        BridgeFrame f;
        const bool shown=b.consumer.acquire(b.engine.ctx.Get(),f,priv?0:kWait);
        if(!shown)CHECK(priv);
        const bool valid=shown && !f.info.flat;
        if(!admitted && valid)admitted=unsigned(id);
        if(admitted){
            if(valid){++stereo;if(!last && id!=admitted)++returns;}
            else if(shown)++flat;
            else ++missing;
            if(error && valid)++invalid;
            last=valid;
        }
        if(std::getenv("SJ3D_TRACE_CHAIN"))
            std::printf("trace %d %d %d %llu %d %d %d %d %d %d %d %.4f\n",int(change),fault,t,token,
                int(m),probe,priv,shown,valid,int(track->validated),track->bad,track->upright);
        if(shown){
            CHECK(f.info.frame_id==id);
            auto rgb=bytes_of(b.engine,f.color.Get());
            CHECK(rgb.size()==a.rgb.size()*4 && !std::memcmp(rgb.data(),a.rgb.data(),rgb.size()));
            if(valid){
                auto data=bytes_of(b.engine,f.depth.Get());
                CHECK(data.size()==a.z.size()*4 && !std::memcmp(data.data(),a.z.data(),data.size()));
            }
            output.verify(f,a,t==0||t==12||t==30||t==31||t==55||(reveal && t>=60),
                          !fault,(t-displayed)*1000.f/24,bubbles,regional);
            displayed=t;
        }
    }
    std::printf("    %s change=%d fault=%d admitted=%u probes=%u stereo=%u flat=%u private=%u returns=%u incorrect=%u\n",
               reveal?"reveal":sparse?"sparse":"chain",int(change),fault,admitted,probes,stereo,flat,missing,returns,invalid);
    CHECK(admitted && admitted<16 && !invalid && !b.game.complaints());
    if(!fault)CHECK(stereo+missing==67-admitted && !flat && missing==unsigned(lost_copy) && !returns);
    // A corrupt GPU receipt purges the entire history. A rejected grid
    // with an intact identity can rebuild independent motion evidence.
    else if(fault==4)CHECK(!returns && !last && flat);
    else if(reveal)CHECK(flat && stereo>=57);
    else if(sparse)CHECK(returns==1 && last && flat>=1 && stereo>25);
    else CHECK(returns==1 && last && flat && stereo>25);
}
} // namespace

namespace {
using CloudMode=FollowMode;
SignalFrame corridor_frame(uint64_t id,uint64_t token,CloudMode mode) {
    return {{3,2,token,true,false,42},id,id*10,1,2560,1440,24,0,2560,1440,false,mode,id*4};
}
// Slats in the second row, mostly one level apart. Only their upper strip
// has visible edges. Project the same world into two adjacent originals.
SignalGrid dark_slats(int step) {
    constexpr float turn=.014f;
    auto grid=corridor(float(step),0.f,turn);
    const float a=turn*step,c=std::cos(a),s=std::sin(a);
    for(int y=0;y<90;++y)for(int x=0;x<160;++x) {
        const float u=(float(x)-79.5f)/80.f,v=(float(y)-44.5f)/80.f;
        const float dz=c-s*u;
        const float X=80.f*(c*u+s)/dz+80.f,Y=80.f*v/dz+45.f;
        if(X<40 || X>=80 || Y<30 || Y>=60)continue;
        const bool front=(int(X/3.f)&1)!=0;
        const unsigned level=front?(Y<36.f?11u:5u):4u;
        grid[y*160+x]={level*0x010101u,.01f*dz/(front?4.f:7.f)};
    }
    return grid;
}
}

namespace {
// A static textured wall and a darker set of slats viewed under yaw.
// The world texture is fixed. The sampler moves across it on every step.
SignalGrid turning_slats(int step) {
    const float turn=.012f;
    static const auto base=corridor(0.f);
    SignalGrid grid{};
    const float a=turn*step,c=std::cos(a),s=std::sin(a);
    for(int y=0;y<90;++y)for(int x=0;x<160;++x) {
        const float u=(float(x)-79.5f)/80.f,v=(float(y)-44.5f)/80.f;
        const float dz=c-s*u;
        const float X=80.f*(c*u+s)/dz+80.f,Y=80.f*v/dz+45.f;
        int j=std::clamp(int(X),0,159)+160*std::clamp(int(Y),0,89);
        grid[y*160+x]=base[j];grid[y*160+x].z*=dz;
        if(X<40 || X>=80 || Y<30 || Y>=60)continue;
        const bool front=(int(X/4.f)&1)!=0;
        const unsigned level=4u+unsigned(front)+unsigned((int(X/2.5f)+int(Y/4.f))%2)*2+unsigned((int(X+1.f)%3)==0)*3;
        grid[y*160+x]={level*0x010101u,.01f*dz/(front?4.f:7.f)};
    }
    return grid;
}
}

TEST(continuity_colour_columns_preserve_samples_and_positions) {
    SignalGrid grid{};
    for(int y=0;y<90;++y)for(int x=0;x<160;++x) {
        const unsigned n=unsigned((y/(x%9+1))*173+x*31);
        grid[y*160+x].rgb=x==0 ? 0u : (n*0x10371u & 0x00ffffffu);
    }
    grid[160*5].rgb=0x01000000u;
    grid.back().rgb=0xffffffffu;
    const ColourColumns columns(grid);
    for(int x=0;x<160;++x) {
        int next=0;
        columns.spans(grid,x,[&](int first,int end,uint32_t colour){
            CHECK(next==first && end>first && end<=90);
            if(first)CHECK(grid[(first-1)*160+x].rgb!=colour);
            for(int y=first;y<end;++y)CHECK(grid[y*160+x].rgb==colour);
            next=end;
        });
        CHECK(next==90);
    }
    for(int i=0;i<14400;++i)for(int step:{1,160,-160}) {
        if(i+step<0 || i+step>=14400 || (step==1 && i%160==159))continue;
        int expected=0;
        for(int shift:{0,8,16})expected=std::max(expected,
            std::abs(int(grid[i].rgb>>shift&255)-int(grid[i+step].rgb>>shift&255)));
        CHECK(columns.jump(i,step)==expected);
    }
}

TEST(continuity_density_targets_curvature_and_keeps_fit_samples_separate) {
    using cloud::Density;
    for(bool rev:{false,true})for(bool flip:{false,true}) {
        const cloud::View view{80,80,1,rev,flip};
        SignalGrid grid{};
        for(int i=0;i<14400;i++) {
            const float q=.25f+float(i%160+2*(i/160))/2048;
            grid[i].z=rev?q:1-q;
            grid[i].rgb=(i&1)?0xffffffu:0u;
        }
        for(int k=0;k<12;k++)CHECK(Density::select(grid,view,k)==0);
        // An unlit raised patch entirely inside block 12 of region 5.
        for(int y=43;y<47;y++)for(int x=58;x<62;x++) {
            grid[y*160+x].z=rev?.75f:.25f;
            grid[view.colour(y*160+x)].rgb=0;
        }
        CHECK(Density::select(grid,view,5)==(1u<<12));
        for(int y=43;y<47;y++)for(int x=58;x<62;x++)
            grid[view.colour(y*160+x)].rgb|=0xff000000u;
        CHECK(Density::select(grid,view,5)==0);
        for(int y=0;y<90;y++)for(int x=0;x<160;x++) {
            if(x%3==0 && y%3==0)CHECK(!Density::independent(x,y));
            if(x%2==0 && y%2==0)CHECK(!Density::independent(x,y));
        }
    }
}

TEST(continuity_density_distinguishes_a_plane_from_a_duplicated_edge) {
    for(bool flip:{false,true}) {
        const cloud::View view{80,80,1,true,flip};
        cloud::Pose pan{{0,.014f,0},{}};
        SignalGrid grid{};
        for(int i=0;i<14400;++i) {
            grid[i].z=.25f;
            grid[view.colour(i)].rgb=unsigned(i);
        }
        CHECK(cloud::seams(grid,grid,view,pan).broken==0);
        for(int i=0;i<14400;++i)grid[i].z+=float(i%160+2*(i/160))/2048;
        auto shifted=grid;
        for(int y=30;y<60;y++)for(int x=40;x<80;x++) {
            const int i=y*160+x;
            shifted[i].z=grid[i+1].z;
        }
        const auto edges=cloud::seams(grid,shifted,view,pan);
        CHECK(edges.broken==((1u<<5)|(1u<<6)));
        CHECK(edges.axis[1]==(1u<<5) && edges.axis[0]==(1u<<6));
        CHECK(cloud::seams(shifted,shifted,view,pan).broken==0);
    }
}

TEST(continuity_density_requires_motion_in_both_channels_across_regions) {
    for(bool rev:{true,false})for(bool flip:{false,true}) {
        const cloud::View view{80,80,1,rev,flip};
        CloudProof r;
        r.opening=1u<<5;
        r.scale=1;
        r.yaw=.014f;
        r.pitch=.002f;
        const auto pose=cloud::rescaled(r,view);
        auto info=corridor_frame(2,1,CloudMode::Map);
        info.source.reversed=rev;
        info.source.flip=flip;
        SignalGrid old{},now{};
        for(unsigned i=0;i<14400;i++) {
            const unsigned h=i*2654435761u;
            const float q=.2f+float(h>>24)*.002f;
            old[i].z=rev?q:1-q;
            old[view.colour(i)].rgb=(h^(h>>11))&0xffffffu;
        }
        for(int y=0;y<90;y++)for(int x=0;x<160;x++) {
            const auto point=pose.apply(view.ray(x,y));
            float u,v;
            view.project(point,u,v);
            const int j=std::clamp(int(v+.5f),0,89)*160+std::clamp(int(u+.5f),0,159);
            const int i=y*160+x;
            const float q=view.q(old[j])*point.z;
            now[i].z=rev?q:1-q;
            now[view.colour(i)].rgb=old[view.colour(j)].rgb;
        }
        CHECK(cloud::refine(old,now,info,r));
        CHECK(r.dense_tested==r.opening && std::popcount(r.blocks)<=8);
        CHECK(std::popcount(r.supported)>=2 && !(r.supported&~r.blocks));
        CHECK(r.rays>=40 && r.rays<=8*8*6);
        for(int fault=0;fault<4;fault++) {
            SignalGrid changed=now;
            for(int y=0;y<30;y++)for(int x=0;x<40;x++) {
                const int i=y*160+x,j=view.colour(i);
                if(fault==0)changed[i].z=old[i].z;
                if(fault==1)changed[j].rgb=old[j].rgb;
                if(fault==2)changed[i].z=now[i+1].z;
                if(fault==3)changed[j].rgb|=0xff000000u;
            }
            CHECK(!cloud::refine(old,changed,info,r));
        }
        r.opening|=1;
        CHECK(!cloud::refine(old,now,info,r));
    }
}

TEST(continuity_first_hold_requires_the_same_offset_in_the_same_region) {
    for(bool horizontal:{false,true})for(bool flip:{false,true}) {
        const auto stripes=[&](int direction,int band) {
            SignalGrid grid{};
            for(int y=0;y<90;++y)for(int x=0;x<160;++x) {
                const int u=horizontal?x:y;
                const int tile=horizontal?y*3/90:x*4/160;
                const auto shifted=u+(band<0 || tile==band?direction:0);
                grid[y*160+x].z=((u+8)/8)%2 ? .2f : .7f;
                grid[(flip?89-y:y)*160+x].rgb=((shifted+8)/8)%2 ? 0x121212u : 0x030303u;
            }
            return cloud::registration(grid,true,flip);
        };
        // A displacement in one band alone does not win over the other bands.
        const auto current=stripes(1,0);
        CHECK(!current.repeated_shift(current));
        const int d=horizontal?0:2;
        CHECK(current.shift[d]!=0);
        const auto global=stripes(1,-1);
        CHECK(global.repeated_shift(current));
        CHECK(!global.repeated_shift(stripes(-1,0)));
        CHECK(!global.repeated_shift(stripes(0,0)));
        auto local=global;
        local.shift[d]=current.shift[d];
        CHECK(!local.repeated_shift(stripes(1,1)));
    }
}

TEST(continuity_two_baselines_confirm_only_a_fresh_opening) {
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    auto trial=std::make_unique<SignalHistory>();
    for(int k=-6;k<=4;k++) {
        const auto mode=k==-6?M::Admitted:h->mapped(1)?M::Map:M::Watch;
        h->append(corridor_frame(k+7,1,mode),turning_slats(k));
    }
    CHECK(h->mapped(1));
    const auto old=turning_slats(4),now=turning_slats(5);
    for(int fault=0;fault<=18;++fault) {
        *trial=*h;
        auto frame=corridor_frame(12,1,M::Map);
        SignalGrid grid=now;
        if(fault==1)frame.stamp-=4;
        if(fault==2)frame.stamp=0;
        if(fault==3)++frame.source.writer;
        if(fault==4)++frame.source.token;
        if(fault==5)++frame.source.epoch;
        if(fault==6)++frame.source.resource;
        if(fault==7)++frame.picture;
        if(fault==8)frame.tick+=101;
        if(fault==9)grid.back().z=std::numeric_limits<float>::quiet_NaN();
        if(fault==10)frame.follow=M::Watch;
        for(int y=30;y<60;++y)for(int x=40;x<80;++x) {
            const int i=y*160+x;
            if(fault==11)grid[i].z=old[i].z;
            if(fault==12)grid[i].rgb=old[i].rgb;
            if(fault==13)grid[i].z=0;
            if(fault==14)grid[i].rgb=0;
            if(fault>14){
                constexpr int d[]={1,-1,160,-160};
                grid[i].z=now[i+d[fault-15]].z;
            }
        }
        trial->append(frame,grid);
        const auto& m=trial->motion();
        CHECK_MSG(m.maintained==(fault==0),"two baselines fault %d %s",fault,cloud_name(m.cloud.result));
        if(!fault) {
            CHECK(m.cloud.temporal_tested==0x20 && m.cloud.temporal==0x20);
            CHECK(m.cloud.relative_tested && !m.cloud.relative && m.result==FollowResult::Mapped);
        } else CHECK(!m.cloud.temporal);
    }
    h->reset();
    h->append(corridor_frame(11,1,M::Admitted),old);
    h->append(corridor_frame(12,1,M::Map),now);
    CHECK(!h->motion().maintained && !h->motion().cloud.temporal_tested);
}

TEST(continuity_relative_peak_only_confirms_a_synchronous_opening) {
    using M=CloudMode;
    for(bool rev:{true,false})for(bool flip:{false,true}) {
        auto scene=[&](int i) {
            auto grid=dark_slats(i);
            if(flip)for(int y=0;y<45;++y)for(int x=0;x<160;++x)
                std::swap(grid[160*y+x].rgb,grid[160*(89-y)+x].rgb);
            if(!rev)for(auto& p:grid)p.z=1-p.z;
            return grid;
        };
        const auto a=scene(1),b=scene(2);
        auto h=std::make_unique<SignalHistory>();
        auto trial=std::make_unique<SignalHistory>();
        auto first=corridor_frame(1,1,M::Admitted);
        first.source.reversed=rev;
        first.source.flip=flip;
        h->append(first,a);
        for(auto mode:{M::Continue,M::Maintain,M::Map,M::Watch})for(int fault=0;fault<=13;++fault) {
            auto f=corridor_frame(2,1,mode);
            f.source=first.source;
            if(fault==9)f.stamp=first.stamp;
            if(fault==10)++f.source.token;
            if(fault==11)++f.picture;
            if(fault==12)++f.source.writer;
            auto grid=b;
            if(fault==13)grid[40*160+50].z=std::numeric_limits<float>::quiet_NaN();
            for(int y=30;y<60;++y)for(int x=40;x<80;++x) {
                const int i=y*160+x,j=flip?(89-y)*160+x:i;
                if(fault==1)grid[i].z=a[i].z;
                if(fault==2)grid[j].rgb=a[j].rgb;
                if(fault==3)grid[i].z=rev?0.f:1.f;
                if(fault>=4 && fault<=7) {
                    constexpr int shifts[]={1,-1,160,-160};
                    grid[i].z=b[i+shifts[fault-4]].z;
                }
                if(fault==8)grid[j].rgb=0;
            }
            *trial=*h;
            trial->append(f,grid);
            const auto& m=trial->motion();
            const bool publish=!fault && (mode==M::Continue || mode==M::Maintain);
            CHECK_MSG(m.maintained==publish && m.cloud.relative==!fault,
                "mode %d flip %d rev %d fault %d %s",int(mode),flip,rev,fault,cloud_name(m.cloud.result));
            if(!fault) {
                CHECK(m.cloud.relative_tested && m.cloud.opening==0x20 && (m.cloud.joint&0x20));
                CHECK((m.result==FollowResult::Mapped)==publish);
                CHECK(m.cloud.result==(publish?CloudResult::Accepted:CloudResult::Building));
            }
        }
    }
}

TEST(continuity_relative_motion_preserves_lateral_parallax) {
    // At a longer focal length, the foreground moves faster than the
    // back wall. A neighbouring ray can fit Z better at the silhouette.
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    const auto scene=[](int t) { return corridor(float(t),.068f,.003f,110.f); };
    h->append(corridor_frame(1,1,M::Admitted),scene(-5));
    for(int k=-3;k<=0;++k) {
        h->append(corridor_frame(6+k,2,M::Watch),scene(k));
        CHECK(!h->motion().maintained);
    }
    for(int k=1;k<=48;++k) {
        CHECK(h->mapped(2));
        const int phase=k<=12?k:k<=36?24-k:k-48;
        h->append(corridor_frame(6+k,2,M::Map),scene(phase));
        CHECK_MSG(h->motion().maintained,"step %d %s",k,cloud_name(h->motion().cloud.result));
    }
}

TEST(continuity_cloud_pose_and_unprepared_hold) {
    using M=CloudMode;
    for(bool rev:{true,false})for(bool flip:{true,false}) {
        auto h=std::make_unique<SignalHistory>();
        for(int i=0;i<9;++i) {
            auto f=corridor_frame(i+1,1,i==0?M::Admitted:i==1?M::Maintain:M::Map);
            f.source.reversed=rev;
            f.source.flip=flip;
            auto grid=corridor(float(std::min(i,6)));
            if(!rev)for(auto& p:grid)p.z=1-p.z;
            if(flip)for(int y=0;y<45;y++)for(int x=0;x<160;x++)
                std::swap(grid[160*y+x].rgb,grid[160*(89-y)+x].rgb);
            h->append(f,grid);
            const auto& p=h->motion();
            CHECK_MSG(p.maintained==(i>0),"original %d %s",i,cloud_name(p.cloud.result));
            if(i==0){CHECK(!h->continuous() && !h->mapped(1));continue;}
            CHECK(p.result==FollowResult::Mapped);
            if(i<=6) {
                CHECK(std::abs(p.cloud.yaw-.003f)<.00025f);
                CHECK(p.cloud.dx>.01f && p.cloud.dx<.016f);
                CHECK(p.cloud.dy>.001f && p.cloud.dy<.004f);
                CHECK(p.cloud.inliers>2000 && p.cloud.revealed>20);
            }
        }
    }
}

TEST(continuity_cloud_checks_rotation_when_local_contours_are_ambiguous) {
    // At the top, panel and background share the same two dark shades.
    // The textures still move with their respective surfaces.
    const auto turn=[](float step) {
        auto g=corridor(step,0.f,.014f);
        for(int y=1;y<45;y++)for(int x=1;x<159;x++) {
            auto& colour=g[y*160+x].rgb;
            const auto shade=colour&255;
            colour=(shade>=13 || shade==6?6u:2u)*0x010101u;
        }
        return g;
    };
    const auto before=turn(5),after=turn(6);
    auto h=std::make_unique<SignalHistory>();
    for(int fault=0;fault<5;++fault) {
        h->reset();
        auto a=before,b=after;
        for(int i=0;i<14400;++i) {
            const int right=i+(i%160!=159);
            if(fault==1 && i%160<80)b[i].z=after[right].z;
            if(fault==2 && i%160>=80)b[i].rgb=before[i].rgb;
            if(fault==3) { a[i].z=before[right].z;b[i].z=after[right].z; }
            if(fault==4 && i<7200)b[i].z=after[i+160].z;
        }
        h->append(corridor_frame(1,1,CloudMode::Admitted),a);
        h->append(corridor_frame(2,1,CloudMode::Maintain),b);
        const auto& m=h->motion();
        CHECK_MSG(m.maintained==(fault==0),"rotation fault %d",fault);
        if(!fault)CHECK(m.cloud.angular && m.result==FollowResult::Mapped);
    }
}

TEST(continuity_cloud_private_rebuild_without_a_vote) {
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    DepthSurvey::Track t{};
    t.site=DepthSite::AcrossQueuesSaved;
    t.resource=2;t.token=3;t.queue=42;t.reversed=true;t.orientation=1;
    t.confirmed=10;t.validated=true;
    DepthFollow policy;
    CHECK(policy.plan(&t,true,true,false,1,10)==M::Admitted);
    h->append(corridor_frame(1,3,M::Admitted),corridor(0));
    CHECK(policy.plan(nullptr,false,false,false,2,20)==M::Off);
    t.token=4;t.rejected=true;t.validated=false;t.confirmed=-1;t.orientation=0;
    t.last=29;t.edges=975;t.upright=.13f;t.flipped=.018f;
    policy.checked(t,30,true);
    for(int i=3;i<=10;++i) {
        const auto m=policy.plan(&t,true,false,false,i,10.*i,false,false,false,nullptr,h->mapped(t.token));
        CHECK(m==(i<7?M::Watch:M::Map));
        h->append(corridor_frame(i,4,m),corridor(float(i-3)));
        CHECK(h->motion().maintained==(i>=7));
        CHECK(!h->mapped(3));
        CHECK(h->mapped(4)==(i>=6));
    }
    CHECK(!t.validated && t.rejected && !t.votes.good() && t.confirmed==-1);
    auto veto=policy;
    veto.checked(t,105,false);
    CHECK(!conditional(veto.plan(&t,true,false,false,11,110,false,false,false,nullptr,true)));
    CHECK(!conditional(policy.plan(&t,true,false,false,11,1600,false,false,false,nullptr,true)));
    h->reset();
    for(int i=1;i<=8;i++) {
        h->append(corridor_frame(i,4,M::Watch),corridor(float(i)));
        CHECK(!h->mapped(4));
    }
}

TEST(continuity_cloud_regional_veto_and_private_recovery) {
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    const auto scene=[](int step){return corridor(float(step),.068f,-.006f);};
    // A turn produces a local colour veto at steps 3 and 6. The camera
    // remains observable on the other eleven zones, including the last
    // zones in the scan, which must not disappear behind an early return.
    for(int i=0;i<=6;++i) {
        const auto mode=i==0?M::Admitted:h->mapped(1)?M::Map:M::Watch;
        h->append(corridor_frame(i+1,1,mode),scene(i));
        const auto& m=h->motion();
        CHECK(m.maintained==(i==5));
        if(i==3 || i==6) {
            const unsigned veto=i==3?1u:16u;
            CHECK(m.cloud.result==CloudResult::Conflict);
            CHECK(m.cloud.colour==veto && m.cloud.veto()==veto);
            CHECK(m.cloud.regions==0xfff && m.cloud.persistent==(0xfffu^veto));
            CHECK(!h->mapped(1) && !m.cloud.streak);
        }
        if(i==4)CHECK(m.cloud.renewed && h->mapped(1) && !h->mapped(2));
    }

    auto t=std::make_unique<SignalHistory>();
    // A request already in the GPU queue when the veto arrived must
    // behave exactly like a private watch for this first clean pair.
    for(auto mode:{M::Watch,M::Map}) {
        *t=*h;
        t->append(corridor_frame(8,1,mode),scene(7));
        const auto& p=t->motion();
        CHECK(!p.maintained && p.cloud.renewed && t->mapped(1));
        CHECK(p.cloud.persistent==0xfef);
        t->append(corridor_frame(9,1,M::Map),scene(8));
        CHECK(t->motion().maintained && t->motion().result==FollowResult::Mapped);
        CHECK(t->motion().cloud.persistent==0xfef);
        t->append(corridor_frame(10,1,M::Map),scene(9));
        CHECK(t->motion().cloud.persistent==0xfff);
    }

    for(int fault=0;fault<13;++fault) {
        *t=*h;
        auto f=corridor_frame(8,1,M::Watch);
        auto grid=scene(7);
        switch(fault) {
        case 0: grid=scene(6);break; // rejected original repeated verbatim
        case 1: ++f.source.token;break;
        case 2: ++f.source.writer;break;
        case 3: ++f.source.resource;break;
        case 4: ++f.generation;break;
        case 5: ++f.picture;break;
        case 6: ++f.source.epoch;break;
        case 7: f.stamp-=4;break;
        case 8: f.tick+=101;break;
        case 9: grid.back().z=std::numeric_limits<float>::quiet_NaN();break;
        case 10: t->reset();break;
        case 11: f.source.flip=true;break;
        case 12: f.stamp=0;break;
        }
        t->append(f,grid);
        CHECK_MSG(!t->motion().maintained && !t->mapped(f.source.token) &&
                  !t->motion().cloud.persistent,"private reset %d",fault);
        t->append(corridor_frame(9,1,M::Map),scene(8));
        CHECK(!t->motion().maintained && !t->mapped(1));
    }
    // A renewed map must check the full copy, even on the first attempt.
    h->append(corridor_frame(8,1,M::Watch),scene(7));
    CHECK(h->mapped(1));
    auto stale=scene(8);
    const auto old=scene(7);
    for(int i=0;i<7200;++i)stale[i].z=old[i].z;
    h->append(corridor_frame(9,1,M::Map),stale);
    CHECK(!h->motion().maintained && !h->mapped(1) && !h->motion().cloud.persistent);
    h->append(corridor_frame(10,1,M::Watch),scene(9));
    CHECK(h->motion().cloud.result==CloudResult::Gap && !h->mapped(1));
}

TEST(continuity_cloud_checks_each_revealed_region_during_turns) {
    // Thin dark slats against the background straddle sensor samples.
    // The projected pose is known. Perturb just one 40 x 30 region.
    const auto turn=[](int step,int column,int spacing) {
        const float angle=.012f*float(step),c=std::cos(angle),s=std::sin(angle);
        auto grid=corridor(float(step),0.f,.012f);
        for(int y=0;y<90;++y)for(int x=0;x<160;++x) {
            const float u=(float(x)-79.5f)/80.f,v=(float(y)-44.5f)/80.f;
            const float dz=c-s*u;
            const float X=80.f*(c*u+s)/dz+80.f,Y=80.f*v/dz+45.f;
            const float left=40.f*float(column);
            if(X>=left && X<left+40 && Y>=0 && Y<30)
                grid[y*160+x]={0x060606u,.01f*dz/(int(X/float(spacing))%2?7.f:4.f)};
        }
        return grid;
    };
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    auto trial=std::make_unique<SignalHistory>();
    struct Case { int column,spacing,last; };
    for(auto [col,spacing,last]:{Case{1,2,8},Case{2,2,14},Case{2,3,14}}) {
        h->reset();
        for(int i=0;i<last;++i) {
            const auto mode=i==0?M::Admitted:h->mapped(1)?M::Map:M::Watch;
            h->append(corridor_frame(i+1,1,mode),turn(i,col,spacing));
        }
        CHECK(h->mapped(1));
        const auto old=turn(last-1,col,spacing),now=turn(last,col,spacing);
        for(int fault=0;fault<=4;++fault) {
            *trial=*h;
            auto grid=now;
            for(int y=0;y<30;++y)for(int x=40*(col-1);x<40*col;++x) {
                const int i=y*160+x;
                if(fault==1)grid[i].z=old[i].z;
                if(fault==2)grid[i].z=now[i+1].z;
                if(fault==3)grid[i].z=0;
                if(fault==4)grid[i].rgb=old[i].rgb;
            }
            trial->append(corridor_frame(last+1,1,M::Map),grid);
            const auto& m=trial->motion();
            CHECK_MSG(m.maintained==(fault==0),"column %d spacing %d fault %d",col,spacing,fault);
            if(!fault) {
                CHECK(m.cloud.angular && m.cloud.opening==(1u<<(col-1)));
                CHECK(m.cloud.bracketed==m.cloud.opening);
            } else CHECK(!trial->mapped(1));
        }
    }
}

TEST(continuity_cloud_refuses_stale_or_incompatible_depth) {
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    for(int i=1;i<6;i++)h->append(corridor_frame(i,1,M::Admitted),corridor(float(i)));
    CHECK(h->mapped(1));
    auto trial=std::make_unique<SignalHistory>();
    const auto previous=corridor(5);
    for(int fault=0;fault<30;++fault) {
        *trial=*h;
        auto f=corridor_frame(6,1,M::Map);
        auto grid=corridor(6);
        switch(fault) {
        case 0: break;
        case 1: f.stamp-=4;break;
        case 2: f.stamp=0;break;
        case 3: ++f.source.resource;break;
        case 4: ++f.source.token;break;
        case 5: ++f.source.writer;break;
        case 6: ++f.source.epoch;break;
        case 7: ++f.generation;break;
        case 8: ++f.picture;break;
        case 9: f.tick+=101;break;
        case 10: ++f.dw;break;
        case 11: f.source.flip=true;break;
        case 12: grid[0].z=std::numeric_limits<float>::quiet_NaN();break;
        case 13: for(auto& p:grid)p.rgb=0;break;
        case 14: for(auto& p:grid)p.z*=2;break;
        case 15: for(int i=0;i<14400;i++)grid[i].z=previous[i].z;break;
        case 16: for(int i=0;i<14400;i++)grid[i].rgb=previous[i].rgb;break;
        case 17: for(int i=0;i<14400;i++)if(i%160<80)grid[i].z=previous[i].z;break;
        case 18: for(int i=0;i<14400;i++)if(i%160<80)grid[i].z=grid[i+1].z;break;
        case 19: for(auto& p:grid)p.z=.002f;break;
        case 20: ++f.space;break;
        case 21: f.source.reversed=false;break;
        case 22: f.source.writer=0;break;
        case 23: for(int i=0;i<7200;i++)if(i%160<80)grid[i].z=0;break;
        case 24: for(int i=0;i<7200;i++)if(i%160>=80)grid[i].rgb=previous[i].rgb;break;
        case 25: for(int i=7200;i<14400;i++)if(i%160<80)grid[i].z=previous[i].z;break;
        case 26: for(int i=7200;i<14400;i++)if(i%160>=80)grid[i].rgb=0;break;
        case 27: for(int i=0;i<14400;i++)if(i%160<80)grid[i].z=previous[i].z*1.001f;break;
        case 28: for(int i=0;i<7200;i++)grid[i].z=grid[i+160].z;break;
        case 29: for(auto& p:grid)p.z=0;break;
        }
        trial->append(f,grid);
        CHECK_MSG(trial->motion().maintained==(fault==0),"cloud fault %d",fault);
        if(fault)CHECK(!trial->mapped(f.source.token));
    }
}

TEST(continuity_lifetime_orientation_and_receipts) {
    using M=FollowMode;
    auto h=std::make_unique<SignalHistory>();
    auto trial=std::make_unique<SignalHistory>();
    auto grid=[](int t,int fault=0) {
        Field image(t,fault);
        std::vector<SignalPixel> out(kSignalWidth*kSignalHeight);
        for(int y=0;y<kSignalHeight;++y)for(int x=0;x<kSignalWidth;++x){
            const auto p=(2*y+1)*W+2*x+1;
            out[y*kSignalWidth+x]={image.rgb[p]&0xffffff,image.z[p]};
        }
        return out;
    };
    SignalFrame f{{1,21,5,true,false},1,10,3,W,H,28,0,W,H,false,M::Admitted,1};
    for(int t=20;t<30;++t){
        h->append(f,grid(t));
        ++f.picture; f.tick+=20; ++f.stamp;
    }
    CHECK(h->continuous());
    f.follow=M::Continue;
    for(int fault=0;fault<=22;++fault) {
        *trial=*h;
        auto b=f;
        auto pixels=grid(30);
        switch(fault) {
        case 0: break;
        case 1: ++b.source.token; break;
        case 2: ++b.source.resource; break;
        case 3: ++b.source.epoch; break;
        case 4: ++b.generation; break;
        case 5: b.source.flip=true; break;
        case 6: b.source.reversed=false; break;
        case 7: --b.picture; break;
        case 8: ++b.picture; break;
        case 9: --b.stamp; break;
        case 10: b.stamp=1; break;
        case 11: b.tick+=100; break;
        case 12: b.tick-=21; break;
        case 13: ++b.space; break;
        case 14: ++b.dw; break;
        case 15: ++b.width; break;
        case 16: ++b.format; break;
        case 17: pixels=grid(29); ++b.source.token; break;
        case 18: for(auto& p:pixels)p.rgb|=0xff000000u; break;
        case 19: pixels.back().z=std::nanf(""); break;
        case 20: b.source.token=0; break;
        case 21: b.source.resource=0; break;
        case 22: b.stamp=0; break;
        }
        trial->append(b,pixels);
        CHECK_MSG(trial->motion().maintained==(fault<=1),"fault %d",fault);
        if (fault>1) CHECK(!trial->continuous());
        if (!fault) {
            b.follow=M::Search; ++b.picture; b.tick+=20;
            trial->append(b,grid(31));
            CHECK(trial->motion().result==FollowResult::Receipt);
        }
    }
    for (int skipped=0;skipped<=3;++skipped) for (int ms:{80,95}) {
        *trial=*h;
        auto b=f;
        b.follow=M::Reconnect;
        ++b.source.token;
        b.picture+=skipped;
        b.tick+=ms-20;
        trial->append(b,grid(30+skipped));
        const auto m=trial->motion();
        CHECK_MSG(m.maintained==(skipped>=1 && skipped<=2 && ms<95),
                  "held %d, %d ms, %s",skipped,ms,follow_name(m.result));
        CHECK(!m.adjacent);
    }
    // A wrong scale may have perfectly synchronized silhouettes. A rejected
    // change of source cannot requalify it by comparing only with itself.
    *trial=*h;
    ++f.source.token;
    for(int t=30;t<=45;++t) {
        trial->append(f,grid(t,6));
        CHECK(!trial->motion().maintained && !trial->ready());
        f.follow=M::Search;
        ++f.picture; ++f.stamp; f.tick+=20;
    }
}

TEST(continuity_policy_requires_a_single_known_writer) {
    using M=FollowMode;
    DepthSurvey::Track track{31,1,DepthSite::AcrossQueuesSaved,true,8};
    track.confirmed=100;
    track.validated=true;
    track.orientation=1;
    DepthFollow original;
    CHECK(original.plan(&track,true,true,false,1,100)==M::Admitted);
    track.validated=false;
    ++track.token;
    track.orientation=0;
    for (int fault=0;fault<=10;++fault) {
        auto policy=original;
        auto t=track;
        bool eligible=true;
        switch (fault) {
        case 0: break;
        case 1: ++t.resource; break;
        case 2: ++t.queue; break;
        case 3: t.orientation=-1; break;
        case 4: t.reversed=false; break;
        case 5: t.featureless=true; break;
        case 6: t.bad=1; break;
        case 7: eligible=false; break;
        case 8: t.site=DepthSite::Present; break;
        case 9: t.resource=0; break;
        case 10: t.token=0; break;
        }
        const auto m=policy.plan(&t,eligible,false,false,2,130,false,true,true);
        CHECK(conditional(m)==!fault);
        CHECK(!t.validated && !t.votes.good() && t.confirmed==100);
    }
    for(unsigned n=0;n<4;++n) {
        auto policy=original;
        for(unsigned i=0;i<n;++i) policy.held(i+2);
        const auto m=policy.plan(&track,true,false,false,2+n,180,false,true);
        CHECK((m==M::Reconnect)==(n==1 || n==2));
        CHECK(conditional(m)==(n<=2));
    }
}

namespace {
// Every third depth edge has a colour edge. The two other boundaries
// provide no visual motion evidence in either direction.
SignalGrid sparse_scene(int offset,bool flipped=false) {
    SignalGrid grid;
    for (int y=0;y<kSignalHeight;++y) for (int x=0;x<kSignalWidth;++x) {
        const int n=(x+offset)/10;
        const int i=y*kSignalWidth+x;
        grid[i].z=(n&1) ? .008f : .002f;
        const int row=flipped ? kSignalHeight-1-y : y;
        grid[row*kSignalWidth+x].rgb=((n/3)&1) ? 0x121212u : 0x050505u;
    }
    return grid;
}
}

TEST(continuity_fixed_reference_rejects_drift_replay_and_new_identity) {
    using M=FollowMode;
    auto h=std::make_unique<SignalHistory>();
    auto trial=std::make_unique<SignalHistory>();
    for (bool searching:{false,true}) {
        h->reset();
        SignalFrame f{{3,2,1,true,false},1,10,1,W,H,28,0,W,H,false,M::Admitted,1};
        const auto step=[&](){++f.picture; ++f.stamp; f.tick+=10;};
        for (int t=0;t<8;++t,step()) {
            if (searching && t) f.follow=h->ready()?M::Reacquire:M::Search;
            h->append(f,sparse_scene(t));
        }
        CHECK(searching?h->ready():h->continuous());
        f.follow=searching?M::Reacquire:M::Continue;
        const auto fixed=sparse_scene(7);
        auto pixels=fixed;
        float& point=pixels[45*160+80].z;
        point=std::nextafter(point,1.f);
        for (int t=0;t<12;++t,step()) {
            h->append(f,t%2 ? fixed : pixels);
            CHECK(h->motion().maintained && h->motion().result==FollowResult::Still);
        }
        h->append(f,pixels);
        CHECK(h->motion().maintained);
        step();
        for (int fault=0;fault<9;++fault) {
            *trial=*h;
            auto next=f;
            auto grid=pixels;
            switch(fault) {
            case 0: grid[45*160+80].z=std::nextafter(point,1.f); break;
            case 1: --next.stamp; break;
            case 2: ++next.source.token; break;
            case 3: ++next.source.resource; break;
            case 4: ++next.picture; break;
            case 5: for (auto& p:grid) p.rgb=0; break;
            case 6: for (auto& p:grid) p.z*=2; break;
            case 7: grid.back().z=std::nanf(""); break;
            case 8: grid.front().rgb|=0xff000000u; break;
            }
            trial->append(next,grid);
            CHECK_MSG(!trial->motion().maintained,"search %d, fault %d",searching,fault);
        }
    }
}

TEST(continuity_small_reveal_on_verified_geometry_and_partial_freezes) {
    using M=FollowMode;
    auto h=std::make_unique<SignalHistory>();
    auto trial=std::make_unique<SignalHistory>();
    for (bool searching:{false,true}) for (bool flip:{false,true}) {
        h->reset();
        SignalFrame f{{3,2,1,true,flip},1,10,1,W,H,28,0,W,H,false,M::Admitted,1};
        const auto step=[&](){++f.picture; ++f.stamp; f.tick+=10;};
        for (int t=0;t<8;++t,step()) {
            if (searching && t) f.follow=h->ready()?M::Reacquire:M::Search;
            h->append(f,sparse_scene(t,flip));
        }
        f.follow=searching?M::Reacquire:M::Continue;
        auto surface=sparse_scene(7,flip);
        // Settle before opening, so even the two-step estimator starts
        // from the stationary wall.
        h->append(f,surface);
        CHECK(h->motion().maintained);
        step();
        const auto open=[&](SignalGrid& grid,int x,int y,bool colour,bool depth){
            for (int row=y;row<y+6;++row) {
                if (colour) grid[(flip?89-row:row)*160+x].rgb=0x202020u;
                if (depth) grid[row*160+x].z=.001f;
            }
        };
        for (int x=45;x<=50;++x,step()) {
            for (int fault=1;fault<=8;++fault) {
                *trial=*h;
                auto next=surface;
                open(next,x,10,fault!=1,fault!=2);
                // A second, faulty strip in the same tile must not borrow
                // the evidence of the correct opening just above it.
                if (fault==3 || fault==4) open(next,x,21,fault==3,fault==4);
                if (fault==5) for(auto& p:next)p.rgb=0;
                if (fault==6) for(auto& p:next)p.z*=2;
                if (fault==7 || fault==8) open(next,x+20,10,fault==7,fault==8);
                trial->append(f,next);
                CHECK_MSG(!trial->motion().maintained,"search %d flip %d column %d fault %d",searching,flip,x,fault);
            }
            open(surface,x,10,true,true);
            h->append(f,surface);
            CHECK_MSG(h->motion().maintained && h->motion().result==FollowResult::Preserved,
                      "search %d flip %d column %d reason %s",searching,flip,x,follow_name(h->motion().result));
        }
        h->append(f,surface);
        CHECK(h->motion().maintained && h->motion().result==FollowResult::Still);
    }
}

TEST(continuity_wall_interior_must_agree_when_contours_are_concentrated) {
    using M=FollowMode;
    auto h=std::make_unique<SignalHistory>();
    auto trial=std::make_unique<SignalHistory>();
    SignalFrame f{{3,2,1,true,false},1,10,1,W,H,28,0,W,H,false,M::Admitted,1};
    const auto step=[&](){++f.picture; ++f.stamp; f.tick+=10;};
    SignalGrid wall{};
    for (int i=0;i<160*90;++i) {
        const int x=i%160;
        const bool panel=(x>=13 && x<22) || x>=32;
        wall[i]={panel?0x181818u:0x060606u,panel?.008f:.002f};
    }
    h->append(f,wall);
    step();
    h->append(f,wall);
    CHECK(h->continuous());
    step();
    f.follow=M::Continue;
    auto opened=wall;
    for (int y=44;y<50;++y) for(int x=65;x<70;++x) opened[y*160+x]={0x030303u,.002f};
    for (int fault=0;fault<=6;++fault) {
        *trial=*h;
        auto next=f;
        auto pixels=opened;
        switch(fault) {
        case 0: break;
        case 1: pixels[120].z*=1.005f; break; // drift on the rest of the wall
        case 2: pixels[120].rgb=0x202020u; break;
        case 3: for (int i=0;i<160*90;i++) pixels[i].z=wall[i].z; break;
        case 4: for (int i=0;i<160*90;i++) pixels[i].rgb=wall[i].rgb; break;
        case 5: --next.stamp; break;
        case 6: ++next.source.token; break;
        }
        trial->append(next,pixels);
        CHECK_MSG(trial->motion().maintained==!fault,"wall fault %d",fault);
    }
    h->append(f,opened);
    CHECK(h->motion().result==FollowResult::Preserved);
    step();
    h->append(f,wall);
    CHECK(h->motion().maintained && h->motion().result==FollowResult::Preserved);
}

TEST(continuity_two_admitted_writes_can_settle_without_a_pan) {
    auto h=std::make_unique<SignalHistory>();
    SignalFrame f{{3,2,1,true,false},1,10,1,W,H,28,0,W,H,false,FollowMode::Admitted,1};
    const auto pixels=sparse_scene(7);
    h->append(f,pixels);
    CHECK(!h->continuous());
    ++f.picture; ++f.stamp; f.tick+=10;
    h->append(f,pixels);
    CHECK(h->continuous() && !h->motion().maintained);
    ++f.picture; ++f.stamp; f.tick+=10;
    f.follow=FollowMode::Continue;
    h->append(f,pixels);
    CHECK(h->continuous() && h->motion().maintained);
    // A denied trial cannot seed the next static reference.
    ++f.picture; ++f.stamp; f.tick+=10;
    ++f.source.token;
    h->append(f,pixels);
    CHECK(!h->continuous() && !h->motion().maintained);
    f.follow=FollowMode::Admitted;
    ++f.picture; ++f.stamp; f.tick+=10;
    h->append(f,pixels);
    CHECK(!h->continuous());
    ++f.picture; ++f.stamp; f.tick+=10;
    h->append(f,pixels);
    CHECK(h->continuous());
}

TEST(continuity_sparse_edges_need_persistent_distributed_motion) {
    using M=FollowMode;
    for (bool flip:{false,true}) {
        auto h=std::make_unique<SignalHistory>();
        SignalFrame f{{3,2,1,true,flip},1,10,1,W,H,28,0,W,H,false,M::Admitted,1};
        for (int t=0;t<24;++t,++f.picture,++f.stamp,f.tick+=10) {
            if (t==8 || t==12) { ++f.source.token; f.follow=M::Continue; }
            h->append(f,sparse_scene(t,flip));
            const auto& m=h->motion();
            if (t) CHECK(m.supported*2<m.candidates);
            CHECK(h->continuous()==(t>=3));
            CHECK(m.maintained==(t>=8));
        }
        // Identical pixels on a new token cannot prove the transfer.
        ++f.source.token;
        h->append(f,sparse_scene(23,flip));
        CHECK(!h->continuous() && !h->motion().maintained);
    }
}

TEST(continuity_silent_contours_never_hide_partial_lag) {
    using M=FollowMode;
    auto h=std::make_unique<SignalHistory>();
    auto test=std::make_unique<SignalHistory>();
    for (bool searching:{false,true}) {
        h->reset();
        SignalFrame f{{3,2,1,true,false},1,10,1,W,H,28,0,W,H,false,M::Admitted,1};
        for (int t=0;t<8;++t,++f.picture,++f.stamp,f.tick+=10) {
            if (searching && t) f.follow=h->ready()?M::Reacquire:M::Search;
            h->append(f,sparse_scene(t));
        }
        CHECK(searching?h->ready():h->continuous());
        f.follow=searching?M::Reacquire:M::Continue;
        if (!searching) ++f.source.token;
        const auto old=sparse_scene(7);
        for (int fault=0;fault<=9;++fault) {
            *test=*h;
            auto current=sparse_scene(8);
            for (int y=0;y<kSignalHeight;++y) for (int x=0;x<kSignalWidth;++x) {
                const int i=y*kSignalWidth+x;
                if ((fault==1 && x<80) || (fault==2 && x>=80) ||
                    (fault==3 && y<45) || (fault==4 && y>=45) || fault==5)
                    current[i].z=old[i].z;
                if (fault==6) current[i].rgb=old[i].rgb;
                if (fault==7) current[i].rgb=0;
                if (fault==8) current[i].rgb|=0xff000000u;
            }
            if (fault==9) current.back().z=std::nanf("");
            test->append(f,current);
            CHECK_MSG(test->motion().maintained==!fault,"search %d fault %d",searching,fault);
        }
    }
}

TEST(continuity_repeated_route_retirement_does_not_extend_a_gap) {
    using M=FollowMode;
    DepthSurvey::Track track{31,1,DepthSite::AcrossQueuesSaved,true,8};
    track.validated=true;
    track.orientation=1;
    track.confirmed=100;
    DepthFollow policy;
    CHECK(policy.plan(&track,true,true,false,11340,100)==M::Admitted);
    policy.held(11341);
    policy.held(11342);
    track.validated=false;
    track.orientation=0;
    ++track.token;
    CHECK(policy.plan(&track,true,false,true,11343,125,false,true)==M::Reconnect);
    CHECK(policy.plan(&track,true,false,true,11344,133,false,true)==M::Continue);
    ++track.token;
    // The following long absence cannot use either short hold as credit.
    for (uint64_t i=11345;i<11379;++i) policy.held(i);
    CHECK(!conditional(policy.plan(&track,true,false,true,11379,412,false,true)));
    track.orientation=1; track.confirmed=1000; track.validated=true;
    CHECK(policy.plan(&track,true,true,false,11562,1000)==M::Admitted);
    ++track.token;
    track.validated=false;
    for (uint64_t i=11563;i<11584;++i) policy.held(i);
    CHECK(!conditional(policy.plan(&track,true,false,true,11584,1203,false,true)));
    CHECK(policy.plan(&track,false,false,false,11585,1213,false,true)==M::Off);
}

// Real split writer and present queues. A lost copy invalidates the run,
// not the lifetime identity of the still existing D3D12 texture.
enum class CloudCase { Rebuild, LocalVeto, Relative, Shifted, Subpixel, Isolate };
// Direct returns give each generator a single caller-owned grid. A nested
// conditional can materialize all five grids on the 1 MiB test thread stack.
static SignalGrid cloud_scene(CloudCase scenario,int i) {
    if(scenario==CloudCase::Subpixel && i>=4)return corridor(.12f*float(i-5));
    if(scenario==CloudCase::Isolate && i>=4)return corridor(.45f*float(i-5),.068f,.009f);
    if(scenario==CloudCase::Relative || scenario==CloudCase::Shifted)return dark_slats(i);
    if(scenario==CloudCase::LocalVeto && i>=4)return corridor(float(i-4),.068f,-.006f);
    return corridor(float(i));
}
static Field cloud_field(CloudCase scenario,int i) {
    const bool shifted=scenario==CloudCase::Shifted;
    const auto grid=cloud_scene(scenario,i);
    const bool freeze=scenario==CloudCase::Rebuild && i==12;
    auto previous=freeze?std::make_unique<SignalGrid>(corridor(float(i-1))):nullptr;
    Field a(0,0);
    for(int y=0;y<H;++y)for(int x=0;x<W;++x) {
        const int s=y/2*160+x/2;
        a.rgb[y*W+x]=0xff000000u|grid[s].rgb;
        const bool displace=shifted && i==2 && x>=80 && x<160 && y>=60 && y<120;
        a.z[y*W+x]=(previous && x<W/2)?(*previous)[s].z:grid[s+int(displace)].z;
    }
    return a;
}

static void cloud_chain(CloudCase scenario,bool regional=false,bool memory=false) {
    const bool local_veto=scenario==CloudCase::LocalVeto;
    const bool slats=scenario==CloudCase::Relative || scenario==CloudCase::Shifted;
    const bool shifted=scenario==CloudCase::Shifted;
    using M=CloudMode;
    using Pic=BridgeProducer12::Picture;
    RouteTrace tracker;
    RouteLog routes;
    Pair12 b(L"cloud_rebuild");
    const auto generation=b.consumer.engine_generation();
    if(regional) {
        b.consumer.regional_depth(true);
        CHECK(tracker.create(b.consumer.producer_id()) && routes.attach(b.consumer.producer_id()));
        b.producer.observe_receipts(tracker);
    }
    Output output(b.engine);
    // As in the engine, compile before the first receipt starts the 100 ms clock.
    if(regional) {
        output.renderer.prepare_bubbles();
        output.reference.prepare_bubbles();
    }
    CHECK(b.producer.start_signals());
    auto reader=memory?std::make_unique<SurfaceReader>():nullptr;
    if(reader)CHECK(reader->attach(b.consumer.producer_id(),generation));
    unsigned packets=0,tracked=0,supported=0,eligible=0;
    ComPtr<ID3D12CommandQueue> render;
    const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"cloud writer");
    StampWriter12 stamps;
    ComPtr<ID3D12Resource> marker,depth;
    DepthFollow policy;
    DepthSurvey::Track track{};
    track.resource=2;track.token=3;track.site=DepthSite::AcrossQueuesSaved;
    track.reversed=true;track.queue=uintptr_t(render.Get());
    track.confirmed=10;track.orientation=1;track.validated=true;
    int kept=0,flat=0;
    const bool subpixel=scenario==CloudCase::Subpixel,isolate=scenario==CloudCase::Isolate;
    const int frames=slats?2:local_veto?12:subpixel?11:17;
    unsigned acquired=0,isolations=0;
    for(int i=1;i<=frames;++i) {
        const double now=10.*i;
        if(i==3) {
            CHECK(policy.plan(nullptr,false,false,false,i,now)==M::Off);
            BridgeFrame absent;
            CHECK(!b.consumer.acquire(b.engine.ctx.Get(),absent,0));
            track.token=4;track.orientation=0;track.validated=false;
            track.rejected=true;track.checking=false;track.bad=3;
            track.confirmed=-1;track.last=now;
            continue;
        }
        // The second original loses the primary vote without prior motion.
        if(i==2) {
            track.validated=false;track.checking=true;track.bad=1;
            track.upright=.05f;track.flipped=.004f;track.edges=600;
            policy.checked(track,now,true);
        }
        const bool probe=i==4 || i==7;
        auto mode=policy.plan(&track,true,i==1,probe,i,now,b.producer.ready_to_recover(),
                              b.producer.continuous(),false,nullptr,b.producer.mapped(track.token));
        const bool deliver=i==1 || conditional(mode);
        const bool watch=mode==M::Watch || (mode==M::Search && !probe);
        Field a=cloud_field(scenario,i);
        auto color=b.game.texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                  a.rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
        auto upload=b.game.texture(W,H,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,a.z.data(),4,
                                   depth?D3D12_RESOURCE_STATE_COPY_SOURCE:copyState);
        b.game.begin();
        if(depth)b.game.list->CopyResource(depth.Get(),upload.Get());else depth=upload;
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run();b.game.finish();
        const Pic z{depth.Get(),copyState};
        const auto token=track.token;
        if(regional)tracker.frame(generation,i);
        const DepthProbe12 pending{token,depth.Get(),copyState,true};
        const SignalOrigin origin{3,2,token,true,false,(i==1 || policy.observable(track,now))?track.queue:0};
        auto sent=b.producer.publish(b.game.queue.Get(),{color.Get(),D3D12_RESOURCE_STATE_PRESENT},
            deliver?z:Pic{},{uint64_t(i),i*10,true},Extra::None,{},0,probe?pending:DepthProbe12{},
            render.Get(),{marker.Get(),stamp},false,origin,token,mode,watch?z:Pic{});
        CHECK_MSG(sent==Publish::Done,"cloud %d %s",i,b.producer.last_error().c_str());
        if(sent!=Publish::Done)return;
        b.producer.finish();
        auto result=b.producer.poll_probe();
        CHECK(bool(result)==probe);
        if(result) {
            const auto& g=result->geometry;
            CHECK(result->signals && result->signals->token==token);
            track.last=now;
            track.observe(g,now,false,result->signals?&*result->signals:nullptr);
            const bool usable=result->signals && g.edges>=100 && g.coverage<.5f &&
                !g.inverted_regions.mask && g.upright>g.flipped;
            CHECK_MSG(usable,"probe %d edges %d score %f",i,g.edges,g.upright);
            policy.checked(track,now,usable);
            CHECK(!track.validated && !track.votes.good());
        }
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait));
        CHECK(frame.info.frame_id==uint64_t(i));
        const bool live=!frame.info.flat;
        if(regional) {
            unsigned outputs=0;
            CHECK(!routes.drain(generation,[&](const RouteEvent& e) {
                if(std::strcmp(e.action,"spatial-proof")==0) {
                    const std::string proof(e.detail);
                    if(proof.ends_with("reacquired"))++acquired;
                    if(proof.ends_with("partial"))++isolations;
                }
                if(std::strcmp(e.action,"pair-output")!=0)return;
                ++outputs;
                CHECK(e.token==token && e.proof_picture==uint64_t(i) && e.proof_stamp==stamp);
                const std::string disposition=frame.info.excluded_region?"regional":live?"full":"flat";
                CHECK_MSG(std::string(e.detail).starts_with(disposition+" copy 1 gpu 1 "),
                          "frame %d expected %s got %s",i,disposition.c_str(),e.detail);
                if(frame.info.excluded_region)CHECK(std::string(e.detail).ends_with("region 10"));
            }));
            CHECK_MSG(outputs==1,"frame %d output count %u",i,outputs);
        }
        if(live)++kept;else ++flat;
        if(std::getenv("SJ3D_TRACE_CHAIN"))
            std::printf("cloud %d mode %d ready %d live %d\n",i,int(mode),b.producer.mapped(token),live);
        if(i<=2)CHECK(live==!(shifted && i==2));
        if(i>=4 && i<=8)CHECK(!live);
        if(subpixel || isolate) {
            if(i>=9)CHECK_MSG(live && mode==M::Map,"spatial %d frame %d mode %d",int(scenario),i,int(mode));
            CHECK(frame.info.excluded_region==(isolate && i>=15?16u:0u));
        } else if(local_veto) {
            if(i==9 || i==12)CHECK(mode==M::Map && live);
            if(i==10) {
                CHECK_MSG(mode==M::Map && live==regional && b.producer.mapped(token)==regional,
                          "regional=%d live=%d mask=%x",regional,live,frame.info.excluded_region);
                CHECK(frame.info.excluded_region==(regional?16u:0u));
            } else if(i==11) {
                CHECK(mode==(regional?M::Map:M::Watch) && live==regional && b.producer.mapped(token));
                CHECK(frame.info.excluded_region==(regional?16u:0u));
            } else CHECK(!frame.info.excluded_region);
        } else {
            if(i>=9 && i<=11)CHECK(mode==M::Map && live);
            if(i==12)CHECK(mode==M::Map && !live);
            if(i>=13 && i<=16)CHECK(!live);
            if(i==17)CHECK(mode==M::Map && live);
        }
        if(live) {
            const auto data=bytes_of(b.engine,frame.depth.Get());
            CHECK(data.size()==a.z.size()*4 && !std::memcmp(data.data(),a.z.data(),data.size()));
        }
        const auto* hints=reader?reader->find(frame.info.frame_id):nullptr;
        if(reader) {
            // A new route's first observation has no vetted writer yet.
            eligible+=unsigned(origin.writer!=0);
            CHECK_MSG(bool(hints)==bool(origin.writer),"original %d mode %d writer %llu hints %d",
                      i,int(mode),uint64_t(origin.writer),int(bool(hints)));
        }
        if(hints) {
            ++packets;
            CHECK(hints->tag.picture==frame.info.frame_id && hints->tag.generation==generation &&
                  hints->tag.stamp==stamp && hints->tag.token==token);
            if(i==4)CHECK(!hints->tag.tracked && !hints->tag.usable);
            tracked+=hints->tag.tracked;
            if(live)supported+=hints->tag.usable;
        }
        output.verify(frame,a,i==2 || i==9 || i==12 || (local_veto && i>=10) || (isolate && i>=15),slats,10,regional,regional,hints);
    }
    if(reader) {
        std::printf("    surface packets %u tracked %u usable on live %u\n",packets,tracked,supported);
        CHECK(packets==eligible && eligible>=unsigned(frames-(slats?0:2)));
        if(!slats)CHECK(tracked>0 && supported>0);
    }
    if(slats)CHECK(kept==2-int(shifted) && flat==int(shifted));
    else if(subpixel || isolate) {
        // Original 3 has no source. Only originals 4 through 8
        // are actually presented flat, including the private probes.
        CHECK(kept==frames-6 && flat==5);
        CHECK_MSG(subpixel?acquired==3:isolations==3,"acquired %u partial %u",acquired,isolations);
    }
    else CHECK(kept==(local_veto?4+2*int(regional):6) && flat==(local_veto?7-2*int(regional):10));
    CHECK(!track.validated && !track.votes.good());
}

TEST(spatial_replacement_subpixel_rebuild_and_rejection) {
    using M=CloudMode;
    const auto scene=[](int j){return corridor(.12f*float(j));};
    const auto frame=[](int j,M m){
        auto f=corridor_frame(j+2,4,m);f.regional=f.spatial=true;return f;
    };
    auto h=std::make_unique<SignalHistory>();
    h->append(corridor_frame(1,3,M::Admitted),scene(-1));
    for(int j=0;j<=3;++j) {
        auto sample=frame(j,j==2?M::Off:M::Watch);
        sample.sampled=j==2;
        h->append(sample,scene(j));
        CHECK(!h->motion().maintained && !h->motion().cloud.excluded);
        CHECK(h->mapped(4)==(j==3) && !h->mapped(3));
        if(j)CHECK(h->motion().cloud.witnesses3d && !h->motion().cloud.witnesses);
    }
    const auto old=scene(3);
    for(int fault=0;fault<23;++fault) {
        auto t=std::make_unique<SignalHistory>(*h);
        auto f=frame(4,M::Map);
        auto g=scene(4);
        switch(fault) {
        case 0: break;
        case 1: ++f.source.writer;break;
        case 2: ++f.generation;break;
        case 3: ++f.source.epoch;break;
        case 4: ++f.source.token;break;
        case 5: ++f.source.resource;break;
        case 6: ++f.picture;break;
        case 7: f.stamp-=4;break;
        case 8: f.tick+=101;break;
        case 9: f.source.reversed=false;break;
        case 10: f.source.flip=true;break;
        case 11: f.spatial=false;break;
        case 12: f.regional=false;break;
        case 13: f.follow=M::Watch;break;
        case 14: f.follow=M::Search;break;
        case 15: g=old;break;
        case 16: for(int i=0;i<14400;++i)g[i].z=old[i].z;break;
        case 17: for(int i=0;i<7200;++i)g[i].z=old[i].z;break;
        case 18: for(int i=0;i<14399;++i)g[i].z=g[i+1].z;break;
        case 19: for(auto& p:g)p.rgb=0;break;
        case 20: g[0].z=std::numeric_limits<float>::quiet_NaN();break;
        case 21: for(int y=30;y<60;y++)for(int x=40;x<80;x++)g[y*160+x].z=old[y*160+x].z;break;
        case 22: f.source.writer=0;break;
        }
        t->append(f,g);
        CHECK_MSG(bool(t->motion().cloud.rebuilt)==!fault && t->motion().maintained==!fault &&
                  !t->motion().cloud.excluded,"reacquisition fault %d",fault);
        if(!fault) {
            CHECK(t->mapped(4));
            t->append(frame(5,M::Map),g);
            CHECK(!t->motion().maintained && !t->mapped(4));
        }
    }
    // With no admitted physical identity, or a different resource, even
    // perfect motion and perfect stamps cannot start the reconstruction.
    for(int variant=0;variant<5;++variant) {
        h->reset();
        if(variant)h->append(corridor_frame(1,3,M::Admitted),scene(-1));
        for(int j=0;j<9;++j) {
            auto f=frame(j,M::Watch);
            if(variant==1)++f.source.resource;
            if(variant==2)++f.source.writer;
            if(variant==3)f.spatial=false;
            if(variant==4)f.source.token+=j/3;
            h->append(f,scene(j));
            CHECK(!h->mapped(f.source.token) && !h->motion().maintained);
        }
    }
}

TEST(spatial_isolation_reproves_each_copy_and_revokes_bad_evidence) {
    using M=CloudMode;
    const auto scene=[](int i){return corridor(.45f*float(i),.068f,.009f);};
    auto h=std::make_unique<SignalHistory>();
    h->append(corridor_frame(1,3,M::Admitted),scene(-1));
    for(int i=0;i<13;++i) {
        const auto mode=h->mapped(4)?M::Map:M::Watch;
        auto f=corridor_frame(i+2,4,mode);f.regional=f.spatial=true;
        const auto grid=scene(i);
        if(i>=10) {
            CHECK(mode==M::Map);
            const auto prior=scene(i-1);
            for(unsigned fault=0;fault<13;++fault) {
                auto t=std::make_unique<SignalHistory>(*h);
                auto q=f;auto g=grid;
                switch(fault) {
                case 0: ++q.source.token;break;
                case 1: q.stamp=0;break;
                case 2: ++q.source.writer;break;
                case 3: ++q.generation;break;
                case 4: ++q.source.resource;break;
                case 5: q.follow=M::Watch;break;
                case 6: q.spatial=false;break;
                case 7: ++q.picture;break;
                case 8: for(int j=0;j<14400;++j)g[j].z=prior[j].z;break;
                case 9: for(int j=0;j<7200;++j)g[j].z=prior[j].z;break;
                case 10: g.back().z=-1;break;
                case 11: for(int j=0;j<14399;++j)g[j].z=g[j+1].z;break;
                case 12: for(auto& p:g)p.rgb=0;break;
                }
                t->append(q,g);
                CHECK_MSG(!t->motion().cloud.excluded && !t->motion().maintained,
                          "isolation step %d fault %u",i,fault);
            }
        }
        h->append(f,grid);
        if(i>=10) {
            const auto& c=h->motion().cloud;
            CHECK(c.isolated==16 && c.excluded==16 && c.persistent==0xfef);
            CHECK(!h->motion().maintained && h->mapped(4));
        }
    }
    auto next=corridor_frame(15,4,M::Map);
    next.regional=next.spatial=true;
    h->append(next,scene(13));
    CHECK(h->motion().maintained && !h->motion().cloud.excluded && h->motion().cloud.persistent==0xfff);
}

TEST(spatial_chain_subpixel_replacement_to_packed_eyes) {cloud_chain(CloudCase::Subpixel,true,true);}
TEST(spatial_chain_isolated_sector_to_packed_eyes) {cloud_chain(CloudCase::Isolate,true,true);}

// Same physical lifetime; the first receipt may precede the writer check.
namespace {
struct Relay {
    SignalHistory history;
    SurfaceMemory memory;
    SurfaceHints hints;
    static SignalFrame frame(int i,CloudMode mode) {
        auto f=corridor_frame(i,i<=6?3:4,mode);f.spatial=f.regional=true;return f;
    }
    static SignalGrid grid(int i) {return corridor(.12f*float(i-9));}
    void push(const SignalFrame& f,const SignalGrid& g){
        history.append(f,g,nullptr,&memory,&hints);
    }
    void warm() {
        for(int i=1;i<=6;++i)push(frame(i,CloudMode::Admitted),grid(i));
        CHECK(hints.tag.usable>0);
    }
    void probe() {
        auto f=frame(8,CloudMode::Off);f.sampled=true;f.source.writer=0;
        push(f,grid(8));
        CHECK(!hints.tag.picture && !history.mapped(4));
    }
};
}

TEST(landmark_private_crossing_needs_two_fresh_pairs_and_live_eyes) {
    using M=CloudMode;
    auto r=std::make_unique<Relay>();r->warm();r->probe();
    for(int i=9;i<=13;++i) {
        const auto mode=r->history.mapped(4)?M::Map:M::Watch;
        r->push(Relay::frame(i,mode),Relay::grid(i));
        const auto& p=r->history.motion();
        const auto& t=r->hints.tag;
        CHECK(t.picture==i && t.token==4 && !t.hidden);
        CHECK_MSG(bool(p.maintained)==(i>=11),"original %d mode %d evidence %x linked %x",
                  i,int(mode),p.cloud.carried,p.cloud.handover);
        CHECK(bool(p.cloud.crossing)==(i==9));
        CHECK(bool(p.cloud.handover)==(i==11 || i==12));
        CHECK(bool(t.usable)==(i>=11));
        CHECK(!p.cloud.excluded && !r->history.mapped(3));
        if(i==9)CHECK(!r->history.mapped(4) && p.cloud.carried && !t.sync);
        if(i==10)CHECK(r->history.mapped(4) && p.cloud.carried);
        if(i==13)CHECK(p.cloud.rebuilt && !p.cloud.handover);
    }
    // Two pairs on one clock tick still have zero physical age. A later
    // sample may complete the hand-off only inside the adjacency window.
    for(unsigned delay:{0u,1u,101u}) {
        r=std::make_unique<Relay>();r->warm();r->probe();
        const auto start=Relay::frame(9,M::Watch).tick;
        for(int i=9;i<=12;++i) {
            auto f=Relay::frame(i,r->history.mapped(4)?M::Map:M::Watch);
            f.tick=start+(i>=11?delay:0)+(i==12?10:0);
            r->push(f,Relay::grid(i));
            const bool linked=delay<=100 && (i==12 || (i==11 && delay>0));
            const auto& p=r->history.motion();
            CHECK(p.maintained==linked && bool(p.cloud.handover)==linked);
            CHECK(bool(r->hints.tag.usable)==linked);
        }
    }
}

TEST(landmark_rejects_replayed_foreign_frozen_and_unsynchronised_pairs) {
    using M=CloudMode;
    auto base=std::make_unique<Relay>();base->warm();
    auto r=std::make_unique<Relay>();
    for(int phase:{9,11}) {
        if(phase==11) {
            base->probe();
            for(int j:{9,10})base->push(Relay::frame(j,M::Watch),Relay::grid(j));
            CHECK(base->history.mapped(4));
        }
        for(int fault=0;fault<24;++fault) {
            *r=*base;
            auto f=Relay::frame(phase,phase==11?M::Map:M::Watch);
            auto g=Relay::grid(phase);
            const auto prior=Relay::grid(phase==9?6:10);
            switch(fault) {
            case 0: ++f.source.writer;break;
            case 1: ++f.generation;break;
            case 2: ++f.source.epoch;break;
            case 3: ++f.source.resource;break;
            case 4: f.source.token=2;break;
            case 5: f.stamp=0;break;
            case 6: f.stamp=phase==9?24:40;break;
            case 7: f.picture+=13;break;
            case 8: f.tick+=101;break;
            case 9: f.source.reversed=false;break;
            case 10:f.source.flip=true;break;
            case 11:f.regional=false;break;
            case 12:f.spatial=false;break;
            case 13:f.source.writer=0;break;
            case 14:++f.dw;break;
            case 15:++f.space;break;
            case 16:g[0].z=std::numeric_limits<float>::quiet_NaN();break;
            case 17:g=prior;break;
            case 18:for(unsigned j=0;j<14400;++j)g[j].z=prior[j].z;break;
            case 19:for(unsigned j=0;j<7200;++j)g[j].z=prior[j].z;break;
            case 20:for(unsigned j=0;j<14399;++j)g[j].z=g[j+1].z;break;
            case 21:for(auto& x:g)x.rgb=0;break;
            case 22:for(unsigned j=0;j<14400;++j)g[j].rgb=prior[j].rgb;break;
            case 23:for(int y=30;y<60;++y)for(int x=40;x<80;++x)g[160*y+x].z=prior[160*y+x].z;break;
            }
            r->push(f,g);
            const auto& p=r->history.motion();
            CHECK_MSG(!p.maintained && !p.cloud.handover && !p.cloud.excluded && !r->hints.tag.usable,
                      "phase %d fault %d handover %x",phase,fault,p.cloud.handover);
            if(phase==9 && fault<=16) {
                for(int j=10;j<=11;++j) {
                    r->push(Relay::frame(j,j==11?M::Map:M::Watch),Relay::grid(j));
                    CHECK_MSG(!r->history.motion().cloud.handover,"delayed fault %d",fault);
                }
            }
        }
    }
    *r=*base;
    r->push(Relay::frame(11,M::Watch),Relay::grid(11));
    CHECK(!r->history.motion().maintained && !r->hints.tag.usable);
    *r=*base;
    r->push(Relay::frame(11,M::Map),Relay::grid(11));
    r->push(Relay::frame(12,M::Map),Relay::grid(11));
    CHECK(!r->history.motion().maintained && !r->history.mapped(4) && !r->hints.tag.usable);
}

TEST(landmark_chain_rebinds_only_current_stamped_depth_to_both_eyes) {
    using M=CloudMode;using Pic=BridgeProducer12::Picture;
    Pair12 b(L"landmark_rebind");
    const auto gen=b.consumer.engine_generation();
    b.consumer.regional_depth(true);
    RouteTrace tracker;RouteLog routes;
    CHECK(tracker.create(b.consumer.producer_id()) && routes.attach(b.consumer.producer_id()));
    b.producer.observe_receipts(tracker);
    Output output(b.engine);output.renderer.prepare_bubbles();output.reference.prepare_bubbles();
    CHECK(b.producer.start_signals());
    auto reader=std::make_unique<SurfaceReader>();CHECK(reader->attach(b.consumer.producer_id(),gen));
    ComPtr<ID3D12CommandQueue> render;const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"landmark writer");
    StampWriter12 stamps;ComPtr<ID3D12Resource> marker,depth;
    DepthFollow policy;
    DepthSurvey::Track track{};
    track.resource=2;track.token=3;track.site=DepthSite::AcrossQueuesSaved;
    track.reversed=true;track.queue=uintptr_t(render.Get());
    track.confirmed=10;track.orientation=1;track.validated=true;
    unsigned linked=0;
    ULONGLONG crossing_tick=0;
    for(int i=1;i<=13;++i) {
        const auto now=10.*i;
        if(i==7) {
            CHECK(policy.plan(nullptr,false,false,false,i,now)==M::Off);
            track.token=4;track.orientation=0;track.validated=false;
            track.rejected=true;track.bad=3;track.confirmed=-1;track.last=now;
            continue;
        }
        const bool probe=i==8;
        const auto token=track.token;
        const auto mode=policy.plan(&track,true,i<=6,probe,i,now,false,false,false,nullptr,b.producer.mapped(token));
        const bool watch=mode==M::Watch;
        const bool deliver=i<=6 || conditional(mode);
        Field a(0,0);
        const auto grid=Relay::grid(i);
        for(int y=0;y<H;++y)for(int x=0;x<W;++x){
            const auto& s=grid[y/2*160+x/2];
            a.rgb[y*W+x]=0xff000000u|s.rgb;a.z[y*W+x]=s.z;
        }
        auto color=b.game.texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                  a.rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
        auto upload=b.game.texture(W,H,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,a.z.data(),4,
                                   depth?D3D12_RESOURCE_STATE_COPY_SOURCE:copyState);
        b.game.begin();
        if(depth)b.game.list->CopyResource(depth.Get(),upload.Get());else depth=upload;
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run();b.game.finish();
        const Pic z{depth.Get(),copyState};
        tracker.frame(gen,i);
        const DepthProbe12 pending{token,depth.Get(),copyState,true};
        const SignalOrigin origin{3,2,token,true,false,(i<=6 || policy.observable(track,now))?track.queue:0};
        // The successful hand-off needs positive landmark age. A fast
        // software run may submit 9, 10 and 11 in the same Windows tick.
        if(i==11)while(GetTickCount64()==crossing_tick)Sleep(1);
        auto sent=b.producer.publish(b.game.queue.Get(),{color.Get(),D3D12_RESOURCE_STATE_PRESENT},
            deliver?z:Pic{},{uint64_t(i),i*10,true},Extra::None,{},0,probe?pending:DepthProbe12{},
            render.Get(),{marker.Get(),stamp},false,origin,token,mode,watch?z:Pic{});
        CHECK_MSG(sent==Publish::Done,"landmark %d %s",i,b.producer.last_error().c_str());
        if(sent!=Publish::Done)return;
        if(i==9)crossing_tick=GetTickCount64();
        b.producer.finish();
        auto result=b.producer.poll_probe();
        CHECK(bool(result)==probe);
        if(result) {
            const auto& g=result->geometry;
            CHECK(result->signals && result->signals->token==token);
            track.last=now;track.observe(g,now,false,result->signals?&*result->signals:nullptr);
            const bool usable=result->signals && g.edges>=100 && g.coverage<.5f &&
                !g.inverted_regions.mask && g.upright>g.flipped;
            CHECK(usable && !track.validated);
            policy.checked(track,now,usable);
        }
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait));
        CHECK(frame.info.frame_id==uint64_t(i));
        CHECK_MSG(bool(frame.info.flat)==(i>=8 && i<=10),"frame %d mode %d flat %d ready %d",
                  i,int(mode),frame.info.flat,b.producer.mapped(token));
        CHECK(!frame.info.excluded_region);
        const auto* hints=reader->find(i);
        CHECK(!routes.drain(gen,[&](const RouteEvent& e) {
            if(std::strcmp(e.action,"landmark-proof")==0 && std::string(e.detail).ends_with("linked")){
                CHECK((i==11 || i==12) && e.token==4);
                ++linked;
            }
            if(std::strcmp(e.action,"pair-output")==0)
                CHECK(e.proof_picture==uint64_t(i) && e.proof_stamp==stamp && e.token==token);
        }));
        if(i>=9){
            CHECK(hints && hints->tag.token==4 && hints->tag.stamp==stamp);
            if(hints)CHECK(bool(hints->tag.usable)==(i>=11));
        }
        if(i>=11){
            const auto bytes=bytes_of(b.engine,frame.depth.Get());
            CHECK(bytes.size()==a.z.size()*4 && !std::memcmp(bytes.data(),a.z.data(),bytes.size()));
        }
        // Keep slow GPU readbacks out of the hand-off clock.
        if(i==10 || i==11 || i==13)output.verify(frame,a,i!=10,false,10,true,true,hints);
    }
    CHECK(linked==2 && !track.validated && !track.votes.good());
}

TEST(local_bubbles_checked_masks_never_decode_as_one_tile) {
    for(unsigned a=0;a<12;++a)for(unsigned b=a+1;b<12;++b) {
        const auto mask=(1u<<a)|(1u<<b);
        const auto status=depth_status(false,mask,true);
        CHECK(status>1 && excluded_tile(status,true,true)==mask);
        CHECK(!excluded_tile(status,true) && !excluded_tile(status,false,true));
        CHECK(depth_status(false,mask)==1 && depth_status(true,mask,true)==1);
        for(unsigned j=0;j<32;++j)CHECK(!excluded_tile(status^(1u<<j),true,true));
    }
    for(unsigned k=0;k<4096;++k)
        if(std::popcount(k)!=2)CHECK(depth_status(false,k,true)==1);
}

TEST(local_bubbles_follow_current_planes_and_rebuild_each_sector) {
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    auto m=std::make_unique<SurfaceMemory>();
    SurfaceHints hints;
    constexpr unsigned masks[]={0,0,0,0,0,0,4,4,516,512,516,516,516,512,512,512,512,0};
    for(int i=1;i<=18;++i) {
        auto f=corridor_frame(i,3,i<=5?M::Admitted:h->mapped(3)?M::Map:M::Watch);
        f.regional=f.spatial=true;
        h->append(f,corridor(.6f*(i-3),.068f,-.006f),nullptr,m.get(),&hints);
        const auto& p=h->motion();
        CHECK_MSG(p.cloud.excluded==masks[i-1],"original %d mask %x",i,p.cloud.excluded);
        if(i>=9) {
            CHECK(f.follow==M::Map && hints.tag.stamp==f.stamp && hints.tag.usable);
            CHECK(!(p.cloud.excluded&p.cloud.local_support));
            CHECK(p.maintained==(i==18));
            CHECK(p.cloud.local_test==(i==18?BubbleCheck::Restored:BubbleCheck::Partial));
            CHECK((p.cloud.persistent|p.cloud.excluded)==0xfff);
        }
    }
}

TEST(local_bubbles_drop_stale_or_incompatible_depth_even_under_a_mask) {
    using M=CloudMode;
    auto h=std::make_unique<SignalHistory>();
    auto m=std::make_unique<SurfaceMemory>();
    SurfaceHints hints;
    for(int i=1;i<=11;++i) {
        auto f=corridor_frame(i,3,i<=5?M::Admitted:h->mapped(3)?M::Map:M::Watch);
        f.regional=f.spatial=true;
        auto scene=[](int n){return corridor(.6f*(n-3),.068f,-.006f);};
        auto now=scene(i);
        if(i>=9) {
            const auto older=scene(i-1);
            for(unsigned fault=0;fault<27;++fault) {
                auto trial=std::make_unique<SignalHistory>(*h);
                auto mem=std::make_unique<SurfaceMemory>(*m);
                auto q=f;auto g=now;
                switch(fault) {
                case 0:q.stamp=0;break;
                case 1:q.stamp-=4;break;
                case 2:++q.generation;break;
                case 3:++q.source.token;break;
                case 4:++q.source.resource;break;
                case 5:++q.source.epoch;break;
                case 6:++q.source.writer;break;
                case 7:q.source.flip=true;break;
                case 8:q.source.reversed=false;break;
                case 9:++q.picture;break;
                case 10:q.tick+=101;break;
                case 11:q.regional=false;break;
                case 12:q.spatial=false;break;
                case 13:q.follow=M::Watch;break;
                case 14:q.follow=M::Search;break;
                case 15:g=older;break;
                case 16:for(int j=0;j<14400;++j)g[j].z=older[j].z;break;
                case 17:for(int j=0;j<7200;++j)g[j].z=older[j].z;break;
                case 18:for(int j=0;j<14400;++j)g[j].rgb=older[j].rgb;break;
                case 19:for(int j=0;j<14400;++j)g[j].z=now[j/160*160+(j+1)%160].z;break;
                case 20:g.back().z=std::numeric_limits<float>::quiet_NaN();break;
                case 21:for(auto& x:g)x.rgb=0;break;
                case 25:g=scene(i-2);break;
                case 26: {
                    const auto previous=scene(i-3);
                    for(int y=0;y<30;++y)for(int x=0;x<40;++x)
                        g[160*y+x].z=previous[160*y+x].z;
                    break;
                }
                case 22:case 23:case 24:
                    for(int y=0;y<30;++y)for(int x=80;x<120;++x) {
                        const int j=160*y+x;
                        if(fault!=23)g[j].z=older[j].z;
                        if(fault!=22)g[j].rgb=older[j].rgb;
                    }
                    break;
                }
                trial->append(q,g,nullptr,mem.get(),&hints);
                CHECK_MSG(!trial->motion().maintained && !trial->motion().cloud.excluded,
                          "local original %d fault %u",i,fault);
            }
        }
        h->append(f,now,nullptr,m.get(),&hints);
        if(i>=9)CHECK(h->motion().cloud.local_test==BubbleCheck::Partial);
    }
}

namespace {
SignalGrid wake_scene(int frame) {
    return corridor(.08f*(frame-3),.068f,.003f);
}
SignalFrame wake_frame(unsigned i) {
    auto f=corridor_frame(i,3,i<=2?CloudMode::Admitted:i==3?CloudMode::Watch:
                               i==4?CloudMode::Search:CloudMode::Map);
    f.regional=f.spatial=true;
    f.sampled=i==4;
    return f;
}
ProbeTag wake_tag() {
    ProbeTag t;
    t.picture=4;t.resource=2;t.token=3;t.epoch=3;t.tick=40;
    t.generation=1;t.format=t.view=24;t.reversed=1;t.width=t.dw=2560;t.height=t.dh=1440;
    t.state=uint32_t(GeometryState::Rejected);
    return t;
}
struct WakeBench {
    SignalHistory h;
    SurfaceMemory m;
    SurfaceHints hints;
    void append(unsigned i) { h.append(wake_frame(i),wake_scene(i),nullptr,&m,&hints); }
    WakeBench() { for(unsigned i=1;i<=4;++i)append(i); }
};
}

TEST(bubble_wake_requests_only_on_same_sample_and_never_grants_a_vote) {
    auto base=std::make_unique<WakeBench>();
    CHECK(!base->h.mapped(3) && base->hints.tag.usable);
    for(unsigned fault=0;fault<17;++fault) {
        auto b=std::make_unique<WakeBench>(*base);
        auto t=wake_tag();
        switch(fault) {
        case 0:++t.picture;break;
        case 1:--t.picture;break;
        case 2:++t.resource;break;
        case 3:++t.token;break;
        case 4:++t.epoch;break;
        case 5:++t.generation;break;
        case 6:++t.view;break;
        case 7:++t.width;break;
        case 8:++t.dh;break;
        case 9:t.dark=1;break;
        case 10:t.flip=1;break;
        case 11:t.reversed=0;break;
        case 12:t.tick+=17;break;
        case 13:t.state=uint32_t(GeometryState::Validated);break;
        case 14:t.evidence=uint32_t(GeometryEvidence::Global);break;
        case 15:++t.space;break;
        case 16:t.format=0;break;
        }
        CHECK(!b->h.request_map(t,1) && !b->h.mapped(3) && !b->h.motion().maintained);
    }
    // The ordinary fit in this turn builds at 20, then keeps 23-26.
    // A bubble must not discard that run to start a competing one.
    auto rebuilding=std::make_unique<WakeBench>();
    rebuilding->h.reset();rebuilding->m.reset();
    for(unsigned i=1;i<=26;++i) {
        auto f=wake_frame(i);
        f.sampled=i<=4 || i%8==4;
        f.follow=i<=2?CloudMode::Admitted:rebuilding->h.mapped(3)?CloudMode::Map:
                 f.sampled?CloudMode::Search:CloudMode::Watch;
        rebuilding->h.append(f,corridor(.3f*(int(i)-3),.068f,.009f),nullptr,
                             &rebuilding->m,&rebuilding->hints);
        if(f.sampled && i>=4) {
            auto t=wake_tag();t.picture=i;t.tick=f.tick;
            const bool asked=rebuilding->h.request_map(t,1);
            if(i==20)CHECK(!asked && rebuilding->h.motion().cloud.result==CloudResult::Building);
        }
        if(i>=23)CHECK(rebuilding->h.motion().maintained || rebuilding->h.motion().cloud.excluded);
    }
    auto control=std::make_unique<WakeBench>(*base);
    for(unsigned i=5;i<=8;++i) {
        auto f=wake_frame(i);f.follow=CloudMode::Watch;
        control->h.append(f,wake_scene(i),nullptr,&control->m,&control->hints);
        CHECK(!control->h.mapped(3) && !control->h.motion().maintained);
    }
    auto& h=base->h;
    auto still=std::make_unique<WakeBench>(*base);
    CHECK(!still->h.request_map(wake_tag(),1,SurveyReply::Still) && !still->h.mapped(3));
    CHECK(h.request_map(wake_tag(),1) && h.mapped(3) && !h.mapped(4));
    CHECK(!h.request_map(wake_tag(),1) && !h.motion().maintained);
    for(unsigned i=5;i<=14;++i) {
        base->append(i);
        CHECK(h.motion().maintained==(i>=6));
        CHECK(h.motion().cloud.wake==(i==5?WakeCheck::First:WakeCheck::Restored));
        CHECK(!h.motion().cloud.excluded && !h.motion().cloud.veto());
    }
    base->append(15);
    CHECK(!h.motion().maintained && !h.mapped(3));
    CHECK(!h.request_map(wake_tag(),1));
}

static void wake_faults(WakeBench& bench,unsigned first) {
    auto* good=&bench;
    for(unsigned i=first;i<first+3;++i) {
        auto sources=std::make_unique<std::array<SignalGrid,3>>();
        for(unsigned j=0;j<3;++j)(*sources)[j]=wake_scene(i-j);
        const auto& old=(*sources)[1];
        const auto& older=(*sources)[2];
        for(unsigned fault=0;fault<45;++fault) {
            auto b=std::make_unique<WakeBench>(*good);
            auto f=wake_frame(i);
            auto grid=std::make_unique<SignalGrid>((*sources)[0]);
            auto& g=*grid;
            switch(fault) {
            case 0:f.stamp=0;break;
            case 1:f.stamp-=4;break;
            case 2:++f.generation;break;
            case 3:++f.source.token;break;
            case 4:++f.source.resource;break;
            case 5:++f.source.epoch;break;
            case 6:++f.source.writer;break;
            case 7:f.source.flip=true;break;
            case 8:f.source.reversed=false;break;
            case 9:++f.picture;break;
            case 10:f.tick+=100;break;
            case 11:f.regional=false;break;
            case 12:f.spatial=false;break;
            case 13:g=old;break;
            case 14:g=older;break;
            case 15:g[0].z=std::numeric_limits<float>::quiet_NaN();break;
            case 16:for(unsigned j=0;j<g.size();++j)g[j].rgb=old[j].rgb;break;
            case 17:for(unsigned j=0;j<g.size();++j)g[j].z=old[j].z;break;
            case 18:for(unsigned j=0;j<g.size();++j)g[j].z=older[j].z;break;
            case 19:for(unsigned j=0;j<g.size();++j)g[j].z=old[(j+3)%g.size()].z;break;
            case 20:b->m.reset();break;
            default:
                for(unsigned j=0;j<g.size();++j)
                    if(j%160/40+4*(j/160/30)==(fault-21)%12)
                        g[j].z=fault<33?old[j].z:older[j].z;
            }
            b->h.append(f,g,nullptr,&b->m,&b->hints);
            CHECK_MSG(!b->h.motion().maintained && !b->h.motion().cloud.excluded &&
                      !b->h.mapped(3),"wake frame %u fault %u",i,fault);
        }
        good->append(i);
        CHECK(good->h.motion().maintained==(i>first));
    }
}

TEST(bubble_wake_refuses_replayed_depth_missing_receipts_and_unrelated_surfaces) {
    auto good=std::make_unique<WakeBench>();
    CHECK(good->h.request_map(wake_tag(),1));
    wake_faults(*good,5);
}

TEST(lab_neighbours_are_measured_one_hop_only_and_respect_crease_and_zone) {
    using C=BubbleConfig;
    std::array<collective::Sample,576> a{};
    BubbleReading r;
    r.config={1,1};
    r.config.value[C::Sharing]=100;
    r.config.value[C::Refresh]=53;
    a[35]={1,0,0,.45f};a[34]=a[36]={1,0,0,.95f};
    collective::measure(a,r);
    CHECK(r.helped==1 && r.refreshed==3 && (r.cells[35]&128) && !r.proposals);
    const auto cells=r.cells;
    collective::measure(a,r);
    CHECK(r.cells==cells && r.observed==3 && !r.cells[37]);
    r.config.bias[0]=20;
    collective::measure(a,r);
    CHECK(!(r.cells[35]&128) && !r.helped);
    r.config.bias[0]=0;
    for(int i=0;i<5;++i) {
        auto src=a;
        if(!i)src[34].q=1.5f;
        if(i==1)src[36].du=.01f;
        if(i==2)src[36]={};
        if(i==3)src[35].own=.05f;
        if(i==4)r.config.value[C::Sharing]=0;
        collective::measure(src,r);
        CHECK(!(r.cells[35]&128) && !r.helped);
    }
    r.config={2,1};
    r.config.value[C::Refresh]=53;
    r.config.value[C::Sharing]=100;
    a={};a[31]=a[33]={1,0,0,.95f};a[32]={1,0,0,.45f};
    collective::measure(a,r);
    CHECK(!(r.cells[32]&128));
    r.config.bank=0;
    collective::measure(a,r);
    CHECK(!r.observed && !r.refreshed && !r.cells[33]);
}

TEST(lab_channel_atomic_heartbeat_generation_bounds_and_rollback) {
    const auto id=LONG64(GetCurrentProcessId())*1000000+34;
    LabSender writer;
    LabReceiver reader;
    BubbleConfig c{1,1};
    writer.send(id,3,c,1000);
    CHECK(!reader.poll(id,3,1000).enabled());
    writer.send(id,3,c,1001);
    CHECK(reader.poll(id,3,1001)==c);
    for(auto& b:c.bias)b=-12;
    ++c.revision;
    writer.send(id,3,c,1010);
    CHECK(reader.poll(id,3,1011)==c);
    c.bank=0;++c.revision;
    writer.send(id,3,c,1012);
    CHECK(reader.poll(id,3,1012)==c);
    CHECK(!reader.poll(id,3,1763).valid());
    c={4,1};
    writer.send(id,3,c,1800);
    CHECK(reader.poll(id,3,1800).enabled());
    CHECK(!reader.poll(id,4,1801).enabled());
    for(int j=0;j<BubbleConfig::Count;++j) {
        c.value[j]=BubbleConfig::maximum[j]+1;
        CHECK(!c.valid());c={4,1};
        c.value[j]=BubbleConfig::minimum[j]-1;
        CHECK(!c.valid());c={4,1};
    }
    c.bias[11]=21;CHECK(!c.valid());
}

static std::unique_ptr<WakeBench> private_lab(unsigned bank) {
    auto b=std::make_unique<WakeBench>();
    b->m.reset();
    b->m.configure({1,bank});
    for(unsigned j=5;j<=14;++j) {
        auto f=wake_frame(j);
        f.follow=j==14?CloudMode::Search:CloudMode::Watch;
        f.sampled=j==14;
        b->h.append(f,wake_scene(j),nullptr,&b->m,&b->hints);
    }
    return b;
}

TEST(lab_private_support_needs_independent_request_and_two_fresh_maps) {
    auto t=wake_tag();t.picture=14;t.tick=140;
    auto ref=private_lab(0);
    CHECK(!ref->hints.tag.usable && !ref->h.request_map(t,1));
    auto b=private_lab(1);
    const auto& d=b->hints.lab;
    CHECK_MSG(d.proposals && !b->hints.tag.usable,"observed %u refresh %u mask %03x usable %u sync %03x",
        d.observed,d.refreshed,d.proposals,b->hints.tag.usable,b->hints.tag.sync);
    CHECK(!b->h.motion().maintained && !b->h.mapped(3));
    auto bad=std::make_unique<WakeBench>(*b);
    CHECK(!bad->h.request_map(t,0) && !bad->h.request_map(t,1));
    CHECK(b->h.request_map(t,1));
    b->append(15);
    CHECK(!b->h.motion().maintained && b->h.motion().cloud.wake==WakeCheck::First);
    b->append(16);
    CHECK(b->h.motion().maintained && b->h.motion().cloud.wake==WakeCheck::Restored);
}

TEST(lab_private_proposals_refuse_replay_missing_receipts_and_unrelated_surfaces) {
    auto good=private_lab(1);
    auto t=wake_tag();t.picture=14;t.tick=140;
    CHECK(good->h.request_map(t,1));
    wake_faults(*good,15);
}

TEST(bubble_wake_inflight_watches_are_private_and_gaps_cancel_the_request) {
    auto b=std::make_unique<WakeBench>();
    for(unsigned i=5;i<=6;++i) {
        auto f=wake_frame(i);f.follow=CloudMode::Watch;
        b->h.append(f,wake_scene(i),nullptr,&b->m,&b->hints);
        if(i==5)CHECK(b->h.request_map(wake_tag(),1));
        CHECK(b->h.mapped(3) && !b->h.motion().maintained);
    }
    // A fresh worker response can sustain low-speed motion. The late
    // response is matched to its specific sampled and verified Map.
    auto sustained=std::make_unique<WakeBench>(*b);
    for(unsigned i=7;i<=31;++i) {
        auto f=wake_frame(i);f.sampled=i==12 || i==20;
        sustained->h.append(f,wake_scene(i),nullptr,&sustained->m,&sustained->hints);
        if(i==14 || i==22) {
            auto t=wake_tag();t.picture=i-2;t.tick=10*t.picture;
            CHECK(!sustained->h.request_map(t,2));
            CHECK(sustained->h.request_map(t,1));
            CHECK(!sustained->h.request_map(t,1));
        }
        CHECK(sustained->h.motion().maintained==(i>=8 && i<=30));
    }
    auto stopped=std::make_unique<WakeBench>(*b);
    stopped->h.cancel_request();
    CHECK(!stopped->h.mapped(3) && !stopped->h.request_map(wake_tag(),1));
    b->append(7);
    CHECK(!b->h.motion().maintained && b->h.mapped(3));
    b->append(8);
    CHECK(b->h.motion().maintained);
    b->h.reset();
    CHECK(!b->h.mapped(3) && !b->h.request_map(wake_tag(),1));
}

// Use the worker's real full/outside search. Only the survey state
// (one prior admission, then a loss of votes) is scripted.
static GridAssist::Result wake_series() {
    GridAssist assist;
    auto p=std::make_unique<ProbeGrid>();
    GridAssist::Result result{};
    for(int i=1;i<=4;++i) {
        auto& t=p->tag;
        t=wake_tag();t.picture=i;t.tick=10*i;
        t.width=t.dw=W;t.height=t.dh=H;t.format=t.view=DXGI_FORMAT_R8G8B8A8_UNORM;
        if(i==1) {
            t.state=unsigned(GeometryState::Validated);
            t.evidence=unsigned(GeometryEvidence::Global);
        }
        auto g=wake_scene(i);
        for(int y=0;y<180;++y)for(int x=0;x<320;++x) {
            const auto& s=g[y/2*160+x/2];
            auto& l=p->pixels[y*320+x];
            l.whole=s.rgb;l.depth=s.z;
        }
        const auto c=compare_grid(*p);
        const SpatialChecks checks(*p,c);
        result=assist.observe(t,checks.both && checks.consistent,checks.strict);
        CHECK(result.anchor==1 && result.strict==unsigned(i-1));
    }
    return result;
}

namespace {
SignalGrid still_scene(unsigned n,bool periodic=true,unsigned period=8);
constexpr int freeze_at=31;
void cyclic_strip(SignalGrid& g,unsigned n) {
    // A non-planar strip in the first sector. Its sampling error
    // repeats exactly, while the animated corner remains independent.
    if(n%8==4)for(int y=0;y<30;++y)for(int x=0;x<13;++x)g[y*160+x].z*=1.0003f;
}
// Keep the large grid temporaries off the call stack of wake_series,
// which performs an independent, full-resolution worker search.
__declspec(noinline) void bubble_field(Field& a,int i,bool wake,bool stationary) {
    const int n=i==freeze_at?i-1:i;
    auto grid=stationary?still_scene(n):
        corridor((wake?.08f:.6f)*(i-3),.068f,wake?.003f:-.006f);
    if(stationary)cyclic_strip(grid,n);
    for(int y=0;y<H;++y)for(int x=0;x<W;++x) {
        const auto& s=grid[y/2*160+x/2];
        a.rgb[y*W+x]=0xff000000u|s.rgb;a.z[y*W+x]=s.z;
    }
}
}
static void bubble_receipt_chain(bool wake,bool stationary=false) {
    using M=CloudMode;using Pic=BridgeProducer12::Picture;
    Pair12 b(stationary?L"rest_bubbles":wake?L"wake_bubbles":L"current_local_bubbles");
    LabSender lab;
    BubbleChannel pulses;
    const auto evidence=wake?wake_series():GridAssist::Result{};
    const auto gen=b.consumer.engine_generation();
    if(wake)CHECK(pulses.create(BubbleChannel::key(b.consumer.producer_id(),gen)));
    b.consumer.regional_depth(true);
    RouteTrace tracker;RouteLog routes;
    CHECK(tracker.create(b.consumer.producer_id()) && routes.attach(b.consumer.producer_id()));
    b.producer.observe_receipts(tracker);
    Output output(b.engine);output.renderer.prepare_bubbles();output.reference.prepare_bubbles();
    CHECK(b.producer.start_signals());
    auto reader=std::make_unique<SurfaceReader>();CHECK(reader->attach(b.consumer.producer_id(),gen));
    ComPtr<ID3D12CommandQueue> render;const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"local writer");
    StampWriter12 stamps;ComPtr<ID3D12Resource> marker,depth;
    // Prepare the scene outside the capture clock. WARP may spend longer
    // than a real frame allocating and uploading the two input textures.
    // Each original still executes its own copy and stamp on the queue.
    const int count=stationary?freeze_at:wake?7:9;
    struct Input {
        Field data{0,0};
        ComPtr<ID3D12Resource> color,upload;
    };
    std::vector<Input> inputs(count);
    for(int i=1;i<=count;++i) {
        auto& in=inputs[i-1];
        bubble_field(in.data,i,wake,stationary);
        in.color=b.game.texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                in.data.rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
        in.upload=b.game.texture(W,H,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,in.data.z.data(),4,
                                 i>1?D3D12_RESOURCE_STATE_COPY_SOURCE:copyState);
    }
    unsigned seen=0,cycles=0;
    const auto start=GetTickCount64();
    for(int i=1;i<=count;++i) {
        // As in the game, survey the first admission too. This compiles
        // the survey shaders before the 100 ms reacquisition clock starts.
        const bool warm=wake && i==1;
        const bool probe=wake && i==4;
        // The worker needs positive physical age on the sampled pair.
        // A fast test can submit originals 2, 3 and 4 in one Windows
        // clock tick. Cross one real tick before sampling, without
        // changing, backdating or extending the production deadlines.
        if(probe) {
            const auto tick=GetTickCount64();
            while(GetTickCount64()==tick)Sleep(1);
        }
        if(stationary)lab.send(b.consumer.producer_id(),gen,{1,1},GetTickCount64());
        const auto mode=stationary?(i<=24?M::Admitted:M::Continue):
            i<=(wake?2:5)?M::Admitted:probe?M::Search:b.producer.mapped(3)?M::Map:M::Watch;
        const auto& [a,color,upload]=inputs[i-1];
        b.game.begin();
        if(depth)b.game.list->CopyResource(depth.Get(),upload.Get());else depth=upload;
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run();b.game.finish();
        const Pic z{depth.Get(),copyState};
        tracker.frame(gen,i);
        const SignalOrigin origin{3,2,3,true,false,uintptr_t(render.Get())};
        auto sent=b.producer.publish(b.game.queue.Get(),{color.Get(),D3D12_RESOURCE_STATE_PRESENT},
            mode==M::Watch || probe?Pic{}:z,{uint64_t(i),i*10,true},Extra::None,{},0,
            (warm || probe)?DepthProbe12{3,depth.Get(),copyState,true}:DepthProbe12{},
            render.Get(),{marker.Get(),stamp},false,origin,3,mode,mode==M::Watch?z:Pic{});
        CHECK_MSG(sent==Publish::Done,"local %d %s",i,b.producer.last_error().c_str());
        if(sent!=Publish::Done)return;
        b.producer.finish();
        if(warm)CHECK(b.producer.poll_probe().has_value());
        if(probe) {
            const auto result=b.producer.poll_probe();
            CHECK(result && result->signals && pulses.requested(gen));
            if(!result || !result->signals)return;
            auto t=wake_tag();
            t.generation=gen;t.tick=result->signals->tick;
            t.width=t.dw=W;t.height=t.dh=H;t.format=t.view=DXGI_FORMAT_R8G8B8A8_UNORM;
            CHECK(pulses.send(t,evidence.anchor,evidence.strict));
        }
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait));
        CHECK(frame.info.frame_id==uint64_t(i));
        const auto* hints=reader->find(i);
        if(wake)std::printf("    wake %d at %llu ms, usable %u sync %x\n",i,
            GetTickCount64()-start,hints?hints->tag.usable:0,hints?hints->tag.sync:0);
        CHECK(hints && hints->tag.token==3 && hints->tag.stamp==stamp);
        if(wake)CHECK_MSG(bool(frame.info.flat)==(i>=3 && i<=6),"wake %d mode %d flat %d",i,int(mode),frame.info.flat);
        if(stationary)CHECK_MSG(bool(frame.info.flat)==(i==freeze_at),"stationary %d flat %d",i,frame.info.flat);
        CHECK(!routes.drain(gen,[&](const RouteEvent& e) {
            if(stationary && std::strcmp(e.action,"bubble-cycle")==0 && i>=25 && i<freeze_at) {
                CHECK(e.proof_picture==uint64_t(i) && e.proof_stamp==stamp);
                CHECK(std::string(e.detail).starts_with(std::to_string(i)+" ready 8 7ff/"));
                if(i==28)CHECK_MSG(std::string(e.detail).ends_with("7ff/7ff/1 16/16"),"cycle %d %s",i,e.detail);
                ++cycles;
            }
            if(stationary && std::strcmp(e.action,"bubble-still")==0) {
                if(i>=25 && i<freeze_at) {
                    CHECK(e.proof_picture==uint64_t(i) && e.proof_stamp==stamp);
                    CHECK_MSG(std::string(e.detail).ends_with(" 8 held"),"still %d %s",i,e.detail);
                    ++seen;
                }
            }
            if(wake && std::strcmp(e.action,"bubble-wake")==0) {
                CHECK_MSG(std::string(e.detail).ends_with(i==5?" 1":i==6?" 3":" 4"),"wake %d %s",i,e.detail);
                ++seen;
            }
            if(std::strcmp(e.action,"bubble-proof")==0 && std::string(e.detail).ends_with(" 7")) {
                CHECK(i==9 && e.token==3);
                ++seen;
            }
            if(std::strcmp(e.action,"pair-output")==0)
                CHECK(e.proof_picture==uint64_t(i) && e.proof_stamp==stamp && e.token==3);
        }));
        if(stationary && i>=25) {
            if(i!=freeze_at && !frame.info.flat) {
                const auto bytes=bytes_of(b.engine,frame.depth.Get());
                CHECK(bytes.size()==a.z.size()*4 && !std::memcmp(bytes.data(),a.z.data(),bytes.size()));
            }
            output.verify(frame,a,true,false,10,true,true,hints);
        } else if(!stationary && i==(wake?7:9)) {
            CHECK(!frame.info.flat && frame.info.excluded_region==(wake?0u:516u) && frame.info.double_exclusion==!wake);
            const auto bytes=bytes_of(b.engine,frame.depth.Get());
            CHECK(bytes.size()==a.z.size()*4 && !std::memcmp(bytes.data(),a.z.data(),bytes.size()));
            output.verify(frame,a,true,false,10,true,true,hints);
        }
    }
    CHECK(seen==(stationary?freeze_at-25u:wake?3u:1u));
    CHECK(cycles==(stationary?freeze_at-25u:0u));
}
// The whole way back of a lost track before a camera at rest: private
// originals, one worker reply, a first flat copy, then both eyes.
static void cold_receipt_chain() {
    using M=CloudMode;using Pic=BridgeProducer12::Picture;
    constexpr int asked=36,frozen=44;
    Pair12 b(L"cold_rest_bubbles");
    LabSender lab;BubbleChannel pulses;
    const auto gen=b.consumer.engine_generation();
    CHECK(pulses.create(BubbleChannel::key(b.consumer.producer_id(),gen)));
    b.consumer.regional_depth(true);
    RouteTrace tracker;RouteLog routes;
    CHECK(tracker.create(b.consumer.producer_id()) && routes.attach(b.consumer.producer_id()));
    b.producer.observe_receipts(tracker);
    Output output(b.engine);output.renderer.prepare_bubbles();output.reference.prepare_bubbles();
    CHECK(b.producer.start_signals());
    auto reader=std::make_unique<SurfaceReader>();CHECK(reader->attach(b.consumer.producer_id(),gen));
    ComPtr<ID3D12CommandQueue> render;const D3D12_COMMAND_QUEUE_DESC desc{};
    check(b.game.device->CreateCommandQueue(&desc,IID_PPV_ARGS(&render)),"cold writer");
    StampWriter12 stamps;ComPtr<ID3D12Resource> marker,depth;
    struct Input { Field data{0,0}; ComPtr<ID3D12Resource> color,upload; };
    std::vector<Input> inputs(frozen);
    for(int i=1;i<=frozen;++i) {
        auto& in=inputs[i-1];
        const auto grid=still_scene(i==frozen?i-1:i);
        for(int y=0;y<H;++y)for(int x=0;x<W;++x) {
            const auto& s=grid[y/2*160+x/2];
            in.data.rgb[y*W+x]=0xff000000u|s.rgb;in.data.z[y*W+x]=s.z;
        }
        in.color=b.game.texture(W,H,DXGI_FORMAT_R8G8B8A8_UNORM,D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET,
                                in.data.rgb.data(),4,D3D12_RESOURCE_STATE_PRESENT);
        in.upload=b.game.texture(W,H,DXGI_FORMAT_R32_TYPELESS,D3D12_RESOURCE_FLAG_NONE,in.data.z.data(),4,
                                 i>1?D3D12_RESOURCE_STATE_COPY_SOURCE:copyState);
    }
    std::string steps;
    int shown=0;
    for(int i=1;i<=frozen;++i) {
        const bool probe=i<=asked && i%8==4;
        if(probe) {
            const auto tick=GetTickCount64();
            while(GetTickCount64()==tick)Sleep(1);
        }
        lab.send(b.consumer.producer_id(),gen,{1,1},GetTickCount64());
        const auto mode=i<=2?M::Admitted:probe?M::Search:b.producer.mapped(3)?M::Map:M::Watch;
        CHECK_MSG((mode==M::Map)==(i>asked+1),"cold %d mode %d",i,int(mode));
        const auto& [a,color,upload]=inputs[i-1];
        b.game.begin();
        if(depth)b.game.list->CopyResource(depth.Get(),upload.Get());else depth=upload;
        const auto stamp=stamps.record(b.game.device.Get(),b.game.list.Get(),marker);
        b.game.run();b.game.finish();
        const Pic z{depth.Get(),copyState};
        tracker.frame(gen,i);
        const SignalOrigin origin{3,2,3,true,false,uintptr_t(render.Get())};
        const auto sent=b.producer.publish(b.game.queue.Get(),{color.Get(),D3D12_RESOURCE_STATE_PRESENT},
            mode==M::Watch || probe?Pic{}:z,{uint64_t(i),i*10,true},Extra::None,{},0,
            probe || i==1?DepthProbe12{3,depth.Get(),copyState,true}:DepthProbe12{},
            render.Get(),{marker.Get(),stamp},false,origin,3,mode,mode==M::Watch?z:Pic{});
        CHECK_MSG(sent==Publish::Done,"cold %d %s",i,b.producer.last_error().c_str());
        if(sent!=Publish::Done)return;
        b.producer.finish();
        if(i==1)CHECK(b.producer.poll_probe().has_value());
        if(probe) {
            const auto result=b.producer.poll_probe();
            CHECK(result && result->signals && pulses.requested(gen));
            if(!result || !result->signals)return;
            if(i==asked) {
                auto t=wake_tag();
                t.picture=i;t.generation=gen;t.tick=result->signals->tick;
                t.width=t.dw=W;t.height=t.dh=H;t.format=t.view=DXGI_FORMAT_R8G8B8A8_UNORM;
                CHECK(pulses.send(t,1,3));
            }
        }
        BridgeFrame frame;
        CHECK(b.consumer.acquire(b.engine.ctx.Get(),frame,kWait) && frame.info.frame_id==uint64_t(i));
        const auto* hints=reader->find(i);
        CHECK(hints && hints->tag.stamp==stamp);
        const bool held=i>=asked+3 && i<frozen;
        CHECK_MSG(bool(frame.info.flat)==(i>2 && !held),"cold %d flat %d",i,frame.info.flat);
        CHECK(!routes.drain(gen,[&](const RouteEvent& e) {
            if(std::strcmp(e.action,"bubble-cold"))return;
            CHECK(e.proof_picture==uint64_t(i) && e.proof_stamp==stamp && e.token==3);
            CHECK(std::string(e.detail).starts_with(std::to_string(i)+" 36 "));
            steps+=std::string(e.detail).substr(std::string(e.detail).rfind(' ')+1)[0];
        }));
        if(!held && i!=frozen)continue;
        if(held && !frame.info.flat) {
            // This original's own depth, bit for bit.
            const auto bytes=bytes_of(b.engine,frame.depth.Get());
            CHECK(bytes.size()==a.z.size()*4 && !std::memcmp(bytes.data(),a.z.data(),bytes.size()));
            ++shown;
        }
        output.verify(frame,a,true,false,10,true,true,hints);
    }
    CHECK_MSG(shown==frozen-asked-3 && steps=="afhhhhhr","cold %d shown, %s",shown,steps.c_str());
}
TEST(bubble_wake_cold_rest_round_trip_to_packed_eyes_then_freeze) { cold_receipt_chain(); }
TEST(lab_still_chain_current_receipt_to_packed_eyes_then_freeze) { bubble_receipt_chain(false,true); }
TEST(local_bubbles_chain_current_gpu_receipt_to_packed_eyes) { bubble_receipt_chain(false); }
TEST(bubble_wake_round_trip_to_current_depth_and_both_packed_eyes) { bubble_receipt_chain(true); }

TEST(surface_memory_tracks_under_watch_and_drops_invalid_sources) {
    auto mem=std::make_unique<SurfaceMemory>();
    SurfaceHints hints;
    MotionProof proof;
    std::array<uint64_t,SurfaceHints::count> first{};
    unsigned moved=0,under_watch=0,hidden=0,restored=0;
    for(unsigned i=0;i<17;++i) {
        auto f=corridor_frame(i+1,1,i==0?CloudMode::Admitted:CloudMode::Watch);
        f.regional=true;
        auto g=corridor(float(i),.068f,-.006f);
        if(i==6 || i==7)for(int y=15;y<70;++y)for(int x=36;x<85;++x)
            g[y*160+x]={0x151515u,.16f};
        if(i==10)proof.cloud.opening=1u<<5;else proof.cloud.opening=0;
        mem->update(f,g,proof,hints);
        if(!i)for(unsigned j=0;j<first.size();++j)first[j]=mem->identity(j);
        if(i<3)CHECK(!hints.tag.usable);
        if(i==6 || i==7)CHECK(hints.tag.near_count>60);
        for(unsigned j=0;j<first.size();++j) {
            const auto& p=hints.patches[j];
            if(p.support) {
                CHECK(p.support>0 && p.support<=1 && p.q<.01f);
                const auto zone=j%32/8+4*(j/32/6);
                CHECK(!(proof.cloud.veto()&(1u<<zone)));
                const auto it=std::find(first.begin(),first.end(),mem->identity(j));
                if(it!=first.end() && it!=first.begin()+j)++moved;
            }
        }
        under_watch+=hints.tag.usable;
        hidden+=hints.tag.hidden;restored+=hints.tag.restored;
    }
    std::printf("    watch supports %u moved %u hidden %u restored %u\n",under_watch,moved,hidden,restored);
    CHECK(under_watch>0 && moved>0 && hidden>0 && restored>0);
    auto f=corridor_frame(18,1,CloudMode::Watch);f.regional=true;
    auto bad=corridor(17);
    bad[345].z=std::numeric_limits<float>::quiet_NaN();
    mem->update(f,bad,{},hints);CHECK(!hints.tag.picture);
    for(int fault=0;fault<10;++fault) {
        mem->reset();
        for(unsigned j=1;j<=6;++j) {
            f=corridor_frame(j,1,CloudMode::Admitted);f.regional=true;
            mem->update(f,corridor(float(j)),{},hints);
        }
        CHECK(hints.tag.tracked>0);
        f=corridor_frame(7,1,CloudMode::Watch);f.regional=true;
        switch(fault) {
            case 0: f.source.token++;break;
            case 1: f.source.writer++;break;
            case 2: f.source.epoch++;break;
            case 3: f.picture++;break;
            case 4: f.generation++;break;
            case 5: f.stamp-=4;break;
            case 6: f.tick+=150;break;
            case 7: f.source.flip=true;break;
            case 8: f.regional=false;break;
            case 9: f.source.resource++;break;
        }
        mem->update(f,corridor(7),{},hints);
        CHECK(!hints.tag.tracked && !hints.tag.usable && !hints.tag.hidden);
    }
}
TEST(surface_memory_no_credit_for_frozen_or_unanchored_depth) {
    auto memory=std::make_unique<SurfaceMemory>();
    SurfaceHints hints;
    for(unsigned j=1;j<=12;++j) {
        auto f=corridor_frame(j,1,j<7?CloudMode::Search:CloudMode::Admitted);f.regional=true;
        auto grid=corridor(float(j));
        if(j>=10) {
            const auto prev=corridor(float(j-1));
            for(int y=42;y<48;++y)for(int x=68;x<74;++x)
                grid[y*160+x].z=std::nextafter(prev[y*160+x].z,0.f);
            if(j==12)for(unsigned i=0;i<grid.size();++i)grid[i].z=prev[i].z;
        }
        memory->update(f,grid,{},hints);
        if(j<7)CHECK(!hints.tag.usable);
        if(j==10)CHECK(!(hints.tag.sync&(1u<<5)));
    }
    SignalGrid empty{};
    auto f=corridor_frame(13,1,CloudMode::Admitted);f.regional=true;
    memory->update(f,empty,{},hints);
    CHECK(!hints.tag.usable && !hints.tag.tracked);
}
TEST(surface_memory_reader_never_borrows_a_future_or_retired_packet) {
    SurfaceChannel writer;
    auto reader=std::make_unique<SurfaceReader>();
    const auto id=LONG64(GetCurrentProcessId())*100000+151;
    CHECK(writer.create(id) && reader->attach(id,2));
    SurfaceHints h;
    h.tag.stamp=h.tag.token=3;
    h.tag.generation=2;
    for(unsigned j=10;j<13;++j) {h.tag.picture=j;writer.send(h);}
    CHECK(!reader->find(9) && reader->find(10) && reader->find(12));
    CHECK(reader->attach(id,3));
    CHECK(!reader->find(10) && !reader->find(12));
    writer.send(h);CHECK(!reader->find(12));
    h.tag.generation=3;
    for(unsigned j=13;j<32;++j){ h.tag.picture=j;writer.send(h); }
    CHECK(!reader->find(13) && reader->find(31));
}

TEST(regional_fresh_uncontested_pairs_only) {
    using M=CloudMode;
    const auto scene=[](int step){return corridor(float(step),.068f,-.006f);};
    auto h=std::make_unique<SignalHistory>();
    for(int i=0;i<6;++i) {
        auto f=corridor_frame(i+1,1,i==0?M::Admitted:h->mapped(1)?M::Map:M::Watch);
        f.regional=true;
        h->append(f,scene(i));
    }
    CHECK(h->motion().maintained && h->mapped(1));
    for(unsigned phase=6;phase<=7;++phase){
        const auto clean=corridor_frame(phase+1,1,M::Map);
        for(unsigned fault=0;fault<16;++fault) {
            auto t=std::make_unique<SignalHistory>(*h);
            auto f=clean;f.regional=true;
            auto grid=scene(phase);
            const auto prior=scene(phase-1);
            switch(fault){
                case 0: --f.picture;break;
                case 1: f.stamp=0;break;
                case 2: ++f.source.writer;break;
                case 3: ++f.generation;break;
                case 4: ++f.source.token;break;
                case 5: ++f.source.resource;break;
                case 6: ++f.source.epoch;break;
                case 7: f.source.flip=true;break;
                case 8: f.source.reversed=!f.source.reversed;break;
                case 9: f.tick+=101;break;
                case 10: for(unsigned j=0;j<grid.size();++j)grid[j].z=prior[j].z;break;
                case 11: grid[55].z=std::numeric_limits<float>::quiet_NaN();break;
                case 12: for(auto& q:grid)q.z=0;break;
                case 13: for(auto& q:grid)q.z=1-q.z;break;
                case 14: for(auto& q:grid)q.rgb=0;break;
                case 15: f.stamp=1;break;
            }
            t->append(f,grid);
            CHECK_MSG(!t->motion().cloud.excluded && !t->motion().maintained,
                      "phase %u fault %u",phase,fault);
        }
        auto f=clean;f.regional=true;
        h->append(f,scene(phase));
        CHECK_MSG(h->motion().cloud.excluded==16 && h->mapped(1),"phase %u",phase);
    }
    auto last=corridor_frame(9,1,M::Map);last.regional=true;
    h->append(last,scene(8));
    CHECK(h->motion().maintained && !h->motion().cloud.excluded);
}

TEST(regional_chain_keeps_current_uncontested_surfaces) {
    cloud_chain(CloudCase::LocalVeto,true);
}
TEST(surface_memory_receipt_to_packed_eyes) {
    cloud_chain(CloudCase::LocalVeto,true,true);
    cloud_chain(CloudCase::Shifted,true,true);
    cloud_chain(CloudCase::Rebuild,true,true);
}
TEST(regional_chain_rejects_displaced_and_stale) {
    cloud_chain(CloudCase::Shifted,true);
    cloud_chain(CloudCase::Rebuild,true);
}
TEST(regional_chain_24hz_receipts_and_negative_controls) {
    traverse(false,0,false,false,false,true,true);
    traverse(true,0,true,false,false,true,true);
    for(int fault=1;fault<=6;++fault)traverse(true,fault,false,false,false,true,true);
}
TEST(regional_status_requires_opt_in_and_an_intact_mask) {
    CHECK(depth_status(false,0)==0 && depth_status(true,0)==1);
    CHECK(depth_status(false,3)==1 && !excluded_tile(0xffffffff,true));
    for(unsigned bit=1;bit<4096;bit<<=1){
        const auto status=depth_status(false,bit);
        CHECK(status && !excluded_tile(status,false) && excluded_tile(status,true)==bit);
        CHECK(!excluded_tile(depth_status(true,bit),true));
        for(unsigned j=0;j<32;++j)CHECK(!excluded_tile(status^(1u<<j),true));
    }
}

TEST(continuity_chain_cloud_restarts_on_private_observations) {
    cloud_chain(CloudCase::Rebuild);
}

TEST(continuity_chain_local_refusal_keeps_geometry_private) {
    cloud_chain(CloudCase::LocalVeto);
}

TEST(continuity_chain_relative_opening_and_displaced_patch) {
    cloud_chain(CloudCase::Relative);
    cloud_chain(CloudCase::Shifted);
}

TEST(continuity_chain_through_an_opening) {
    traverse(false,0);
    traverse(true,0);
}

TEST(continuity_chain_quiet_wall_then_small_reveal) {
    traverse(false,0,false,false,true);
    traverse(false,8,false,false,true);
}

TEST(continuity_chain_sparse_edges_then_replacement_and_stop) {
    traverse(true,0,false,true);
    traverse(true,5,false,true);
}

TEST(continuity_weak_observation_never_replaces_a_vote_or_opens_a_cold_track) {
    using M=FollowMode;
    DepthSurvey::Track t{31,1,DepthSite::AcrossQueuesSaved,true,8};
    t.validated=true;
    t.orientation=1;
    t.confirmed=100;
    DepthFollow original;
    CHECK(original.plan(&t,true,true,false,1,100)==M::Admitted);
    t.validated=false;
    t.rejected=true;
    t.bad=3;
    t.upright=.05f; t.flipped=.004f; t.edges=300;
    for (int fault=0;fault<=12;++fault) {
        auto policy=original;
        auto track=t;
        switch(fault) {
        case 1: track.flipped=.10f; break;
        case 2: track.edges=99; break;
        case 3: track.coverage=.5f; break;
        case 4: track.featureless=true; break;
        case 5: track.decision.sign=-1; break;
        case 6: track.orientation=-1; break;
        case 7: ++track.queue; break;
        case 8: ++track.resource; break;
        }
        policy.checked(track,110,fault!=9);
        if (fault==10) ++track.token;
        if (fault==11) policy.held(2);
        const char* gate=nullptr;
        const auto m=policy.plan(&track,true,false,true,fault==11?3:2,120,true,fault!=12,false,&gate);
        CHECK_MSG((m==M::Continue)==!fault && conditional(m)==!fault,"weak observation %d",fault);
        CHECK(bool(gate)==bool(fault));
        CHECK(!track.validated && track.rejected && track.confirmed==100 && track.bad==3);
    }
    original.checked(t,110,true);
    for (unsigned i=2;i<=16;++i)
        CHECK(original.plan(&t,true,false,false,i,100.*i,false,true)==M::Continue);
    CHECK(!conditional(original.plan(&t,true,false,false,17,1700,true,true)));
}

TEST(continuity_chain_missing_copy_then_new_token_and_real_cut) {
    traverse(true,0,true);
    traverse(true,7);
}

TEST(bubble_chain_receipt_depth_both_eyes_and_packing) {
    traverse(false,0,false,false,false,true);
    traverse(true,0,true,false,false,true);
    for (int fault=1;fault<=6;++fault) traverse(true,fault,false,false,false,true);
}

TEST(continuity_chain_rejects_bad_handover) {
    // Full and partial one-original lag, unrelated depth, black screen,
    // bad GPU receipt and an identical silhouette with the wrong range.
    for (int fault=1;fault<=6;++fault) traverse(true,fault);
}

namespace {
// Piecewise affine inverse depth, with a controlled subpixel sampling
// pattern and a small independently animated patch on the right.
SignalGrid still_scene(unsigned n,bool periodic,unsigned period) {
    SignalGrid g;
    const unsigned phase=periodic?n%period:n;
    const float dx=.008f*float((phase*5)%9)-.032f,dy=.007f*float((phase*3)%10)-.03f;
    for(int y=0;y<90;++y)for(int x=0;x<160;++x) {
        const int col=x/16,row=y/10;
        const bool front=(col+row)%2!=0;
        const bool moving=x>=140 && y>=70;
        const float u=float(x%16)+dx,v=float(y%10)+dy;
        const float plane=(front?2.f:1.f)+u*(col%2?.009f:-.008f)+v*(row%2?.011f:-.007f);
        const float q=plane*.002f*(moving?1.f+float(n)*.00005f:1.f);
        const unsigned level=(front?24:5)+(n%2)+(moving?(n/period%2)*3:0);
        g[y*160+x]={level*0x010101u,q};
    }
    return g;
}
struct StillBench {
    SignalHistory h;
    SurfaceMemory m;
    SurfaceHints hints;
    bool sample=false;
    unsigned pace=10;
    StillBench() { m.configure({1,1}); }
    void submit(unsigned n,FollowMode mode,const SignalGrid& g) {
        auto f=corridor_frame(n,3,mode);
        f.regional=f.spatial=true;f.sampled=sample;f.tick=uint64_t(n)*pace;
        h.append(f,g,nullptr,&m,&hints);
    }
    void append(unsigned n,FollowMode mode,int fault=0) {
        auto f=corridor_frame(n,3,mode);
        f.regional=f.spatial=true;f.sampled=sample;f.tick=uint64_t(n)*pace;
        auto g=still_scene(n);
        const auto last=still_scene(n-1);
        switch(fault) {
        case 1:f.stamp-=4;break;
        case 2:++f.picture;break;
        case 3:++f.source.writer;break;
        case 4:++f.source.token;break;
        case 5:++f.generation;break;
        case 6:f.regional=false;break;
        case 7:f.tick+=120;break;
        case 8:g=last;break;
        case 9:g=still_scene(n-8);break;
        case 10:for(int i=0;i<14400;++i)g[i].z=last[i].z;break;
        case 11:for(int i=0;i<4800;++i)if(i%160<40)g[i].z=last[i].z;break;
        case 12:for(auto& p:g)p.rgb=0;break;
        case 13:for(auto& p:g)p.rgb|=0xff000000u;break;
        case 14:g.back().z=std::numeric_limits<float>::quiet_NaN();break;
        case 15:for(int i=0;i<14400;++i)g[i].z=last[(i+1)%14400].z;break;
        case 16:for(int i=0;i<14400;++i)g[i].rgb=last[(i+1)%14400].rgb;break;
        case 17:m.configure({2,0});break;
        case 18:m.configure({2,1});break;
        case 19:++f.source.epoch;break;
        case 20:f.source.flip=true;break;
        case 21:++f.source.resource;break;
        case 22:for(int y=8;y<13;++y)for(int x=38;x<43;++x)g[y*160+x].z*=.8f;break;
        case 23:for(auto& p:g)p.z*=1.0006f;break;
        case 24:for(int i=0;i<14400;++i)g[i].z=last[i].z*(i%2?.99999f:1.00001f);break;
        case 25:for(int i=0;i<14400;++i)g[i].rgb=last[i].rgb;break;
        }
        h.append(f,g,nullptr,&m,&hints);
    }
};
}
TEST(lab_still_bubbles_only_hold_fresh_same_phase_originals) {
    using M=FollowMode;
    auto b=std::make_unique<StillBench>();
    for(unsigned n=1;n<=24;++n)b->append(n,M::Admitted);
    CHECK(b->h.continuous() && b->h.motion().rest==MotionProof::Rest::Ready);
    for(unsigned n=25;n<=72;++n) {
        b->append(n,M::Continue);
        const auto& p=b->h.motion();
        CHECK(p.rest==MotionProof::Rest::Held && p.maintained && p.adjacent && p.period==8);
    }
    for(int fault=1;fault<=25;++fault) {
        auto clone=std::make_unique<StillBench>(*b);
        clone->append(73,M::Continue,fault);
        CHECK(!clone->h.motion().maintained && !clone->h.continuous());
        clone->append(74,M::Continue);
        CHECK(!clone->h.motion().maintained);
    }
    for(auto mode:{M::Map,M::Reconnect,M::Search,M::Watch,M::Reacquire,M::Off}) {
        auto clone=std::make_unique<StillBench>(*b);
        clone->append(73,mode);
        CHECK(clone->h.motion().rest!=MotionProof::Rest::Held);
    }
}
TEST(lab_still_bubbles_no_cold_start_or_bank_transfer) {
    for(unsigned bank:{0u,1u}) {
        auto b=std::make_unique<StillBench>();
        b->m.configure({2,bank});
        for(unsigned n=1;n<=24;++n) {
            b->append(n,(bank? n<=3 : n<=23)?FollowMode::Admitted:FollowMode::Continue);
            CHECK(!b->h.motion().maintained && b->h.motion().rest!=MotionProof::Rest::Held);
        }
    }
}
namespace {
// A track admitted once, then observed privately at rest. The worker has
// a strict spatial reply for the sampled original of each phase cycle.
struct ColdBench : StillBench {
    static ProbeTag tag(unsigned n,unsigned pace=10) {
        auto t=wake_tag();t.picture=n;t.tick=uint64_t(n)*pace;
        return t;
    }
    static bool probed(unsigned n) { return n%8==4; }
    void next(unsigned n,FollowMode mode,int fault=0) { sample=probed(n);append(n,mode,fault); }
    bool ask(unsigned n,uint64_t anchor=1) { return h.request_map(tag(n),anchor); }
    ColdBench(unsigned last=38,unsigned step=10) {
        pace=step;
        for(unsigned n=1;n<=last;++n)next(n,n<=2?FollowMode::Admitted:FollowMode::Watch);
    }
};
}
TEST(lab_cold_rest_needs_a_strict_reply_then_two_current_maps) {
    using M=FollowMode;using Rest=MotionProof::Rest;
    auto b=std::make_unique<ColdBench>();
    // However long, private observation alone never opens the track.
    CHECK(!b->h.motion().maintained && !b->h.mapped(3) && !b->h.continuous());
    auto silent=std::make_unique<ColdBench>(*b);
    for(unsigned n=39;n<=60;++n) {
        silent->next(n,M::Map);
        CHECK(!silent->h.motion().maintained && !silent->h.mapped(3));
    }
    for(unsigned fault=0;fault<15;++fault) {
        auto clone=std::make_unique<ColdBench>(*b);
        auto t=ColdBench::tag(36);
        switch(fault) {
        case 0:++t.picture;break;
        case 1:t.picture-=8;t.tick-=80;break;
        case 2:++t.resource;break;
        case 3:++t.token;break;
        case 4:++t.epoch;break;
        case 5:++t.generation;break;
        case 6:++t.view;break;
        case 7:++t.width;break;
        case 8:++t.dh;break;
        case 9:t.dark=1;break;
        case 10:t.flip=1;break;
        case 11:t.reversed=0;break;
        case 12:t.tick+=17;break;
        case 13:t.state=uint32_t(GeometryState::Validated);break;
        case 14:t.evidence=uint32_t(GeometryEvidence::Global);break;
        }
        CHECK_MSG(!clone->h.request_map(t,1) && !clone->h.mapped(3),"reply %u",fault);
    }
    CHECK(!b->ask(36,0) && !b->ask(36,36));
    CHECK(b->ask(36) && b->h.mapped(3) && !b->h.mapped(4) && !b->h.continuous());
    CHECK(!b->h.motion().maintained);
    auto cancelled=std::make_unique<ColdBench>(*b);
    cancelled->h.cancel_request();
    CHECK(!cancelled->h.mapped(3));
    // Originals already in flight remain private and cannot count as a Map.
    b->next(39,M::Watch);
    CHECK(!b->h.motion().maintained && b->h.mapped(3));
    b->next(40,M::Map);
    CHECK(!b->h.motion().maintained && b->h.mapped(3));
    // A reply without motion permission reaches this chain all the same.
    auto paced=std::make_unique<ColdBench>();
    CHECK(paced->h.request_map(ColdBench::tag(36),1,SurveyReply::Still) && paced->h.mapped(3));
    paced->h.cancel_motion();
    CHECK(paced->h.mapped(3));
    auto expired=std::make_unique<ColdBench>(*b);
    for(unsigned n=41;n<=100;++n) {
        b->next(n,M::Map);
        const auto& p=b->h.motion();
        CHECK_MSG(p.maintained && p.rest==Rest::Held && p.period==8 && b->h.mapped(3) && !b->h.continuous(),
                  "cold %u stage %u phase %u",n,unsigned(p.rest),unsigned(p.phase));
        if(n%8==6)CHECK(b->ask(n-2));
        // The last reply covers 400 ms, whatever the chain itself says.
        expired->next(n,M::Map);
        CHECK_MSG(expired->h.motion().maintained==(n<=76),"expiry %u",n);
    }
    CHECK(!expired->h.mapped(3));
    // Quiet answers cannot open the track. They bridge the phases the
    // survey cannot judge, up to 1800 ms after the strict one at 1440 ms.
    auto quiet=std::make_unique<ColdBench>(38,40);
    const auto bridge=[&](unsigned n){return quiet->h.request_map(ColdBench::tag(n,40),1,SurveyReply::Quiet);};
    CHECK(!bridge(36) && !quiet->h.mapped(3));
    CHECK(quiet->h.request_map(ColdBench::tag(36,40),1,SurveyReply::Still));
    for(unsigned n=39;n<=100;++n) {
        quiet->next(n,M::Map);
        CHECK_MSG(quiet->h.motion().maintained==(n>=40 && n<=81),"quiet %u rest %u phase %u cold %u cells %u cloud %u result %u",n,unsigned(quiet->h.motion().rest),unsigned(quiet->h.motion().phase),unsigned(quiet->h.motion().cold),quiet->h.motion().rest_cells,unsigned(quiet->h.motion().cloud.result),unsigned(quiet->h.motion().result));
        if(n%8==6)bridge(n-2);
    }
}
TEST(lab_cold_rest_refuses_stale_shifted_frozen_or_foreign_originals) {
    using M=FollowMode;
    auto b=std::make_unique<ColdBench>();
    CHECK(b->ask(36));
    for(unsigned n=39;n<=42;++n) {
        for(int fault=1;fault<=25;++fault) {
            auto clone=std::make_unique<ColdBench>(*b);
            clone->next(n,M::Map,fault);
            CHECK_MSG(!clone->h.motion().maintained && !clone->h.mapped(3),"cold %u fault %d",n,fault);
            // One intact successor cannot repair the broken chain.
            for(unsigned k=1;k<=2;++k) {
                clone->next(n+k,M::Map);
                CHECK_MSG(!clone->h.motion().maintained,"cold %u after %d",n+k,fault);
            }
        }
        b->next(n,M::Map);
        CHECK(b->h.motion().maintained==(n>39));
    }
}
TEST(lab_cold_rest_needs_a_learned_phase_the_bank_and_a_prior_admission) {
    using M=FollowMode;
    auto early=std::make_unique<ColdBench>(14);
    CHECK(!early->ask(12) && !early->h.mapped(3));
    auto reference=std::make_unique<ColdBench>(0);
    reference->m.configure({2,0});
    for(unsigned n=1;n<=38;++n)reference->next(n,n<=2?M::Admitted:M::Watch);
    CHECK(!reference->ask(36) && !reference->h.mapped(3));
    auto foreign=std::make_unique<ColdBench>(0);
    for(unsigned n=1;n<=38;++n)foreign->next(n,M::Watch);
    CHECK(!foreign->ask(36) && !foreign->h.mapped(3));
    // The whole picture loops. New stamps cannot make it a live view.
    auto loop=std::make_unique<ColdBench>(0);
    for(unsigned n=1;n<=38;++n) {
        loop->sample=ColdBench::probed(n);
        loop->submit(n,n<=2?M::Admitted:M::Watch,still_scene(n%8));
    }
    CHECK(!loop->ask(36) && !loop->h.mapped(3));
}
TEST(lab_cycle_three_echoes_are_per_history_and_do_not_survive_reset) {
    using M=FollowMode;
    auto short_run=std::make_unique<StillBench>();
    auto long_run=std::make_unique<StillBench>();
    for(unsigned n=1;n<=68;++n) {
        const auto mode=n<=56?M::Admitted:M::Continue;
        short_run->submit(n,mode,still_scene(n,true,4));
        long_run->submit(n,mode,still_scene(n,true,16));
        for(unsigned period:{4u,16u}) {
            const auto& p=(period==4?short_run:long_run)->h.motion();
            // The first observation has no adjacent pair. The ring starts at 2.
            if(n<3*period+2)CHECK(!p.predicted);
            else CHECK_MSG(p.predicted==0x7ff && p.period==period,
                           "cycle %u picture %u phase %u mask %x",period,n,unsigned(p.phase),p.predicted);
            if(mode==M::Continue)CHECK(p.maintained && p.rest==MotionProof::Rest::Held);
        }
    }
    long_run->h.reset();
    long_run->submit(69,M::Continue,still_scene(69,true,16));
    CHECK(!long_run->h.motion().predicted && !long_run->h.motion().maintained);
    for(unsigned n=70;n<=100;++n) {
        long_run->submit(n,M::Admitted,still_scene(n,true,16));
        CHECK(!long_run->h.motion().predicted);
    }
}
TEST(lab_cycle_dense_novelty_is_joint_and_counts_distinct_bubbles) {
    using M=FollowMode;
    using Phase=MotionProof::Phase;
    auto base=std::make_unique<StillBench>();
    // Hide every colour change at the centre, leaving one joint sample
    // off centre in each of the 16 animated bubbles.
    for(unsigned n=1;n<=40;++n) {
        auto g=still_scene(n);
        if(n/8%2)for(int y=70;y<90;++y)for(int x=140;x<160;++x)
            if(x%5!=1 || y%5!=1)g[y*160+x].rgb-=0x030303u;
        base->submit(n,M::Admitted,g);
    }
    CHECK(base->h.motion().joint_cells==16 && base->h.motion().predicted==0x7ff);
    for(unsigned scenario=0;scenario<5;++scenario) {
        auto trial=std::make_unique<StillBench>(*base);
        auto g=still_scene(41);
        const auto same_phase=still_scene(33);
        for(int y=70;y<90;++y)for(int x=140;x<160;++x) {
            const int i=y*160+x;
            if(scenario==1 && (y>=75 || x>=150))g[i].rgb=same_phase[i].rgb;
            if(scenario==2 && (y>=75 || x>=145))g[i].z=same_phase[i].z;
        }
        if(scenario==3)g=same_phase;
        if(scenario==4)g.front().z*=1.00001f;
        trial->submit(41,M::Continue,g);
        const auto& p=trial->h.motion();
        CHECK(p.maintained==(scenario==0));
        if(!scenario)CHECK(p.rest==MotionProof::Rest::Held && p.fresh_cells==16 && p.joint_cells==16);
        else CHECK(p.rest==MotionProof::Rest::Phase && !p.predicted && !p.prediction_used);
        if(scenario==1)CHECK(p.joint_cells==2 && p.phase==Phase::Colour);
        if(scenario==2)CHECK(p.fresh_cells==1 && p.phase==Phase::Depth);
        if(scenario==3)CHECK(p.phase==Phase::Loop);
        if(scenario==4)CHECK(p.phase==Phase::Changed);
    }
}
TEST(lab_cycle_only_substitutes_for_local_plane_ratio) {
    using M=FollowMode;
    auto b=std::make_unique<StillBench>();
    unsigned used=0;
    for(unsigned n=1;n<=64;++n) {
        auto g=still_scene(n);
        cyclic_strip(g,n);
        b->submit(n,n<=40?M::Admitted:M::Continue,g);
        const auto& p=b->h.motion();
        if(n<=40)continue;
        CHECK_MSG(p.rest==MotionProof::Rest::Held && p.maintained,"frame %u stage %u",n,unsigned(p.rest));
        CHECK(!(p.prediction_used&~1u));
        if(p.prediction_used)++used;
    }
    CHECK(used>0);
    auto frozen=still_scene(65);
    const auto previous=still_scene(64);
    for(int y=0;y<5;++y)for(int x=0;x<5;++x)frozen[y*160+x].z=previous[y*160+x].z;
    b->submit(65,M::Continue,frozen);
    CHECK(!b->h.motion().maintained && !b->h.continuous());
}
