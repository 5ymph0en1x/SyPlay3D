#include <algorithm>
#include <cmath>
#include <fstream>

#include "check.h"
#include "addon/depth_survey.h"
#include "core/autocalibrate.h"
#include "core/capture.h"
#include "core/probe_colour.h"
#include "relief/layers.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {
// Posts below the horizon, translucent type above. Colour at twice the
// resolution of depth, so comparison must take place in screen coordinates.
FrameData scene(bool flipped,bool linear,bool reversed=true,int offset=0) {
    constexpr int w=320,h=180;
    FrameData f;
    f.width=2*w; f.height=2*h; f.depth_width=w; f.depth_height=h;
    f.layout={reversed};
    f.depth.resize(w*h);
    f.clean.resize(16*w*h,255);
    f.rgba=f.clean;
    for (int y=0;y<2*h;++y) for (int x=0;x<2*w;++x) {
        const bool post=y>=220 && (x/2+offset)%32<13;
        const float q=post ? .08f : .002f;
        f.depth[(flipped ? h-1-y/2 : y/2)*w+x/2]=reversed ? q : 1-q;
        const int bg[]={post?205:20,post?155:80,post?92:155};
        for (int c=0;c<3;++c) {
            const int i=4*(y*2*w+x)+c;
            f.rgba[i]=f.clean[i]=uint8_t(bg[c]);
            if (y<10 || y>=70 || x%12>=6) continue;
            const double b=bg[c]/255., l=std::pow((b+.055)/1.055,2.4);
            const double value=linear ? 1.055*std::pow(.5+.5*l,1/2.4)-.055 : .5+.5*b;
            f.rgba[i]=uint8_t(std::lround(255*value));
        }
    }
    return f;
}

void replay_planet() {
    for (bool paired:{false,true}) {
        FrameData f;
        std::string err;
        auto file=paired?"capture_20261213_191326_224.sj3d":"capture_20261213_184629_299.sj3d";
        if (!load_frame(captures()/"Planet Crafter"/file,f,err)) {
            CHECK_MSG(false,"%s: %s",file,err.c_str());
            return;
        }
        const auto a=analyse_layers(f);
        CHECK_MSG(a.flip_y==true && a.flipped>.60f && a.flipped-a.upright>.3f,"%s",a.report().c_str());
        if (paired) {
            CHECK(a.linear==true && a.linear_error<.025f && a.white_samples>100);
            CHECK(a.coverage>.01f && a.coverage<.04f);
        } else CHECK(!a.linear);
    }
}
const auto replay_enabled=[] {
    if (std::getenv("SJ3D_PLANET_REPLAY")) Register("layers_planet_replay",replay_planet);
    return true;
}();
// The same light, sent as HDR10 with white at 203 cd/m2.
FrameData as_hdr10(FrameData f) {
    const auto code=[](uint8_t v) {
        const double e=v/255., l=e<=.04045 ? e/12.92 : std::pow((e+.055)/1.055,2.4);
        const double y=std::pow(l*203/10000,.1593017578125);
        const double pq=std::pow((.8359375+18.8515625*y)/(1+18.6875*y),78.84375);
        return uint32_t(std::lround(pq*1023));
    };
    for (auto* image:{&f.rgba,&f.clean}) for (size_t i=0;i<image->size();i+=4) {
        auto* p=image->data()+i;
        const uint32_t v=code(p[0])|code(p[1])<<10|code(p[2])<<20|3u<<30;
        std::memcpy(p,&v,4);
    }
    f.color_space=ColorSpace::Pq;
    return f;
}
} // namespace

TEST(layers_pq_scene_scores_like_its_sdr_original) {
    for (bool flipped:{false,true}) {
        auto sdr=scene(flipped,false);
        sdr.rgba=sdr.clean;
        sdr.clean.clear();
        const auto a=analyse_layers(sdr),b=analyse_layers(as_hdr10(sdr));
        CHECK_MSG(a.flip_y==flipped && b.flip_y==a.flip_y && a.edges==b.edges &&
                  std::abs(a.upright-b.upright)<.02f && std::abs(a.flipped-b.flipped)<.02f,
                  "SDR %s, HDR10 %s",a.report().c_str(),b.report().c_str());
    }
}

TEST(layers_probe_colour_references) {
    CHECK(probe_colour(.5f,0,1,ColorSpace::Sdr)==(0xff0000u|128u));
    CHECK(probe_colour(-1,2,.2f,ColorSpace::Sdr)==(0x330000u|0xff00u));
    // 203 cd/m2 is white in both transports. Brighter light saturates.
    CHECK(probe_colour(203/80.f,0,9,ColorSpace::ScRgb)==0xff00ffu);
    CHECK((probe_colour(.5807f,.5807f,0,ColorSpace::Pq)&0xffffu)>=0xfefeu);
    CHECK(probe_colour(0,-1,1,ColorSpace::Pq)==0xff0000u);
    for (uint32_t v=0;v<1024;v+=31) {
        const uint32_t code=v|(1023-v)<<10|(v/2)<<20;
        CHECK(probe_colour_pq10(code)==probe_colour(v/1023.f,(1023-v)/1023.f,(v/2)/1023.f,ColorSpace::Pq));
    }
}

TEST(layers_sdr_frame_is_unchanged) {
    auto f=scene(false,true);
    for (size_t i=0;i<f.rgba.size();++i) { f.rgba[i]=uint8_t(f.rgba[i]-i*7%11); f.clean[i]=uint8_t(f.clean[i]-i*7%11); }
    std::vector<LayerPoint> grid(kProbeWidth*kProbeHeight);
    for (int y=0;y<kProbeHeight;++y) for (int x=0;x<kProbeWidth;++x) {
        auto& p=grid[y*kProbeWidth+x];
        const size_t at=4*(size_t(2*y+1)*f.width+2*x+1);
        std::memcpy(&p.whole,&f.rgba[at],4);
        std::memcpy(&p.extra,&f.clean[at],4);
        p.depth=f.depth[y*kProbeWidth+x];
    }
    const auto a=analyse_layers(f),b=analyse_layers(grid,LayerSource::Clean,true,true);
    CHECK(a.edges>100 && a.upright==b.upright && a.flipped==b.flipped && a.signature==b.signature &&
          a.linear_error==b.linear_error && a.white_samples==b.white_samples);
}

TEST(layers_regions_find_distributed_matches_in_a_diluted_scene) {
    constexpr int w=kProbeWidth,h=kProbeHeight;
    // Depth contours in twelve cells. Only three are visible in colour.
    // The remaining nine dilute the whole-image match below the global gate.
    const auto sample=[](unsigned visible,bool inverted,bool hidden,
                         unsigned light=41,int shift=0) {
        std::vector<LayerPoint> grid(w*h);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const unsigned region=(y/60)*4+x/80;
            const int phase=(x+shift)%20;
            const bool bar=y%60>=5 && y%60<28 && phase>=4 && phase<12;
            const bool match=visible & (1u<<region);
            grid[(inverted?h-1-y:y)*w+x].depth=bar?.25f:.001f;
            grid[y*w+x].whole=bar && match ? light*0x010101u : 0;
            grid[y*w+x].extra=hidden && match ? 0xffffffffu : 0;
        }
        return analyse_layers(grid,hidden?LayerSource::Alpha:LayerSource::Composite,true,false);
    };
    constexpr unsigned spread=(1u<<1)|(1u<<7)|(1u<<8);
    for (bool flip:{false,true}) {
        const auto a=sample(spread,flip,false);
        CHECK(!a.flip_y && a.edges>100);
        constexpr unsigned mirrored=(1u<<9)|(1u<<7)|(1u<<0);
        CHECK((flip?a.inverted_regions.mask:a.normal_regions.mask)==(flip?mirrored:spread));
        const auto vote=DepthConfidence{}.evaluate(a,0);
        CHECK(vote.evidence==GeometryEvidence::Regional && vote.sign==(flip?-1:1));
        CHECK(!DepthConfidence{}.evaluate(sample(spread,flip,true),0).sign);
    }
    CHECK(!DepthConfidence{}.evaluate(sample(7,false,false),0).sign);
    CHECK(!DepthConfidence{}.evaluate(sample(0x111,false,false),0).sign);

    // Feed the same weak scene through the full pixel-to-vote path.
    // Moving the first view earns three independent global references.
    // A held frame only earns one, and cannot lower the regional gate.
    for (bool varied:{false,true}) {
        DepthSurvey survey;
        FrameWatch::Choice scene{};
        scene.depth=7;
        std::vector<DepthSurvey::Candidate> choices={
            {scene,DepthSite::AcrossQueuesSaved,true,true,0,9}};
        survey.choose(choices,0,true);
        const auto token=choices[0].token;
        for (int i=0;i<5;++i) {
            const auto view=sample(spread|8,false,false,43,varied?i-2:0);
            CHECK(view.flip_y && !*view.flip_y);
            survey.observe(token,view,100.*i);
        }
        const auto weak=sample(spread,false,false,34);
        CHECK(!weak.flip_y && weak.upright>.16f && weak.upright<.18f);
        for (int i=1;i<=5;++i) {
            const auto* t=survey.observe(token,weak,500.*i);
            CHECK(t && t->decision.anchors==(varied?3u:1u));
            CHECK(t && (t->decision.evidence==GeometryEvidence::Adaptive)==varied);
        }
        CHECK((survey.choose(choices,2500,false).show>=0)==varied);
        const auto flat=sample(0,false,false);
        survey.observe(token,flat,2600);
        CHECK(survey.choose(choices,2600,false).show<0);
    }
}

TEST(layers_depth_independent_of_z_and_blend) {
    for (bool reversed:{false,true}) for (bool flipped:{false,true}) for (bool linear:{false,true}) {
        auto f=scene(flipped,linear,reversed);
        const auto a=analyse_layers(f);
        CHECK_MSG(a.flip_y==flipped && a.linear==linear,"%s",a.report().c_str());
        f.clean.clear();
        const auto bare=analyse_layers(f);
        CHECK(!bare.linear && bare.flip_y==flipped);
    }
}

TEST(layers_abstain_on_flat_ambiguous_or_occluded) {
    auto f=scene(true,true);
    f.clean.clear();
    f.layer.assign(f.rgba.size(),255);
    CHECK(!analyse_layers(f).flip_y);
    f.layer.clear();
    for (int y=0;y<180;++y)
        std::copy_n(&f.rgba[4*640*(359-y)],640*4,&f.rgba[4*640*y]);
    CHECK(!analyse_layers(f).flip_y);
    std::fill(f.depth.begin(),f.depth.end(),.01f);
    CHECK(!analyse_layers(f).flip_y);
    f.depth.clear();
    CHECK(!analyse_layers(f).flip_y);
}

TEST(layers_require_repeated_evidence) {
    LayerHistory live;
    const auto yes=analyse_layers(scene(true,true)),no=analyse_layers(scene(false,false));
    live.observe(yes); live.observe(yes); live.observe({});
    live.observe(yes);
    CHECK(!live.observe(yes).flip_y);
    CHECK(live.observe(yes).flip_y && live.choice().linear);
    for (int i=0;i<4;++i) CHECK(live.observe(no).linear);
    CHECK(!live.observe(no).linear && !live.choice().flip_y);
    live.reset({true,false});
    CHECK(live.choice().flip_y && !live.choice().linear);
    LayerVotes votes;
    for (int i=0;i<3;++i) votes.add(true);
    CHECK(!votes.consensus());
    votes.add(false); votes.add(true);
    CHECK(votes.consensus()==1.f);
    votes.add(false);
    CHECK(!votes.consensus());
}

TEST(layers_calibration_round_trip) {
    AutoCalibrate bench;
    for (int i=0;i<7;++i) bench.observe(scene(true,false,true,i));
    bench.observe(scene(true,false));
    CHECK(!bench.result().learned.depth_flip_y && bench.result().duplicates==1);
    bench.observe(scene(true,false,true,7));
    const auto r=bench.result();
    CHECK(r.learned.depth_flip_y==1.f && r.learned.hud_linear==0.f);
    Profile p;
    p.hud_linear=1.f;
    overlay_calibration(p,r.learned);
    CHECK(p.depth_flip_y==1.f && p.hud_linear==0.f);
    const auto file=std::filesystem::temp_directory_path()/
        ("sj3d-layers-"+std::to_string(GetCurrentProcessId())+".ini");
    save_calibration(file,r);
    std::string err;
    CHECK(load_profile(file,p,err) && p.depth_flip_y==1.f && p.hud_linear==0.f);
    std::filesystem::remove(file);
}

TEST(layers_complete_only_missing_local_fields) {
    const auto file=std::filesystem::temp_directory_path()/
        ("sj3d-review-"+std::to_string(GetCurrentProcessId())+".ini");
    const std::string original="# SyPlay AutoCalibrate v1\n# previous session\n"
                               "convergence = 0.1031575\nconvergence_follows = 1\nhud_linear = 0\n";
    std::ofstream(file)<<original;
    LayerReview review(file);
    for (int i=0;i<16;++i) {
        const auto a=analyse_layers(scene(true,true,true,i));
        CHECK(review.observe(a)==(i==15));
        CHECK(!review.observe(a));  // a repeated view is not another scene
        if (i<15) CHECK(!review.save_missing());
    }
    CHECK(review.save_missing());
    Profile p;
    std::string err;
    CHECK(load_profile(file,p,err) && p.depth_flip_y==1.f && p.hud_linear==0.f);
    CHECK(p.convergence==.1031575f && p.follow==1.f);
    std::ifstream in(file);
    std::string contents((std::istreambuf_iterator<char>(in)),{});
    in.close();
    CHECK(contents.starts_with(original) && contents.find("hud_linear")==contents.rfind("hud_linear"));
    CHECK(!review.save_missing());

    std::ofstream(file)<<"convergence = 0.02\n";
    LayerReview manual(file);
    for (int i=0;i<16;++i) manual.observe(analyse_layers(scene(true,true,true,i)));
    CHECK(!manual.save_missing());
    CHECK(load_profile(file,p,err) && !p.depth_flip_y && !p.hud_linear);
    std::filesystem::remove(file);
}

TEST(layers_live_probe_matches_cpu_and_permutates_only_rows) {
    auto& g=gpu();
    const auto f=scene(true,true);
    const auto t=upload_frame(g.device.Get(),f);
    const auto cpu=analyse_layers(f);
    LayerProbe probe(g.device.Get(),shaders());
    int reports=0;
    for (int i=1;i<=2000 && reports<3;++i) {
        const auto a=probe.tick(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),t.clean.srv.Get(),
                                LayerSource::Clean,true,true,i,i*30.);
        if (a) {
            ++reports;
            CHECK(a->edges==cpu.edges && a->white_samples==cpu.white_samples);
            CHECK(a->flip_y==true && a->linear==true);
        }
        g.ctx->Flush();
        Sleep(1);
    }
    CHECK(reports==3 && probe.choice().flip_y && probe.choice().linear);
    CHECK(probe.orient(g.ctx.Get(),t.depth.srv.Get(),false)==t.depth.srv.Get());
    ComPtr<ID3D11Resource> res;
    ComPtr<ID3D11Texture2D> texture;
    probe.orient(g.ctx.Get(),t.depth.srv.Get(),true)->GetResource(&res);
    check(res.As(&texture),"aligned rows");
    const auto out=grab_floats(texture.Get());
    for (int y=0;y<180;++y)
        CHECK(std::equal(out.begin()+y*320,out.begin()+(y+1)*320,f.depth.begin()+(179-y)*320));
}
