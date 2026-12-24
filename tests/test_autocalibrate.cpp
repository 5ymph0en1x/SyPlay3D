#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <thread>

#include "apps/live_calibration.h"
#include "apps/calibration_display.h"
#include "apps/screen_card.h"
#include "apps/relief_share.h"
#include "relief/relief.h"
#include "check.h"
#include "core/capture.h"
#include "gpu_for_tests.h"

using namespace sj3d;
namespace fs = std::filesystem;
namespace {
constexpr int w = 640, h = 360;
FrameData sample(int number, float scale = 1) {
    FrameData f;
    f.width = w;
    f.height = h;
    f.depth_width = w/2;
    f.depth_height = h/2;
    f.layout = {true};
    f.rgba.resize(w*h*4, uint8_t(16 + number));
    for (int i = 0; i < w*h/4; ++i)
        f.depth.push_back(scale*(.001f + .00001f*float(i % (w/2))));
    return f;
}

void symbol(FrameData& f, int x, int y) {
    for (int j = -10; j <= 10; ++j)
        for (int i = -10; i <= 10; ++i)
            if (std::abs(i*i+j*j-64) < 14)
                for (int c = 0; c < 3; ++c) f.rgba[((y+j)*w+x+i)*4+c] = 245;
}

FrameData curved(int n, float cx, float cy) {
    auto f = sample(n);
    f.layer.resize(w*h*4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if (std::abs(y-h/2) < 86 || std::abs(x-w/2) < 167 ||
                (x+3*n)%17 >= 6 || (y+n)%13 >= 7) continue;
            const int pos = 4*(y*w+x);
            f.layer[pos] = f.layer[pos+3] = 255;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float u = (float(x)+.5f)*2/w-1, v = (float(y)+.5f)*2/h-1;
            const int sx = int((u*(1-cx*v*v)+1)*w/2);
            const int sy = int((v*(1-cy*u*u)+1)*h/2);
            if (sx >= 0 && sx < w && sy >= 0 && sy < h)
                f.rgba[4*(y*w+x)] = f.layer[4*(sy*w+sx)];
        }
    return f;
}

fs::path scratch() {
    return fs::temp_directory_path() / ("syplay_bench_" + std::to_string(GetCurrentProcessId()) + ".ini");
}
}  // namespace

TEST(autocalibrate_continuity_detached_foreground) {
    AutoCalibrate bench;
    for (int i=0;i<12;++i) {
        auto f=sample(i);
        for (int y=180-(i%2 ? 18 : 28);y<180;++y)
            for (int x=192;x<320;++x) f.depth[320*y+x]=.125f;
        bench.observe(f);
    }
    const auto r=bench.result();
    CHECK(r.scenes==12 && r.learned.convergence && *r.learned.convergence<.005f);
}

TEST(autocalibrate_excludes_opaque_flat_duplicate_and_bad_frames) {
    AutoCalibrate bench;
    auto f = sample(0);
    for (int i = 0; i < 10; ++i) bench.observe(f);
    f.layer.assign(w*h*4,255);
    bench.observe(f);
    f.layer.clear();
    std::fill(f.depth.begin(),f.depth.end(),.1f);
    bench.observe(f);
    bench.observe({});
    const auto r = bench.result();
    CHECK(r.scenes == 1 && r.duplicates == 9 && r.opaque == 1 && r.flat == 2);
    CHECK(!r.usable());
}

TEST(autocalibrate_sight_from_legacy_or_clean_and_ambiguous) {
    AutoCalibrate old, clean, conflict;
    for (int i = 0; i < 8; ++i) {
        auto f = sample(i);
        symbol(f,301,155);
        old.observe(f);
        f.clean = sample(i).rgba;
        clean.observe(f);
        symbol(f,385,210);
        conflict.observe(f);
    }
    for (const auto& r : {old.result(),clean.result()}) {
        CHECK(r.learned.sight_x == 301.5f/w && r.learned.sight_y == 155.5f/h);
        CHECK(r.learned.convergence && r.learned.follow == 0.f);
        CHECK(!r.learned.hdr_peak && !r.learned.relief && !r.learned.hdr_white);
    }
    CHECK(!conflict.result().learned.sight_y);
}

TEST(autocalibrate_curve_uses_new_images_and_rejects_mismatch) {
    AutoCalibrate bench;
    for (int i = 0; i < 3; ++i) bench.observe(curved(i,-.024f,.057f));
    CHECK(!bench.result().learned.curve_x);
    bench.observe(curved(3,-.024f,.057f));
    auto r = bench.result();
    CHECK(r.fitted == 2 && r.checked == 2 && r.confirmed == 2);
    CHECK((r.validation_frames == std::vector<int>{3,4}));
    CHECK(std::abs(r.learned.curve_x.value_or(1)+.024f) < .003f);
    CHECK(std::abs(r.learned.curve_y.value_or(1)-.057f) < .004f);
    for (int i = 4; i < 8; ++i) bench.observe(curved(i,0,0));
    CHECK(!bench.result().learned.curve_x);
    CHECK(!bench.result().learned.objective_markers);
}

TEST(autocalibrate_measures_pq_without_changing_user_preferences) {
    AutoCalibrate bench;
    for (int i = 0; i < 9; ++i) {
        auto f = sample(i);
        f.color_space = ColorSpace::Pq;
        // PQ code 769 is around 1000 nits. One hot pixel cannot set the peak.
        for (size_t j = 0; j < f.rgba.size(); j += 4) {
            const uint32_t v = j == 0 ? 1023u : j % 32 ? 769u : uint32_t(i);
            std::memcpy(&f.rgba[j], &v, 4);
        }
        bench.observe(f);
    }
    const auto r = bench.result();
    CHECK(r.learned.hdr_peak == 1000.f && !r.learned.hdr_white);
    Profile manual;
    manual.hdr_white = 250.f;
    manual.relief = .019f;
    manual.objective_markers = 1.f;
    overlay_calibration(manual, r.learned);
    CHECK(manual.relief == .019f && manual.hdr_white == 250.f && manual.hdr_peak == 1000.f);
    CHECK(manual.objective_markers == 1.f && manual.convergence);
    // What the player switched off in the profile stays off, whatever was seen since.
    Profile seen, off, silent;
    seen.objective_markers = 1.f;
    off.objective_markers = 0.f;
    overlay_calibration(off, seen);
    overlay_calibration(silent, seen);
    CHECK(off.objective_markers == 0.f && silent.objective_markers == 1.f);
}

TEST(autocalibrate_marker_needs_repeated_captioned_icons) {
    AutoCalibrate bench;
    for (int i = 0; i < 5; ++i) {
        auto f = sample(i);
        f.width = 1280;
        f.height = 720;
        f.rgba.resize(1280*720*4);
        f.layer.resize(f.rgba.size());
        const auto paint = [&](int x, int y) {
            auto* p = &f.layer[(1280*(300+y)+400+30*i+x)*4];
            p[0] = 245; p[1] = 128; p[2] = 10; p[3] = 255;
        };
        for (int y = -6; y <= 6; ++y)
            for (int x = -6; x <= 6; ++x)
                if (std::abs(std::sqrt(float(x*x+y*y))-5) < .7f ||
                    (std::abs(x) <= 1 && y >= -3 && y <= 0)) paint(x,y);
        if (i >= 2)
            for (int y = 15; y < 23; ++y)
                for (int x = -14; x <= 14; ++x) paint(x,y);
        // A separate patch brings the HUD above the minimum coverage.
        std::fill_n(f.layer.begin(), 4*1280*3, uint8_t(100));
        bench.observe(f);
        CHECK(bench.result().learned.objective_markers.has_value() == (i == 4));
    }
    CHECK(bench.result().markers == 3);
}

TEST(autocalibrate_depth_and_profile_roundtrip) {
    AutoCalibrate bench;
    for (int i = 0; i < 10; ++i) bench.observe(sample(i, i < 5 ? .5f : 2.f));
    const auto r = bench.result();
    CHECK(r.learned.follow == 1.f && r.near_high > 3*r.near_low);
    auto path = scratch();
    save_calibration(path,r);
    save_calibration(path,r);
    Profile p;
    std::string err;
    CHECK(load_profile(path,p,err) && p.follow == 1.f && !p.hdr_white);
    CHECK(std::abs(p.convergence.value_or(1)-r.learned.convergence.value_or(0)) < 1e-7f);
    std::ofstream(path) << "relief = 0.02\n";
    bool refused = false;
    try { save_calibration(path,r); } catch (const std::runtime_error&) { refused = true; }
    CHECK(refused && load_profile(path,p,err) && p.relief == .02f);
    fs::remove(path);
}

TEST(autocalibrate_background_staging_and_persistence) {
    const auto& g = test::gpu();
    const auto path = scratch();
    // Retraining must not erase the previous result while collecting.
    std::ofstream(path) << "# SyPlay AutoCalibrate v1\nsight_y = 0.125\nsight_x = 0.5\n";
    LiveCalibration live(g,path);
    CHECK(live.progress().message()=="WAIT 0 0 0 16 60");
    BridgeFrame flat;
    flat.info.flat = true;
    live.tick(&flat,0);
    live.tick(&flat,5001);
    CHECK(live.progress().message()=="NO_DEPTH 0 0 0 16 60");
    // Two views the game draws come without depth, and miss nothing: the wait begins again
    // with the first picture that is for this to read.
    live.rest();
    CHECK(live.progress().message()=="WAIT 0 0 0 16 60");
    live.tick(&flat,20000);
    live.tick(&flat,24999);
    CHECK(live.progress().message()=="WAIT 0 0 0 16 60");
    live.tick(&flat,25001);
    CHECK(live.progress().message()=="NO_DEPTH 0 0 0 16 60");
    live.rest();
    Profile previous;
    std::string read_error;
    CHECK(load_profile(path,previous,read_error) && previous.sight_y==.125f);
    std::optional<Calibration> r;
    int intermediate = 0;
    for (int i = 0; !r && i < 100; ++i) {
        auto f = sample(i);
        f.clean = f.rgba;
        symbol(f,337,198);
        const auto t = upload_frame(g.device.Get(), f);
        BridgeFrame frame;
        frame.info.reversed_depth = true;
        frame.color = t.color.srv;
        frame.depth = t.depth.srv;
        frame.clean = t.clean.srv;
        const double at = 6000+i*3100.;
        r = live.tick(&frame,at);
        CHECK(live.progress().phase!=CalibrationPhase::NoDepth);
        g.ctx->Flush();
        for (int j = 0; !r && j < 5; ++j) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            r = live.tick(nullptr,at+j);
        }
        const auto& progress = live.progress();
        if (progress.phase == CalibrationPhase::Scenes) {
            CHECK(progress.pictures == progress.scenes && progress.scenes>0 && progress.scenes<16);
            ++intermediate;
        }
    }
    CHECK(r && r->scenes == 16 && r->clean == 16);
    CHECK(intermediate>0 && live.progress().message()=="SAVED 16 16 16 16 60");
    Profile p;
    std::string err;
    CHECK_MSG(load_profile(path,p,err) && std::abs(p.sight_y.value_or(0)-198.5f/h) < 1e-6f &&
              p.convergence, "saved %.9f, expected %.9f, %s", p.sight_y.value_or(0),
              198.5f/h, err.c_str());
    fs::remove(path);
}

TEST(autocalibrate_progress_stops_at_limit_without_counting_duplicates) {
    const auto& g = test::gpu();
    const auto path = scratch();
    LiveCalibration live(g,path);
    const auto t = upload_frame(g.device.Get(),sample(1));
    BridgeFrame frame;
    frame.info.reversed_depth = true;
    frame.color = t.color.srv;
    frame.depth = t.depth.srv;
    std::optional<Calibration> r;
    for (int i=0; i<60; ++i) {
        double at = i*3100.;
        live.tick(&frame,at);
        g.ctx->Flush();
        for (int j=0; live.progress().pictures==i && j<500; ++j) {
            r = live.tick(nullptr,at+j);
            if (!r) Sleep(1);
        }
        CHECK(live.progress().pictures==i+1 && live.progress().scenes==1);
    }
    CHECK(r && r->duplicates==59 && live.progress().phase==CalibrationPhase::Inconclusive);
    CHECK(!fs::exists(path));
    Calibration hud;
    hud.pictures = hud.scenes = hud.layers = 16;
    hud.sight_frames = 10;
    CHECK(!CalibrationProgress::complete(hud));
    hud.sight_frames = 16;
    CHECK(CalibrationProgress::complete(hud));
}

TEST(relief_share_counts_from_the_first_scene) {
    ReliefShare s;
    for (int i=0;i<5000;++i) s.add(false);          // menus and loading
    CHECK(!s.intermittent());
    for (int i=0;i<599;++i) s.add(i%4==0);
    CHECK(!s.intermittent());
    s.add(false);
    CHECK(s.intermittent());
    for (int i=0;i<400;++i) s.add(true);
    CHECK(!s.intermittent());
    s.reset();
    for (int i=0;i<5000;++i) s.add(false);
    CHECK(!s.intermittent());
}

TEST(relief_share_needs_600_pictures) {
    for (const bool half:{true,false}) {
        ReliefShare s;
        for (int i=0;i<600;++i) { CHECK(!s.intermittent()); s.add(half ? i%2==0 : i<299); }
        CHECK(s.intermittent()==!half);             // exactly half is enough
    }
}

TEST(autocalibrate_captions_say_what_is_happening) {
    const CalibrationProgress none{CalibrationPhase::NoDepth,3,0,4},saved{CalibrationPhase::Loaded};
    CHECK(calibration_caption(none,true)==L"Sans profondeur");
    CHECK(calibration_caption(none,false)==L"No depth");
    CHECK(calibration_caption(none,true,DepthHint::Searching)==L"Recherche de la profondeur");
    CHECK(calibration_caption(none,false,DepthHint::Searching)==L"Searching for depth");
    for (const auto phase:{CalibrationPhase::Loaded,CalibrationPhase::Applied}) {
        CHECK(calibration_caption({phase},true,DepthHint::Intermittent)==L"Profil enregistré, relief intermittent");
        CHECK(calibration_caption({phase},false,DepthHint::Intermittent)==L"Profile saved, intermittent relief");
    }
    CHECK(calibration_caption(saved,true,DepthHint::Searching)==L"Profil chargé");
    CHECK(calibration_caption(none,true,DepthHint::Intermittent)==L"Sans profondeur");
    CHECK(calibration_caption({CalibrationPhase::Scenes,9,0,9},true,DepthHint::Intermittent)==L"9 / 16 scènes");
    CHECK(depth_hint("CHECKING",false)==DepthHint::Searching && depth_hint("MISALIGNED",true)==DepthHint::Searching);
    CHECK(depth_hint("NO_SCENE",false)==DepthHint::None && depth_hint("",true)==DepthHint::Intermittent);
    CHECK(depth_hint("INTERMITTENT",true)==DepthHint::Intermittent);
}

TEST(autocalibrate_long_caption_fits_its_card) {
    const auto& g=test::gpu();
    ComPtr<ID3D11ShaderResourceView> l,r;
    const auto left=make_eye(g.device.Get(),1920,1080,l),right=make_eye(g.device.Get(),1920,1080,r);
    for (const bool fr:{true,false}) {
        const float bg[4]={};
        g.ctx->ClearUnorderedAccessViewFloat(left.uav.Get(),bg);
        CalibrationDisplay display;
        display.set({CalibrationPhase::Loaded},fr,DepthHint::Intermittent);
        display.draw(g,left,right,0);
        const auto px=read_back(g.device.Get(),g.ctx.Get(),left.tex.Get());
        if (const char* out=std::getenv("SJ3D_TEST_OUT"))
            save_png(fs::path(out)/(fr?"intermittent_fr.png":"intermittent_en.png"),1920,1080,px.data());
        // The card is 384 wide, centred. Its margins keep the background.
        const int x0=(1920-384)/2,y0=1080/35;
        int ink=0,spill=0;
        for (int y=0;y<64;++y) for (int x=0;x<384;++x) {
            const bool lit=px[((y0+y)*1920+x0+x)*4+1]>100;
            ink+=lit;
            spill+=lit && (x<14 || x>=384-14);
        }
        CHECK_MSG(ink>400 && !spill,"%d lit, %d in the margins",ink,spill);
    }
}

// What a key of the two eyes did, on the screen, where the player is looking.
TEST(keys_of_the_two_eyes_say_what_they_did) {
    using N=OwnViewsNote;
    const auto label=[](N n,bool fr) { const ScreenCard::Text t=views_card(n,fr); return t.title+L"|"+t.label; };
    CHECK(label({N::weapon,.25f},true)==L"Arme|25 %" && label({N::weapon,.25f},false)==L"Weapon|25%");
    CHECK(label({N::weapon,.35f,false},true)==L"Arme : 35 %|Pas encore reconnue : fais quelques pas");
    CHECK(label({N::weapon,.35f,false},false)==L"Weapon: 35%|Not found yet: walk a few steps");
    CHECK(label({N::eyes,1},true)==L"Écart des yeux|100 %" && label({N::eyes,.95f},false)==L"Eye distance|95%");
    CHECK(label({N::eyes,1,true,false},true)==L"Écart des yeux|Pas réglable dans ce jeu");
    CHECK(label({N::screen,.018f},false)==L"Screen depth|1.8%" && label({N::screen,.018f},true)==L"Recul de l’écran|1,8 %");
    CHECK(label({N::two_eyes,1},true)==L"Les deux yeux du jeu|Oui" && label({N::two_eyes,0},false)==L"The game’s two eyes|Off");
    CHECK(label({N::filled,1},true)==L"Image|Plein écran" && label({N::filled,0},false)==L"Picture|Whole height");
    // Which eye the glasses open first is kept from one session to the next: exchanged without
    // a word by a key next to the weapon's, it spoiled three sessions (23 December 2026).
    const auto order=[](bool other,bool fr) { const ScreenCard::Text t=eye_order_card(other,fr); return t.title+L"|"+t.label; };
    CHECK(order(true,true)==L"Yeux échangés|Ctrl+Alt+X pour revenir" && order(true,false)==L"Eyes swapped|Ctrl+Alt+X to go back");
    CHECK(order(false,true)==L"Ordre des yeux|Comme au départ" && order(false,false)==L"Eye order|As at the start");
    CHECK(eye_order_card(true,true).warning && !eye_order_card(false,true).warning);
    CHECK(views_card({N::eyes,1},true).bar==.5f && views_card({N::weapon,.25f,false},true).warning && !views_card({N::weapon,.25f},true).warning);

    const auto& g=test::gpu();
    ComPtr<ID3D11ShaderResourceView> l,r;
    const auto left=make_eye(g.device.Get(),2560,1440,l),right=make_eye(g.device.Get(),2560,1440,r);
    const auto lit=[&](const Texture& eye,const char* name) {
        const auto px=read_back(g.device.Get(),g.ctx.Get(),eye.tex.Get());
        if (const char* out=std::getenv("SJ3D_TEST_OUT")) save_png(fs::path(out)/name,2560,1440,px.data());
        const int x0=(2560-512)/2,y0=1440/35;
        int ink=0;
        for (int y=0;y<1440;++y) for (int x=0;x<2560;++x) {
            const bool on=px[(y*2560+x)*4+1]>100;
            ink+=on;
            CHECK(!on || (x>=x0+18 && x<x0+512-18 && y>=y0 && y<y0+85));
        }
        return ink;
    };
    const auto clean=[&] {
        const float none[4]={};
        for (auto* uav:{left.uav.Get(),right.uav.Get()}) g.ctx->ClearUnorderedAccessViewFloat(uav,none);
    };
    ScreenCard card;
    double now=1000;
    int i=0;
    for (const N n:{N{N::weapon,.35f,false},N{N::weapon,.25f},N{N::eyes,1},N{N::eyes,1,true,false},N{N::screen,-.018f},N{N::two_eyes,1}})
        for (const bool fr:{true,false}) {
            clean();
            card.set(views_card(n,fr),2500);
            card.draw(g,left,right,now);
            const int ink=lit(left,("views_card_"+std::to_string(i++)+(fr?"_fr.png":"_en.png")).c_str());
            CHECK_MSG(ink>600 && lit(right,"right.png")==ink,"%d",ink);
            now+=2400, clean(), card.draw(g,left,right,now);
            CHECK(lit(left,"still.png")==ink);
            now+=200, clean(), card.draw(g,left,right,now);
            CHECK(!lit(left,"gone.png"));
        }
    for (const bool other:{true,false}) for (const bool fr:{true,false}) {
        clean();
        card.set(eye_order_card(other,fr),2500);
        card.draw(g,left,right,now+=5000);
        const int ink=lit(left,("eye_order_card_"+std::to_string(i++)+(fr?"_fr.png":"_en.png")).c_str());
        CHECK_MSG(ink>600 && lit(right,"right.png")==ink,"%d",ink);
    }
}

TEST(autocalibrate_display_is_identical_in_both_eyes_and_expires) {
    const auto& g = test::gpu();
    ComPtr<ID3D11ShaderResourceView> l, r;
    const auto left = make_eye(g.device.Get(),w,h,l);
    const auto right = make_eye(g.device.Get(),w,h,r);
    const float bg[] = {.13f,.19f,.30f,1};
    auto blank = [&] {
        for (auto* uav : {left.uav.Get(),right.uav.Get()}) g.ctx->ClearUnorderedAccessViewFloat(uav,bg);
    };
    auto pixels = [&](const Texture& t){ return read_back(g.device.Get(),g.ctx.Get(),t.tex.Get()); };
    blank();
    const auto original = pixels(left);
    CalibrationDisplay display;
    display.set({CalibrationPhase::Scenes,9,7,12},true);
    display.draw(g,left,right,0);
    const auto scene = pixels(left);
    CHECK(scene!=original && scene==pixels(right));
    if (const char* out=std::getenv("SJ3D_TEST_OUT"))
        save_png(fs::path(out)/"autocalibrate.png",w,h,scene.data());
    display.set({CalibrationPhase::Applied,16,16,20},true);
    display.draw(g,left,right,100);
    CHECK(pixels(left)!=scene && pixels(left)==pixels(right));
    blank();
    display.draw(g,left,right,4101);
    CHECK(pixels(left)==original && pixels(right)==original);
}
