#include "check.h"
#include "relief/embedded_hud.h"
#include "relief_for_tests.h"
#include <DirectXPackedVector.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <thread>

using namespace sj3d;
using namespace sj3d::test;
using namespace DirectX::PackedVector;
using namespace std::chrono_literals;

namespace {
constexpr unsigned w=643,h=361;

// Both lines say exactly the same thing. Only their motion distinguishes
// the objective from a sign in the scene. Real antialiased glyphs from GDI.
std::vector<uint8_t> letters(int offset=0) {
    BITMAPINFO info{};
    info.bmiHeader={sizeof(BITMAPINFOHEADER),LONG(w),-LONG(h),1,32,BI_RGB};
    void* bits=nullptr;
    HDC dc=CreateCompatibleDC(nullptr);
    auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    auto old=SelectObject(dc,bitmap);
    auto font=CreateFontW(-26,0,0,0,FW_BOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,
                          CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Segoe UI");
    auto previous=SelectObject(dc,font);
    PatBlt(dc,0,0,w,h,BLACKNESS);
    SetBkMode(dc,TRANSPARENT);
    SetTextColor(dc,RGB(255,255,255));
    TextOutW(dc,47,45,L"SORTIE NORD",11);
    TextOutW(dc,47+offset,251,L"SORTIE NORD",11);
    GdiFlush();
    std::vector<uint8_t> pixels(w*h);
    if (bits) for (unsigned i=0;i<w*h;++i) pixels[i]=static_cast<uint8_t*>(bits)[4*i];
    SelectObject(dc,previous);
    SelectObject(dc,old);
    DeleteObject(font);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return pixels;
}

struct Sequence {
    EmbeddedHud hud{gpu().device.Get(),shaders()};
    uint64_t id=0;
    unsigned top=0,bottom=0;
    bool hdr;
    Sequence(bool windows,bool fp16=false):hdr(fp16) { hud.set_text_assist(true,shaders(),windows); }
    void frame(int step=0,int offset=0,bool hide=false,bool silhouette=false,bool pan=false,
               bool opaque=false) {
        const auto& g=gpu();
        const auto ink=letters(offset);
        std::vector<uint8_t> rgba(w*h*4,255);
        std::vector<HALF> linear(hdr ? w*h*4 : 0,XMConvertFloatToHalf(1.f));
        std::vector<float> z(w*h,step && !pan ? .006f : .002f);
        for (unsigned i=0;i<w*h;++i) {
            const auto v=hide ? 0u : unsigned(ink[i]);
            const unsigned x=i%w,y=i/w;
            const bool strip=opaque && ((y>=48 && y<80) || (y>=256 && y<288));
            const unsigned bg=strip ? 17 : pan ? 22+((x+step*2+y*7)*41%106) : step ? 67:17;
            const uint8_t c=uint8_t((v*162+(255-v)*bg)/255);
            if (silhouette && v>0) z[i]=.08f;
            for (int j=0;j<3;++j) {
                rgba[i*4+j]=c;
                if (hdr) linear[i*4+j]=XMConvertFloatToHalf(c*c/(65025.f-c*c));
            }
        }
        const auto colour=hdr ?
            make_texture(g.device.Get(),w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE,linear.data(),w*8) :
            make_texture(g.device.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,rgba.data(),w*4);
        const auto depth=make_texture(g.device.Get(),w,h,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,z.data(),w*4);
        hud.separate(g.ctx.Get(),colour.srv.Get(),depth.srv.Get(),true,++id);
        const auto scene=read_back(g.device.Get(),g.ctx.Get(),hud.scene().tex.Get());
        CHECK(hud.sample(g.ctx.Get()).has_value());
        top=bottom=0;
        for (unsigned i=0;i<w*h;++i) {
            if (hdr ? scene[i*8+7]!=0 : scene[i*4+3]!=0) ++(i/w<h/2 ? top : bottom);
        }
    }
    void still(bool silhouette=false,bool pan=false,bool opaque=false) {
        const auto start=std::chrono::steady_clock::now();
        const auto n=hud.text_readings();
        do {
            frame(0,0,false,silhouette,pan,opaque);
            std::this_thread::sleep_for(5ms);
        } while (hud.text_readings()==n && std::chrono::steady_clock::now()-start<5s);
        std::printf("    %s\n",hud.text_status().c_str());
        CHECK(hud.text_readings()>n);
        CHECK(hud.text_sample()==0);
    }
};
} // namespace

TEST(hud_text_local_reads_both_lines_without_windows) {
    auto grey=letters();
    const auto r=read_text(grey,w,h,false);
    CHECK(!r.windows_available && r.windows_boxes==0);
    bool top=false,bottom=false;
    for (auto b:r.boxes) {
        CHECK(b.left<b.right && b.top<b.bottom && b.right<=w && b.bottom<=h);
        top|=b.top<65 && b.bottom>55;
        bottom|=b.top<272 && b.bottom>265;
    }
    CHECK(top && bottom);
    CHECK(read_text({},w,h,false).boxes.empty());
    CHECK(read_text(grey,0,h,false).boxes.empty());
    CHECK(read_text(grey,4097,h,false).boxes.empty());
}

TEST(hud_text_ocr_worker_lifetime_and_local_fallback) {
    // Repeated reads in one apartment, then a completely new worker.
    // Run this same test beside the shipped helper and without a helper.
    const auto grey=letters();
    const auto expected=std::getenv("SJ3D_TEST_OCR");
    const bool require_windows=expected && std::string(expected)=="windows";
    const bool require_local=expected && std::string(expected)=="local";
    unsigned windows=0,local=0,recognized=0,invalid=0;
    for (int cycle=0;cycle<3;++cycle) {
        std::thread worker([&]{
            for (int i=0;i<8;++i) {
                const auto r=read_text(grey,w,h,true);
                if (r.windows_available) ++windows; else ++local;
                if (r.windows_boxes) ++recognized;
                if (r.boxes.empty() || r.windows_boxes>r.boxes.size() ||
                    (!r.windows_available && r.windows_boxes)) ++invalid;
                for (auto b:r.boxes)
                    if (b.left>=b.right || b.top>=b.bottom || b.right>w || b.bottom>h) ++invalid;
            }
        });
        worker.join();
    }
    std::printf("    OCR: 3 worker lifetimes, %u Windows, %u local only, %u with Windows boxes\n",
                windows,local,recognized);
    CHECK(!invalid && windows+local==24);
    if (require_windows) CHECK(windows==24 && recognized==24);
    if (require_local) CHECK(local==24 && !recognized);
}

TEST(hud_text_hdr_fixed_objective_and_moving_sign) {
    Sequence s(true,true);
    s.still();
    s.frame(1,81);
    std::printf("    HDR top %u, moving %u, text %u\n",s.top,s.bottom,s.hud.text_sample());
    CHECK(s.hud.text_sample()>350 && s.top>=s.hud.text_sample() && !s.bottom);
    s.frame(1,119,true);
    CHECK(!s.top && !s.bottom && !s.hud.text_sample());
}

TEST(hud_text_depth_without_windows_and_switch) {
    Sequence s(false);
    s.still();
    s.frame(1,1); // most of each thick letter still overlaps the reference
    std::printf("    SDR top %u, moving %u, text %u\n",s.top,s.bottom,s.hud.text_sample());
    CHECK(s.hud.text_sample()>350 && s.top>=s.hud.text_sample() && !s.bottom);
    s.hud.set_text_assist(false,shaders());
    s.frame(1,134);
    CHECK(!s.hud.text_sample() && !s.top);
    s.hud.set_text_assist(true,shaders(),false);
    s.frame(1,182);
    CHECK(!s.hud.text_sample());
    s.hud.reset();
    s.frame(0);
    CHECK(!s.hud.text_sample());
}

TEST(hud_text_same_depth_pan_and_own_depth_veto) {
    for (bool raised:{false,true}) {
        Sequence s(false);
        s.still(raised,true);
        for (int step=1;step<=4;++step) s.frame(step,step*37,false,raised,true);
        std::printf("    raised %d, top %u, moving %u, text %u\n",raised,s.top,s.bottom,s.hud.text_sample());
        if (raised) CHECK(!s.hud.text_sample());
        else CHECK(s.hud.text_sample()>100 && !s.bottom);
    }
}

TEST(hud_text_motion_visible_only_outside_an_opaque_strip) {
    Sequence s(false);
    s.still(false,true,true);
    for (int step=1;step<=3;++step) s.frame(step,step*17,false,false,true,true);
    std::printf("    opaque strip, top %u, moving %u, text %u\n",s.top,s.bottom,s.hud.text_sample());
    CHECK(s.hud.text_sample()>350 && s.top>=s.hud.text_sample() && !s.bottom);
}
