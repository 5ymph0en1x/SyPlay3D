// The sequential HDR path works in linear scRGB. A channel can be negative
// or several times 1.0, including in the background of an embedded label.
#include "check.h"
#include "relief/embedded_hud.h"
#include "relief_for_tests.h"
#include <DirectXPackedVector.h>
#include <cmath>

using namespace sj3d;
using namespace sj3d::test;
using namespace DirectX::PackedVector;

namespace {
struct Scrgb {
    int w, h;
    std::vector<HALF> rgba;
    std::vector<float> z;
    Scrgb(int width, int height) : w(width), h(height), rgba(w*h*4), z(w*h) {}
    void set(int at, float r, float g, float b) {
        rgba[4*at]=XMConvertFloatToHalf(r);
        rgba[4*at+1]=XMConvertFloatToHalf(g);
        rgba[4*at+2]=XMConvertFloatToHalf(b);
        rgba[4*at+3]=XMConvertFloatToHalf(1);
    }
    Texture colour() const {
        return make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,
                            D3D11_BIND_SHADER_RESOURCE,rgba.data(),w*8);
    }
    Texture depth() const {
        return make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R32_FLOAT,
                            D3D11_BIND_SHADER_RESOURCE,z.data(),w*4);
    }
};

std::vector<HALF> pixels(const Texture& tex) {
    const auto bytes=read_back(gpu().device.Get(),gpu().ctx.Get(),tex.tex.Get());
    std::vector<HALF> out(bytes.size()/2);
    std::memcpy(out.data(),bytes.data(),bytes.size());
    return out;
}
} // namespace

TEST(hdr_edges_moving_highlights_are_not_screen_ink) {
    // Thin sunlit edges, some with a depth step and some on the same rock.
    // No interface. The scene must reach projection with its full range.
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    Scrgb f(641,361);
    int wrong=0, changed=0;
    for (int n=0;n<6;++n) {
        for (int y=0;y<f.h;++y) for (int x=0;x<f.w;++x) {
            const int i=y*f.w+x, u=x+n*5;
            const bool sun=(u/3*31+y/3*17+(u/3)*(y/3))%23<7;
            f.z[i]=x>f.w/2 && sun ? .06f : .002f;
            if (sun && y>f.h/2) f.set(i,4.f,4.f,4.f);
            else if (sun) f.set(i,3.8f,3.15f,2.1f);
            else f.set(i,.17f,.12f,-.015f);
        }
        const auto c=f.colour(), z=f.depth();
        hud.separate(g.ctx.Get(),c.srv.Get(),z.srv.Get(),true,n+1);
        const auto scene=pixels(hud.scene());
        for (int i=0;i<f.w*f.h;++i) {
            wrong+=scene[i*4+3]!=0;
            changed+=std::memcmp(&scene[i*4],&f.rgba[i*4],3*sizeof(HALF))!=0;
        }
    }
    std::printf("    world pixels marked %d, changed %d\n",wrong,changed);
    CHECK(wrong==0 && changed==0);
}

TEST(hdr_edges_white_lettering_needs_two_distinct_originals) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    Scrgb f(641,361);
    int intended=0;
    for (int y=0;y<f.h;++y) for (int x=0;x<f.w;++x) {
        const int col=x-40, j=y-17, k=col%16, at=y*f.w+x;
        const bool ink=col>=0 && col<96 && k<10 && j>=0 && j<14 &&
                       (k<2 || k>=8 || j<2 || j>=12 || j==6 || j==7);
        intended+=ink;
        f.z[at]=.002f;
        const float c=ink ? 3.f : .04f;
        f.set(at,c,c,c);
    }
    const auto count=[&](uint64_t id) {
        const auto c=f.colour(), z=f.depth();
        hud.separate(g.ctx.Get(),c.srv.Get(),z.srv.Get(),true,id);
        const auto scene=pixels(hud.scene());
        int n=0;
        for (int i=0;i<f.w*f.h;++i) n+=scene[i*4+3]!=0;
        return n;
    };
    CHECK(count(1)==0);
    CHECK(count(1)==0);
    CHECK(count(2)==intended);
    for (int i=0;i<f.w*f.h;++i) f.set(i,.04f,.04f,.04f);
    CHECK(count(3)==0);
}

TEST(hdr_edges_keep_antialiased_text_in_both_eyes) {
    const auto& g=gpu();
    EmbeddedHud hud(g.device.Get(),shaders());
    ReliefRenderer renderer(g.device.Get(),shaders());
    Scrgb f(640,360);
    // Thin lettering over a moving background. The outermost samples of
    // the stroke blend with the current background, so they never stand still.
    const auto stroke=[](int x,int y) {
        if (x<37 || x>=229 || y<27 || y>=42) return false;
        const int col=(x-37)%16;
        return col<10 && (col==0 || col==9 || y==27 || y==34 || y==41);
    };
    const auto text=[&](int x,int y) {
        return stroke(x,y) || stroke(x-1,y) || stroke(x+1,y) || stroke(x,y-1) || stroke(x,y+1);
    };
    for (int n=1;n<=7;++n) {
        const float bg=n%2 ? .05f : .22f;
        for (int y=0;y<f.h;++y) for (int x=0;x<f.w;++x) {
            const int i=y*f.w+x;
            f.z[i]=n%2 ? .002f : .005f;
            const float a=stroke(x,y) ? 1.f : text(x,y) ? .35f : 0.f;
            f.set(i,bg+a*(2.5f-bg),bg+a*(2.f-bg),bg+a*(1.8f-bg));
        }
        const auto c=f.colour(), z=f.depth();
        auto* clean=hud.separate(g.ctx.Get(),c.srv.Get(),z.srv.Get(),true,n);
        if (n!=7) continue;
        const auto scene=pixels(hud.scene());
        renderer.render(g.ctx.Get(),clean,z.srv.Get(),true,{});
        hud.restore(g.ctx.Get(),c.srv.Get(),renderer);
        int missed=0, remaining=0, ghosts=0;
        for (int i=0;i<f.w*f.h;++i) {
            missed+=text(i%f.w,i/f.w) && !scene[4*i+3];
            remaining+=std::abs(XMConvertHalfToFloat(scene[4*i])-bg)>.005f;
        }
        for (int eye : {0,1}) {
            const auto view=pixels(renderer.eye(eye));
            for (int i=0;i<f.w*f.h;++i) {
                // Ink is restored exactly. Weighted means in the background
                // can differ by one half-float rounding step.
                if (text(i%f.w,i/f.w))
                    ghosts+=std::memcmp(&view[i*4],&f.rgba[i*4],3*sizeof(HALF))!=0;
                else for (int k=0;k<3;++k)
                    ghosts+=std::abs(XMConvertHalfToFloat(view[i*4+k])-bg)>.0001f;
            }
        }
        std::printf("    missed %d, traces behind text %d, wrong pixels in both eyes %d\n",
                    missed,remaining,ghosts);
        CHECK(missed==0 && remaining==0 && ghosts==0);
    }
}

TEST(hdr_edges_release_a_held_plane_when_the_highlight_moves) {
    const auto& g=gpu();
    SteadyDepth steady(g.device.Get(),shaders());
    Scrgb f(16,16);
    const int at=8*f.w+8;
    for (int i=0;i<f.w*f.h;++i) {
        f.set(i,1.2f,1.2f,1.2f);
        f.z[i]=.002f;
    }
    for (int n=0;n<=13;++n) {
        if (n==13) f.set(at,4.f,4.f,4.f);
        f.z[at]=n<13 && n%3 ? .004f : .002f;
        const auto c=f.colour(), z=f.depth();
        auto* out=steady.process(g.ctx.Get(),z.srv.Get(),c.srv.Get(),true,n+1,1000.+16*n);
        ComPtr<ID3D11Resource> res;
        ComPtr<ID3D11Texture2D> t;
        out->GetResource(&res);
        check(res.As(&t),"steady HDR");
        if (n==12) CHECK(std::abs(grab_floats(t.Get())[at]-.004f)<.00001f);
        if (n==13) CHECK(grab_floats(t.Get())[at]==f.z[at]);
    }
}

TEST(hdr_edges_a_bright_opening_does_not_make_its_own_light) {
    // Two thin bars, bright background, no mixed colours. A trimmed mean
    // must give the same answer when every background sample is identical.
    const auto& g=gpu();
    ReliefRenderer renderer(g.device.Get(),shaders());
    Scrgb f(640,32);
    for (int i=0;i<f.w*f.h;++i) {
        const int x=std::abs(i%f.w-320);
        const bool bar=x>=4 && x<=6;
        f.z[i]=bar ? .09f : .002f;
        if (bar) f.set(i,.1f,.1f,.1f);
        else f.set(i,4.f,2.f,-.02f);
    }
    const auto c=f.colour(), z=f.depth();
    ReliefSettings s;
    s.relief=.035f;
    renderer.render(g.ctx.Get(),c.srv.Get(),z.srv.Get(),true,s);
    const auto own=pixels(renderer.own_layer());
    const int i=(16*f.w+319)*4;
    std::printf("    source 4, reconstructed %.3f\n",XMConvertHalfToFloat(own[i]));
    for (int k=0;k<3;++k)
        CHECK(std::abs(XMConvertHalfToFloat(own[i+k])-XMConvertHalfToFloat(f.rgba[i+k]))<.001f);
}
