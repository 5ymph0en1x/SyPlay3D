#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include "apps/learned_memory.h"
#include "check.h"
#include "core/capture.h"
#include "core/paths.h"
#include "relief/embedded_hud.h"
#include "relief/hud_route.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

// Two-pixel strokes, at non-aligned sizes so the last tile is partial.
FrameData label(int x0, int y0, int background, bool dark=false, bool reversed=true,
                int w=641, int h=361) {
    FrameData f;
    f.width=w;
    f.height=h;
    f.depth_width=w/2;
    f.depth_height=h/2;
    f.layout={reversed};
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const int col=x-x0, j=y-y0, i=col%16;
        const bool ink=col>=0 && col<96 && i<10 && j>=0 && j<14 &&
                       (i<2 || i>=8 || j<2 || j>=12 || j==6 || j==7);
        const uint8_t c=ink ? (dark?12:246) : uint8_t(background);
        f.rgba.insert(f.rgba.end(),{c,c,c,255});
    }
    for (int y=0;y<h/2;++y) for (int x=0;x<w/2;++x) {
        const float q=x>w/2-34 && x<w/2-25 ? .075f : .002f;
        f.depth.push_back(reversed ? q : 1-q);
    }
    return f;
}

int marked(const EmbeddedHud& hud) {
    const auto scene=grab(hud.scene().tex.Get());
    int total=0;
    for (size_t i=3;i<scene.px.size();i+=4) total+=scene.px[i]!=0;
    return total;
}

// The private capture is optional and is never part of a distribution.
// Only known background regions are scored. A future detector may find
// additional interface pixels elsewhere in the image.
void replay_planet() {
    FrameData f;
    std::string err;
    const auto path=captures()/"Planet Crafter"/"capture_20261213_184629_299.sj3d";
    if (!load_frame(path,f,err) || f.width!=2560 || f.height!=1440 ||
        !f.clean.empty() || !f.layer.empty()) {
        CHECK_MSG(false,"unexpected Planet Crafter capture: %s",err.c_str());
        return;
    }
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    const auto t=upload_frame(g.device.Get(),f);
    hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),f.layout.reversed,1);
    const auto image=grab(hud.scene().tex.Get());
    const auto background=[&](int left,int top,int right,int bottom) {
        int extra=0;
        for (int y=top;y<bottom;++y) for (int x=left;x<right;++x) {
            const auto offset=4*(y*f.width+x);
            extra+=image.px[offset+3]!=0 || !std::equal(image.px.begin()+offset,
                image.px.begin()+offset+3,f.rgba.begin()+offset);
        }
        CHECK_MSG(!extra,"region %d,%d: %d false detections",left,top,extra);
    };
    background(1024,1136,1856,1328);
    background(1904,136,2464,248);
    background(2048,544,2560,880);
}
// Coordinates belong to the regression fixtures only. The detector
// receives neither a game identifier nor any fixed screen rectangles.
void replay_star() {
    const auto& g=gpu();
    int number=0;
    for (const char* file:{"capture_20261214_002331_064.sj3d","capture_20261214_002646_769.sj3d"}) {
        ++number;
        FrameData f;
        std::string err;
        if (!load_frame(captures()/"StarRuptureGameSteam-Win64-Shipping"/file,f,err) ||
            f.width!=2560 || f.height!=1440 || !f.layer.empty() || !f.clean.empty()) {
            CHECK_MSG(false,"unexpected StarRupture capture: %s",err.c_str());
            return;
        }
        EmbeddedHud hud(g.device.Get(),shaders());
        const auto t=upload_frame(g.device.Get(),f);
        hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),f.layout.reversed,1);
        const auto im=grab(hud.scene().tex.Get());
        const auto hits=[&](int left,int top,int right,int bottom) {
            int n=0;
            for (int y=top;y<bottom;++y) for (int x=left;x<right;++x)
                n+=im.px[4*(y*f.width+x)+3]!=0;
            return n;
        };
        const int commands=hits(2142,1004,2500,1186),counter=hits(2368,1254,2480,1310);
        const int gauges=hits(257,1226,488,1336),energy=hits(1124,1044,1436,1110);
        const int centre=hits(1210,650,1350,790);
        std::printf("    StarRupture %d: commands %d, counter %d, gauges %d, centre %d, energy %d\n",
                    number,commands,counter,gauges,centre,energy);
        const int buttons=hits(2142,1004,2179,1186);
        CHECK(buttons>3800 && buttons<5200 && commands-buttons>5900 && commands-buttons<8000);
        CHECK(counter>900 && counter<1500);
        CHECK(gauges>=6500 && gauges<9000 && centre==128);
        CHECK(number==1 ? energy==0 : energy>1400);
        CHECK(!hits(0,0,2560,640) && !hits(0,800,1100,1192) && !hits(1400,530,2140,1004));
        // A mask covering only opaque white cores still leaves readable
        // copies in the displaced background. Check the reconstructed
        // legend, including its partially transparent edges.
        int remaining=0,original=0;
        for (int y=1004;y<1186;++y) for (int x=2180;x<2500;++x) {
            const auto o=4*(y*f.width+x);
            const auto white=[&](const auto& pixels) {
                return std::min({pixels[o],pixels[o+1],pixels[o+2]})>=231;
            };
            original+=white(f.rgba);
            remaining+=white(im.px);
        }
        std::printf("    white pixels in text area before / after removal: %d / %d\n",original,remaining);
        CHECK(original>3000 && remaining*20<original);
        // Move everything, including the interface, by two pixels per
        // frame. The new stationary-only path must not grab world detail.
        CHECK(hud.sample(g.ctx.Get()).has_value());
        CHECK(hud.stationary_sample()==0);
        if (f.depth_width==f.width && f.depth_height==f.height) {
            unsigned extra=0;
            for (unsigned step=1;step<=5;++step) {
                for (unsigned y=0;y<f.height;++y) {
                    const size_t p=y*f.width;
                    std::memmove(f.rgba.data()+4*p,f.rgba.data()+4*(p+2),4*(f.width-2));
                    std::memmove(f.depth.data()+p,f.depth.data()+p+2,sizeof(float)*(f.width-2));
                }
                const auto shifted=upload_frame(g.device.Get(),f);
                hud.separate(g.ctx.Get(),shifted.color.srv.Get(),shifted.depth.srv.Get(),
                             f.layout.reversed,step+1);
                grab(hud.scene().tex.Get());
                CHECK(hud.sample(g.ctx.Get()).has_value());
                extra+=hud.stationary_sample();
            }
            std::printf("    StarRupture %d moving overlay: %u stationary pixels\n",number,extra);
            CHECK(extra==0);
        }
    }
}
const auto replay_enabled=[] {
    if (std::getenv("SJ3D_STAR_REPLAY")) Register("embedded_hud_star_replay",replay_star);
    if (std::getenv("SJ3D_PLANET_REPLAY")) Register("embedded_hud_planet_replay",replay_planet);
    return true;
}();

}  // namespace

TEST(embedded_hud_reads_the_corner_before_projection) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    ReliefRenderer renderer(g.device.Get(),shaders());
    for (bool dark : {false,true}) {
        const uint8_t bg=dark?223:32;
        const auto f=label(549,17,bg,dark,!dark);
        const auto t=upload_frame(g.device.Get(),f);
        auto* clean=hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),!dark,1);
        const auto scene=grab(hud.scene().tex.Get());
        int missed=0,extra=0,ink=0,ghosts=0;
        for (size_t i=0;i<f.rgba.size();i+=4) {
            const bool actual=f.rgba[i]!=bg, found=scene.px[i+3]!=0;
            ink+=actual;
            missed+=actual && !found;
            extra+=found && !actual;
            ghosts+=scene.px[i]!=bg;
        }
        CHECK_MSG(ink>400 && missed==0 && !extra && !ghosts,
                  "ink %d, missed %d, extra %d, ghosts %d",ink,missed,extra,ghosts);
        CHECK(hud.sample(g.ctx.Get())==UINT(ink));
        renderer.render(g.ctx.Get(),clean,t.depth.srv.Get(),f.layout,{});
        hud.restore(g.ctx.Get(),t.color.srv.Get(),renderer);
        const Image expected{f.width,f.height,f.rgba};
        for (int eye : {0,1}) CHECK(worst(grab(renderer.eye(eye).tex.Get()),expected)<=1);
    }
}

TEST(embedded_hud_does_not_flatten_stripes_or_a_depth_silhouette) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    for (int pattern=0;pattern<8;++pattern) {
        auto f=label(549,17,32);
        f.depth_width=f.width;
        f.depth_height=f.height;
        f.depth.resize(size_t(f.width)*f.height);
        for (unsigned y=0;y<f.height;++y) for (unsigned x=0;x<f.width;++x) {
            const auto i=y*f.width+x;
            bool bright=pattern%4==0 ? x%12<2 : pattern%4==1 ? (x+y)%11<2 :
                        pattern%4==2 ? (x/2+y/2)%2 : f.rgba[i*4]>200;
            f.depth[i]=bright && pattern%4==3 ? .5f : .01f;
            for (int c=0;c<3;++c) f.rgba[i*4+c]=bright?(pattern<4?245:255):32;
        }
        const auto t=upload_frame(g.device.Get(),f);
        hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,pattern+1);
        const int false_positives=marked(hud);
        CHECK_MSG(!false_positives,"pattern %d, marked %d",pattern,false_positives);
    }
}

TEST(embedded_hud_tracks_current_text_only) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    const auto submit=[&](FrameData f, uint64_t id) {
        const auto t=upload_frame(g.device.Get(),f);
        hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,id);
        return marked(hud);
    };
    // Inside the scene, static lettering alone is insufficient. A repaint
    // of the same captured frame must not count as additional evidence.
    CHECK(submit(label(265,161,32),1)==0);
    CHECK(submit(label(265,161,32),2)==0);
    CHECK(submit(label(265,161,75),3)==0);
    CHECK(submit(label(265,161,75),3)==0);
    CHECK(submit(label(265,161,40),4)>400);
    CHECK(submit(label(-200,161,32),5)==0);
    CHECK(submit(label(265,161,32),6)==0);
    CHECK(submit(label(265,161,70),7)==0);
    hud.reset();
    CHECK(submit(label(265,161,32),8)==0);
    CHECK(submit(label(13,17,32),9)>400);
    CHECK(submit(label(-200,161,32),10)==0);
    CHECK(submit(label(13,17,32,false,true,479,271),11)>400);
    CHECK(hud.separate(g.ctx.Get(),nullptr,nullptr,false,12)==nullptr);
}

TEST(embedded_hud_weak_peripheral_text_needs_real_motion) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    const auto submit=[&](int bg, int y, uint64_t id, uint8_t tone=193) {
        auto f=label(17,y,bg);
        for (size_t i=0;i<f.rgba.size();i+=4)
            if (f.rgba[i]==246) f.rgba[i]=f.rgba[i+1]=f.rgba[i+2]=tone;
        const auto t=upload_frame(g.device.Get(),f);
        hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,id);
        return marked(hud);
    };
    CHECK(!submit(32,17,1));
    CHECK(!submit(75,21,2));  // same low five index bits, different rows
    CHECK(!submit(32,17,3));
    CHECK(!submit(75,17,4));
    CHECK(!submit(75,17,4));
    CHECK(submit(32,17,5)>200);
    CHECK(!submit(80,21,6));
    hud.reset();
    CHECK(!submit(32,17,7,180));
    CHECK(!submit(52,17,8,200));
    CHECK(!submit(32,17,9,180));  // a global brightness shift, not UI
}

TEST(embedded_hud_leaves_the_background_between_strokes) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    // A broad bright surface next to lettering used to be cut into tiles.
    auto f=label(17,17,32);
    for (unsigned y=32;y<72;++y) for (unsigned x=16;x<120;++x) {
        auto i=4*(y*f.width+x);
        f.rgba[i]=115; f.rgba[i+1]=175; f.rgba[i+2]=230;
    }
    const auto t=upload_frame(g.device.Get(),f);
    hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,1);
    const auto scene=grab(hud.scene().tex.Get());
    int extra=0, protected_ink=0;
    for (size_t i=0;i<f.rgba.size();i+=4) if (scene.px[i+3]) {
        extra+=f.rgba[i]!=246;
        protected_ink+=f.rgba[i]==246;
    }
    CHECK_MSG(!extra && protected_ink>300,"extra %d, ink %d",extra,protected_ink);
}

TEST(embedded_hud_coloured_gauge_and_centred_cross) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    auto f=label(-200,17,32);
    std::fill(f.depth.begin(),f.depth.end(),.01f);
    for (int y=0;y<361;++y) for (int x=0;x<641;++x) {
        const int dx=std::abs(x-320),dy=std::abs(y-180);
        const bool cross=(dx<2 && dy<=7) || (dy<2 && dx<=7);
        const bool gauge=x>=40 && x<184 && y>=320 && y<330;
        if (cross || gauge) {
            const auto i=(y*641+x)*4;
            f.rgba[i]=60;
            f.rgba[i+1]=230;
            f.rgba[i+2]=168;
        }
    }
    const auto t=upload_frame(g.device.Get(),f);
    hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,1);
    const auto scene=grab(hud.scene().tex.Get());
    int mistakes=0;
    for (size_t i=0;i<f.rgba.size();i+=4)
        mistakes+=((scene.px[i+3]!=0)!=(f.rgba[i+1]==230)) || scene.px[i+1]!=32;
    CHECK_MSG(!mistakes,"%d missed or extra pixels",mistakes);
}

// Mid-tone coloured letters have neither a strong light/dark seed nor a
// white/cyan core. Their only cue is screen stability during a local pan.
namespace {
FrameData scrolling_label(int step, int dx, bool relief=false) {
    auto f = label(145+dx,137,32);
    f.depth_width=f.width;
    f.depth_height=f.height;
    f.depth.assign(size_t(f.width)*f.height,.003f);
    for (unsigned y=0;y<f.height;++y) for (unsigned x=0;x<f.width;++x) {
        const auto n=y*f.width+x;
        auto* pixel=f.rgba.data()+4*n;
        if (pixel[0]==246) {
            pixel[0]=165; pixel[1]=115; pixel[2]=152;
            if (relief) f.depth[n]=.35f;
        } else {
            unsigned seed=n+step*2;
            seed=(seed^(seed>>16))*0x7feb352du;
            seed=(seed^(seed>>15))*0x846ca68bu;
            for (int k=0;k<3;++k) pixel[k]=uint8_t(26+((seed>>(8*k))&63));
        }
    }
    return f;
}
unsigned observe_label(EmbeddedHud& hud,const FrameData& f,uint64_t id) {
    const auto& g=gpu();
    const auto t=upload_frame(g.device.Get(),f);
    hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,id);
    const auto scene=grab(hud.scene().tex.Get());
    unsigned extra=0,total=0;
    for (size_t i=0;i<scene.px.size();i+=4) if (scene.px[i+3]) {
        ++total;
        extra+=f.rgba[i]!=165;
    }
    CHECK(extra==0);
    CHECK(hud.sample(g.ctx.Get())==total);
    CHECK(hud.stationary_sample()==total);
    return total;
}
}  // namespace

TEST(embedded_hud_stationary_pixels_require_motion_then_release_immediately) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<5;++i) CHECK(!observe_label(hud,scrolling_label(0,0),++id));
    CHECK(!observe_label(hud,scrolling_label(1,0),++id));
    const auto second=scrolling_label(2,0);
    CHECK(!observe_label(hud,second,++id));
    const auto& g=gpu();
    const auto t=upload_frame(g.device.Get(),second);
    for (int i=0;i<6;++i) hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,id);
    CHECK(marked(hud)==0);
    for (int i=3;i<7;++i) observe_label(hud,scrolling_label(i,0),++id);
    const auto anchored=observe_label(hud,scrolling_label(7,0),++id);
    std::printf("    fixed over a pan: %u stationary pixels\n",anchored);
    CHECK(anchored>150);
    CHECK(observe_label(hud,scrolling_label(7,0),++id)==anchored);
    CHECK(!observe_label(hud,scrolling_label(8,-400),++id));
    hud.reset();
    CHECK(!observe_label(hud,scrolling_label(9,0),++id));
}

TEST(embedded_hud_stationary_rejects_world_text_depth_edges_and_exposure) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<7;++i) CHECK(!observe_label(hud,scrolling_label(i,-2*i),++id));
    hud.reset();
    for (int i=0;i<7;++i) CHECK(!observe_label(hud,scrolling_label(i,0,true),++id));
    hud.reset();
    for (int i=0;i<7;++i) {
        auto f=scrolling_label(0,0);
        const uint8_t level=i%2 ? 80 : 30;
        for (size_t p=0;p<f.rgba.size();p+=4) if (f.rgba[p]!=165)
            f.rgba[p]=f.rgba[p+1]=f.rgba[p+2]=level;
        CHECK(!observe_label(hud,f,++id));
    }
}

// A cutscene, a menu or a lost depth: the picture is flat for a while. The
// detector keeps looking, and keeps what it knows.
namespace {
void observe_flat(EmbeddedHud& hud,const FrameData& f,uint64_t id) {
    const auto& g=gpu();
    const auto t=upload_frame(g.device.Get(),f);
    hud.observe(g.ctx.Get(),t.color.srv.Get(),id);
}
}  // namespace

TEST(embedded_hud_keeps_its_evidence_through_flat_pictures) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    uint64_t id=0;
    unsigned known=0;
    for (int i=0;i<8;++i) known=observe_label(hud,scrolling_label(i,0),++id);
    CHECK(known>150);
    for (int i=8;i<11;++i) observe_flat(hud,scrolling_label(i,0),++id);
    const auto back=observe_label(hud,scrolling_label(11,0),++id);
    CHECK_MSG(back>150,"%u of %u pixels after three flat pictures",back,known);
}

TEST(embedded_hud_learns_while_flat_but_removes_nothing) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    ReliefRenderer renderer(g.device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<8;++i) observe_flat(hud,scrolling_label(i,0),++id);
    CHECK(!hud.sample(g.ctx.Get()).has_value());
    // Nothing to put back over the eyes of a flat picture.
    const auto flat=label(-200,17,90), other=label(-200,17,180);
    const auto t=upload_frame(g.device.Get(),flat), u=upload_frame(g.device.Get(),other);
    renderer.render(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),flat.layout,{});
    const auto before=grab(renderer.eye(0).tex.Get());
    hud.restore(g.ctx.Get(),u.color.srv.Get(),renderer);
    CHECK(grab(renderer.eye(0).tex.Get()).px==before.px);
    // The strokes were followed all along: protected with the first depth.
    CHECK(observe_label(hud,scrolling_label(8,0),++id)>150);
}

TEST(embedded_hud_changes_seen_while_flat_release_the_ink) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<8;++i) observe_label(hud,scrolling_label(i,0),++id);
    observe_flat(hud,scrolling_label(8,-400),++id);
    CHECK(!observe_label(hud,scrolling_label(9,0),++id));
}

// The surest sign of an interface: its colour stays while the surface behind
// it comes nearer or goes away. It also holds for solid shapes.
namespace {
struct Solid {
    FrameData f;
    std::vector<uint8_t> truth;     // 1 where the interface was drawn
};
// far: the distance of the scene at this step. Everything else moves with it.
Solid solids(int step, float depth, bool gauge=true, bool icon=true, bool ring=true) {
    Solid s;
    s.f=label(-200,17,32);
    auto& f=s.f;
    f.depth_width=f.width;
    f.depth_height=f.height;
    f.depth.assign(size_t(f.width)*f.height,depth);
    s.truth.assign(f.depth.size(),0);
    for (int y=0;y<int(f.height);++y) for (int x=0;x<int(f.width);++x) {
        const auto n=size_t(y)*f.width+x;
        auto* p=f.rgba.data()+4*n;
        unsigned seed=unsigned((y/3)*911+(x+step*7)/3)*0x7feb352du;
        seed=(seed^(seed>>15))*0x846ca68bu;
        for (int k=0;k<3;++k) p[k]=uint8_t(26+((seed>>(8*k))&63));
        const auto ink=[&](int r,int g,int b) { p[0]=uint8_t(r); p[1]=uint8_t(g); p[2]=uint8_t(b); s.truth[n]=1; };
        if (gauge && x>=60 && x<204 && y>=320 && y<334) ink(236,44,32);
        if (icon && x>=20 && x<60 && y>=260 && y<300) {
            // A black tile with a teal flask: its inside is as dark as a wall.
            const int dx=std::abs(x-40),dy=y-260;
            if (dx>=18 || dy<2 || dy>=38) ink(150,150,150);
            else if (dx<8 && dy>8 && dy<32) ink(40,170+dy,160);
            else ink(6,6,6);
        }
        const float r=std::sqrt(float((x-320)*(x-320)+(y-180)*(y-180)));
        if (ring && r>=5 && r<7) ink(240,240,240);
    }
    return s;
}
struct Score { unsigned ink=0,found=0,stray=0,fringe=0; };
Score feed(EmbeddedHud& hud,const Solid& s,uint64_t id) {
    const auto& g=gpu();
    const auto t=upload_frame(g.device.Get(),s.f);
    hud.separate(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,id);
    const auto scene=grab(hud.scene().tex.Get());
    const int w=int(s.f.width),h=int(s.f.height);
    Score r;
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const auto n=size_t(y)*w+x;
        const bool hit=scene.px[4*n+3]!=0;
        r.ink+=s.truth[n];
        if (!hit) continue;
        if (s.truth[n]) { ++r.found; continue; }
        bool close=false;
        for (int j=-2;j<=2 && !close;++j) for (int i=-2;i<=2 && !close;++i) {
            const int u=x+i,v=y+j;
            close=u>=0 && v>=0 && u<w && v<h && s.truth[size_t(v)*w+u];
        }
        ++(close?r.fringe:r.stray);
    }
    return r;
}
}  // namespace

TEST(embedded_hud_solid_shapes_stay_when_the_depth_behind_changes) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    // The ring sits where a walk makes detail grow in place: it takes longer.
    const float depths[]{.010f,.012f,.015f,.019f,.016f,.013f,.010f,.013f,.016f};
    uint64_t id=0;
    Score s;
    for (int i=0;i<9;++i) {
        const auto picture=solids(i,depths[i]);
        s=feed(hud,picture,++id);
        std::printf("    step %d: %u of %u, %u far away\n",i,s.found,s.ink,s.stray);
        // The older detectors may know a long gauge at once. An icon and a
        // ring need the new evidence: none of it before the third change.
        if (i<3) CHECK(s.found*2<s.ink);
        CHECK(!s.stray);
    }
    CHECK(s.found*100>=s.ink*95);
    // Still there when nothing moves any more.
    CHECK(feed(hud,solids(8,depths[8]),++id).found*100>=s.ink*95);
    // The same colours elsewhere, or gone: released at once.
    const auto gone=feed(hud,solids(9,.013f,false,false,false),++id);
    CHECK(!gone.stray);
}

TEST(embedded_hud_solid_ignores_a_plain_wall_and_black_bars) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    for (int level : {24,96,220}) {
        hud.reset();
        for (int i=0;i<14;++i) {
            auto s=solids(i,.004f*float(std::pow(1.2,i)),false,false,false);
            for (int y=0;y<361;++y) for (int x=0;x<641;++x) {
                auto* p=s.f.rgba.data()+4*(y*641+x);
                // Its sides go away as it comes nearer.
                if (std::abs(x-320)<50*std::pow(1.2,i)) p[0]=p[1]=p[2]=uint8_t(level);
                if (y<40 || y>=320) p[0]=p[1]=p[2]=0;
            }
            const auto r=feed(hud,s,uint64_t(i+1));
            CHECK_MSG(!r.stray,"wall %d, step %d: %u",level,i,r.stray);
        }
    }
}

TEST(embedded_hud_solid_ignores_the_weapon) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    for (int i=0;i<14;++i) {
        auto s=solids(i,.004f*float(std::pow(1.2,i)),false,false,false);
        for (int y=220;y<361;++y) for (int x=380;x<560;++x) {
            const auto n=size_t(y)*641+x;
            for (int k=0;k<3;++k) s.f.rgba[4*n+k]=uint8_t((x/9+y/7)%2?150:60);
            s.f.depth[n]=.4f;
        }
        const auto r=feed(hud,s,uint64_t(i+1));
        CHECK_MSG(!r.stray,"step %d: %u",i,r.stray);
    }
}

// The jitter of temporal antialiasing: the colour is steady, the depth of a
// contour hesitates between two surfaces.
TEST(embedded_hud_solid_ignores_a_trembling_contour) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    for (int i=0;i<20;++i) {
        auto s=solids(0,.004f,false,false,false);
        for (int y=0;y<361;++y) for (int x=0;x<641;++x) {
            const auto n=size_t(y)*641+x;
            const bool post=(x/40)%3==1;
            for (int k=0;k<3;++k) s.f.rgba[4*n+k]=post?180:40;
            s.f.depth[n]=((x+i%2)/40)%3==1 ? .05f : .004f;
        }
        const auto r=feed(hud,s,uint64_t(i+1));
        CHECK_MSG(!r.stray,"step %d: %u",i,r.stray);
    }
}

TEST(embedded_hud_solid_ignores_a_walk_towards_detail) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    unsigned most=0;
    for (int i=0;i<16;++i) {
        const float zoom=float(std::pow(1.04,i));
        auto s=solids(0,.004f*zoom,false,false,false);
        for (int y=0;y<361;++y) for (int x=0;x<641;++x) {
            const int u=int(std::floor((x-320)/zoom/5)),v=int(std::floor((y-180)/zoom/5));
            unsigned seed=unsigned(v*911+u)*0x7feb352du;
            seed=(seed^(seed>>15))*0x846ca68bu;
            for (int k=0;k<3;++k) s.f.rgba[4*(y*641+x)+k]=uint8_t(20+((seed>>(8*k))&127));
        }
        most=std::max(most,feed(hud,s,uint64_t(i+1)).stray);
    }
    std::printf("    walk: %u pixels at worst\n",most);
    CHECK(most<46);     // 0.02 % of the picture
}

TEST(embedded_hud_solid_rebuilds_the_scene_under_a_bar) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    const float depths[]{.010f,.012f,.015f,.019f,.016f,.013f};
    for (int i=0;i<6;++i) feed(hud,solids(i,depths[i]),uint64_t(i+1));
    const auto scene=grab(hud.scene().tex.Get());
    int red=0;
    for (int y=316;y<338;++y) for (int x=56;x<208;++x) red+=scene.at(x,y)[0]>120;
    CHECK_MSG(!red,"%d red pixels left in the scene",red);
    CHECK(hud.sample(g.ctx.Get()).has_value());
}

// The map: a counter changes, a line of text appears, where an interface was
// seen before.
namespace {
Solid counter(int step, float depth, int glyph) {
    auto s=solids(step,depth,false,false,false);
    // Seven segments, two pixels wide, in an orange no older detector seeds.
    static const uint8_t shapes[]{0x77,0x24,0x5d,0x6d,0x2e,0x6b};
    for (int digit=0;digit<3;++digit) {
        const int x0=440+18*digit,y0=250,on=shapes[(glyph+digit)%6];
        const auto box=[&](int x,int y,int w,int h) {
            for (int v=y;v<y+h;++v) for (int u=x;u<x+w;++u) {
                const auto n=size_t(v)*s.f.width+u;
                s.f.rgba[4*n]=232; s.f.rgba[4*n+1]=150; s.f.rgba[4*n+2]=58;
                s.truth[n]=1;
            }
        };
        if (on&1) box(x0,y0,12,2);
        if (on&2) box(x0,y0,2,9);
        if (on&4) box(x0+10,y0,2,9);
        if (on&8) box(x0,y0+8,12,2);
        if (on&16) box(x0,y0+8,2,10);
        if (on&32) box(x0+10,y0+8,2,10);
        if (on&64) box(x0,y0+16,12,2);
    }
    return s;
}
float swing(int i) { return i&1 ? .014f : .010f; }
HudMap taken(EmbeddedHud& hud) {
    const auto& g=gpu();
    for (int i=0;i<2000;++i) {
        if (auto m=hud.take_map(g.ctx.Get())) return *m;
        Sleep(1);
    }
    CHECK_MSG(false,"the map never came back");
    return {};
}
}  // namespace

TEST(embedded_hud_map_protects_a_new_digit_at_once) {
    EmbeddedHud hud(gpu().device.Get(),shaders()), naive(gpu().device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<12;++i) feed(hud,counter(i,swing(i),0),++id);
    const auto next=counter(12,swing(12),3);
    const auto known=feed(hud,next,++id), fresh=feed(naive,next,1);
    std::printf("    new digits: %u of %u with the map, %u without\n",known.found,known.ink,fresh.found);
    CHECK(known.found*10>=known.ink*9);
    CHECK(!known.stray);
    CHECK(fresh.found*5<fresh.ink);
}

TEST(embedded_hud_map_never_protects_plain_scenery) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    HudMap everywhere;
    std::fill(everywhere.trust.begin(),everywhere.trust.end(),uint8_t(255));
    std::fill(everywhere.ink.begin(),everywhere.ink.end(),uint16_t(0xffff));
    hud.load_map(everywhere);
    for (int i=0;i<10;++i) {
        auto s=solids(i,swing(i),false,false,false);
        for (int y=0;y<361;++y) for (int x=0;x<641;++x) {
            const auto n=size_t(y)*641+x;
            const int u=x+7*i;
            // White poles with a depth of their own, and a broad white wall.
            const bool wall=y>200 && u%200<60, pole=!wall && u%90<3;
            if (!pole && !wall) continue;
            for (int k=0;k<3;++k) s.f.rgba[4*n+k]=250;
            s.f.depth[n]=pole ? .2f : .03f;
        }
        const auto r=feed(hud,s,uint64_t(i+1));
        CHECK_MSG(!r.stray,"step %d: %u",i,r.stray);
    }
}

TEST(embedded_hud_map_round_trip_needs_confirmation) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<12;++i) feed(hud,counter(i,swing(i),0),++id);
    const auto map=taken(hud);
    const unsigned sure=map.count(HudMap::sure);
    std::printf("    %u sure cells\n",sure);
    CHECK(sure>=6 && sure<200);
    CHECK(map.halved().count(HudMap::sure)==0 && map.halved().count(1)==map.count(1));
    EmbeddedHud later(gpu().device.Get(),shaders());
    later.load_map(map.halved());
    const auto first=feed(later,counter(0,swing(0),2),1);
    CHECK(first.found*5<first.ink);
    const auto second=feed(later,counter(1,swing(1),2),2);
    CHECK_MSG(second.found*10>=second.ink*9,"%u of %u after one change",second.found,second.ink);
    // The picture size decides of the cells, not of the map.
    EmbeddedHud untouched(gpu().device.Get(),shaders());
    untouched.load_map(map);
    feed(untouched,solids(0,.01f,false,false,false),1);
    CHECK(taken(untouched).count(HudMap::sure)>=sure/2);
}

TEST(embedded_hud_map_forgets_another_interface) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    HudMap other;
    for (unsigned i=0;i<other.trust.size();i+=3) { other.trust[i]=200; other.ink[i]=0xffff; }
    hud.load_map(other);
    for (int i=0;i<700;++i) {
        // The gauge of today's interface is the only one there.
        const auto s=solids(i%40,swing(i),true,false,false);
        const auto t=upload_frame(gpu().device.Get(),s.f);
        hud.separate(gpu().ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),true,uint64_t(i+1));
    }
    const auto map=taken(hud);
    unsigned elsewhere=0;
    for (unsigned y=0;y<150;++y) for (unsigned x=0;x<HudMap::width;++x) elsewhere+=map.trust[y*HudMap::width+x]>=HudMap::sure;
    CHECK_MSG(!elsewhere,"%u cells of the old interface still sure",elsewhere);
    CHECK(map.count(HudMap::sure)>0);
}

TEST(embedded_hud_map_survives_a_pause_and_a_hidden_interface) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    uint64_t id=0;
    for (int i=0;i<14;++i) feed(hud,counter(i,swing(i),0),++id);
    const auto before=taken(hud).count(HudMap::sure);
    hud.reset();
    for (int i=0;i<12;++i) feed(hud,solids(i,swing(i),false,false,false),++id);
    CHECK(taken(hud).count(HudMap::sure)*4>=before*3);
    const auto back=feed(hud,counter(3,swing(12),4),++id);
    CHECK_MSG(back.found*10>=back.ink*9,"%u of %u when it returns",back.found,back.ink);
}

// From one play to the next.
namespace {
struct Play {
    EmbeddedHud hud{gpu().device.Get(),shaders()};
    LearnedMemory memory;
    uint64_t id=0;
    double now=0;
    Score show(const Solid& s) {
        memory.picture(&hud,s.f.width,s.f.height);
        const auto r=feed(hud,s,++id);
        // Six seconds between two pictures: the memory looks at each of them.
        now+=6000;
        for (int i=0;i<200;++i) { memory.tick(gpu().ctx.Get(),&hud,now); Sleep(i<20 ? 0 : 1); }
        return r;
    }
};
struct Shelf {
    std::filesystem::path path=std::filesystem::temp_directory_path()/("sj3d_memory_"+std::to_string(GetCurrentProcessId()));
    Shelf() { std::filesystem::remove_all(path); }
    ~Shelf() { std::error_code e; std::filesystem::remove_all(path,e); }
    size_t files() const {
        std::error_code e;
        size_t n=0;
        for (const auto& f : std::filesystem::directory_iterator(path/"Learned",e)) n+=f.is_regular_file();
        return n;
    }
};
}  // namespace

TEST(learned_memory_helps_the_next_play) {
    Shelf shelf;
    {
        Play first;
        first.memory.start(shelf.path,"game.exe");
        for (int i=0;i<12;++i) first.show(counter(i,swing(i),0));
        first.memory.found({6,1,40,1,1,0,667,667});
    }                                           // the end of the play writes the rest
    CHECK(shelf.files()==1);
    Play next;
    next.memory.start(shelf.path,"game.exe");
    const auto start=next.show(counter(0,swing(0),2));
    CHECK((next.memory.recipe()==DepthRecipe{6,1,40,1,1,0,667,667}));
    next.memory.found({4,0,40,1,1,0,500,500});
    CHECK(next.memory.remembered().site==6 && next.memory.recipe().site==4);
    CHECK(start.found*5<start.ink);             // not before the picture confirms it
    const auto then=next.show(counter(1,swing(1),2));
    CHECK_MSG(then.found*10>=then.ink*9,"%u of %u",then.found,then.ink);
}

TEST(learned_memory_never_mixes_two_games) {
    Shelf shelf;
    Play play;
    play.memory.start(shelf.path,"one.exe");
    for (int i=0;i<12;++i) play.show(counter(i,swing(i),0));
    play.memory.found({6,1,40,1,1,0,667,667});
    play.memory.start(shelf.path,"two.exe");
    play.hud.reset();                           // as the engine does
    CHECK(shelf.files()==1);
    const auto r=play.show(counter(12,swing(12),3));
    CHECK_MSG(r.found*5<r.ink,"%u of %u known from the other game",r.found,r.ink);
    CHECK(!play.memory.recipe().valid());
}

TEST(learned_memory_keeps_nothing_without_a_folder_or_a_lesson) {
    Shelf shelf;
    {
        Play play;
        play.memory.start(shelf.path,"game.exe");
        for (int i=0;i<3;++i) play.show(solids(i,swing(i),false,false,false));
    }
    CHECK(!shelf.files());
    Play play;
    play.memory.start({},"game.exe");
    Score s;
    for (int i=0;i<13;++i) s=play.show(counter(i,swing(i),i/12*3));
    CHECK(s.found*10>=s.ink*9);                 // the play itself still learns
    play.memory.finish();
    CHECK(!shelf.files());
}

TEST(learned_memory_survives_a_folder_it_cannot_write) {
    Shelf shelf;
    std::filesystem::create_directories(shelf.path);
    std::ofstream(shelf.path/"Learned")<<"a file where the folder should be";
    Play play;
    play.memory.start(shelf.path,"game.exe");
    for (int i=0;i<14;++i) play.show(counter(i,swing(i),0));
    play.memory.finish();
    CHECK(!play.memory.trouble().empty());
    CHECK(play.memory.trouble().empty());
}

// Someone stands still, and the depth comes from another buffer, or the game
// moves its near plane: everything keeps its colour, everything changes depth.
TEST(embedded_hud_ignores_a_new_source_of_depth) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    for (int i=0;i<10;++i) {
        const auto r=feed(hud,solids(0,i&1 ? .02f:.01f,false,false,false),uint64_t(i+1));
        CHECK_MSG(!r.stray,"step %d: %u",i,r.stray);
    }
    // The interface is learned as usual when the view moves again.
    Score s;
    for (int i=0;i<9;++i) s=feed(hud,solids(i,swing(i)),uint64_t(i+11));
    CHECK_MSG(s.found*10>=s.ink*9 && !s.stray,"%u of %u, %u stray",s.found,s.ink,s.stray);
}

// A film, an intro, a menu in three dimensions: nothing of the interface.
TEST(learned_memory_survives_a_play_without_interface) {
    Shelf shelf;
    {
        Play first;
        first.memory.start(shelf.path,"game.exe");
        for (int i=0;i<12;++i) first.show(counter(i,swing(i),0));
    }
    const auto path=learned_path(shelf.path,"game.exe",641,361);
    LearnedGame kept;
    CHECK(load_learned(path,kept) && kept.hud.count(HudMap::sure)>0);
    {
        Play film;
        film.memory.start(shelf.path,"game.exe");
        film.show(solids(0,swing(0),false,false,false));
        for (int i=1;i<400;++i) feed(film.hud,solids(i%40,swing(i),false,false,false),++film.id);
        film.memory.found({6,1,40,1,1,0,667,667});
        film.show(solids(0,swing(0),false,false,false));
        // The interface comes at last: what was known still helps.
        film.show(counter(0,swing(0),2));
        const auto then=film.show(counter(1,swing(1),2));
        CHECK_MSG(then.found*10>=then.ink*9,"%u of %u after the film",then.found,then.ink);
    }
    {
        Play film;
        film.memory.start(shelf.path,"game.exe");
        for (int i=0;i<6;++i) film.show(solids(i,swing(i),false,false,false));
    }
    LearnedGame after;
    CHECK(load_learned(path,after) && after.hud.count(HudMap::sure)>0);
}

// The same still camera, in the dark: a few lamps are all that stands out.
TEST(embedded_hud_ignores_a_new_source_of_depth_in_the_dark) {
    EmbeddedHud hud(gpu().device.Get(),shaders());
    for (int i=0;i<10;++i) {
        auto s=solids(0,i&1 ? .02f:.01f,false,false,false);
        for (int y=0;y<361;++y) for (int x=0;x<641;++x) {
            const bool lamp=(y>60 && y<74 && x%160>70 && x%160<84);
            auto* p=s.f.rgba.data()+4*(size_t(y)*641+x);
            p[0]=lamp ? 240:uint8_t(5+x%3); p[1]=lamp ? 200:6; p[2]=lamp ? 120:7;
        }
        const auto r=feed(hud,s,uint64_t(i+1));
        CHECK_MSG(!r.stray,"step %d: %u",i,r.stray);
    }
}

TEST(hud_route_protects_a_picture_that_lost_its_native_layer) {
    // separate, observe
    const auto is=[](HudRoute r,bool separate,bool observe) { return r.separate==separate && r.observe==observe; };
    CHECK(is(hud_route(false,false,true,true),true,false));
    CHECK(is(hud_route(false,false,true,false),false,true));
    CHECK(is(hud_route(true,true,true,true),false,false));
    CHECK(is(hud_route(false,true,true,true),true,false));      // relief, this time without its layer
    CHECK(is(hud_route(false,true,true,false),false,false));    // flat: nothing to learn from it
    CHECK(is(hud_route(false,false,false,true),false,false));
}
