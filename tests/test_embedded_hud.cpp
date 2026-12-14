#include <algorithm>
#include <cstdlib>
#include "check.h"
#include "core/capture.h"
#include "core/paths.h"
#include "relief/embedded_hud.h"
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
