#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <cstdlib>
#include <cstring>

#include <DirectXPackedVector.h>
#include "check.h"
#include "core/capture.h"
#include "core/layout.h"
#include "core/paths.h"
#include "relief/embedded_hud.h"
#include "relief/packer.h"
#include "relief_for_tests.h"
#include "scene/scene.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

// A picture with one flat nearness, and colours that tell every column apart.
struct Flat {
    Texture color, depth;
    Image image;
    Flat(uint32_t w, uint32_t h, float q) {
        image = {w, h, std::vector<uint8_t>(size_t(w) * h * 4)};
        std::vector<float> z(size_t(w) * h, q);
        for (uint32_t y = 0; y < h; ++y)
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t* p = &image.px[(size_t(y) * w + x) * 4];
                p[0] = uint8_t(x * 5);
                p[1] = uint8_t(x / 2 + y);
                p[2] = uint8_t(x * 3 + y * 7);
                p[3] = 255;
            }
        color = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                             D3D11_BIND_SHADER_RESOURCE, image.px.data(), w * 4);
        depth = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R32_FLOAT,
                             D3D11_BIND_SHADER_RESOURCE, z.data(), w * 4);
    }
};

Scene& scene() {
    static Scene s(gpu().device.Get(), shaders());
    return s;
}

constexpr uint32_t kW = 1280, kH = 720;
constexpr float kScreen = 4.0f;   // metres

// The scene's true distances stay under the comfort knee with these.
ReliefSettings true_geometry(float relief) {
    ReliefSettings s;
    s.relief = relief;
    s.convergence_q = Scene::nearness_of(kScreen);
    s.soft = s.hard = 0.06f;
    return s;
}

double psnr(double squared, double count) {
    return count > 0 && squared > 0 ? 10.0 * std::log10(65025.0 * count / squared)
                                    : 99.0;
}

struct Score {
    double all = 0, contours = 0;   // dB, over what the game's picture shows
    double hidden = 0;              // dB, over what it does not
    double invented = 0;            // share of the picture
};

// `band` marks the pixels within four columns of a contour of the TRUE eye;
// `judge` is the eye whose alpha says which pixels the picture did not show, the
// same for every method compared.
Score score(const Image& eye, const Image& truth, const std::vector<bool>& band,
            const Image& judge) {
    double s_all = 0, n_all = 0, s_band = 0, n_band = 0, s_hidden = 0, holes = 0;
    for (size_t i = 0; i < size_t(eye.w) * eye.h; ++i) {
        double e = 0;
        for (int c = 0; c < 3; ++c) {
            const double d = double(eye.px[4 * i + c]) - truth.px[4 * i + c];
            e += d * d / 3.0;
        }
        if (judge.px[4 * i + 3] < 255) {
            s_hidden += e;
            ++holes;
            continue;
        }
        s_all += e;
        ++n_all;
        if (band[i]) {
            s_band += e;
            ++n_band;
        }
    }
    return {psnr(s_all, n_all), psnr(s_band, n_band), psnr(s_hidden, holes),
            holes / (n_all + holes)};
}

std::vector<bool> contour_band(const std::vector<float>& q, uint32_t w, uint32_t h,
                               float relief) {
    const float px = relief * float(w) / Scene::nearness_of(kScreen);
    std::vector<bool> band(size_t(w) * h);
    for (int y = 0; y < int(h); ++y)
        for (int x = 1; x + 2 < int(w); ++x) {
            const float* r = &q[size_t(y) * w];
            const float a = r[x - 1] * px, b = r[x] * px, c = r[x + 1] * px,
                        d = r[x + 2] * px;
            if (std::fabs(c - b) > 0.75f && std::fabs(2 * b - a - c) > 0.75f &&
                std::fabs(2 * c - d - b) > 0.75f)
                for (int k = (std::max)(x - 3, 0); k <= (std::min)(x + 4, int(w) - 1); ++k)
                    band[size_t(y) * w + k] = true;
        }
    return band;
}

}  // namespace

// ---- the test scene itself ----------------------------------------------------

TEST(scene_depth_is_near_over_z_both_ways) {
    SceneView v;
    v.only_floor = true;
    v.reversed = true;
    scene().render(gpu().ctx.Get(), 64, 36, v);
    const auto q = grab_floats(scene().depth().tex.Get());
    v.reversed = false;
    scene().render(gpu().ctx.Get(), 64, 36, v);
    const auto hw = grab_floats(scene().depth().tex.Get());
    // Bottom row: the ray leaves at (35.5 - 18) / 64 / focal downwards.
    const float z = 1.2f / ((35.5f - 18.0f) / 64.0f / Scene::kFocal);
    CHECK_MSG(std::fabs(q[35 * 64] - Scene::kNear / z) < 1e-6f, "%g", q[35 * 64]);
    float gap = 0;
    for (size_t i = 0; i < q.size(); ++i)
        gap = (std::max)(gap, std::fabs(1.0f - hw[i] - q[i]));
    CHECK_MSG(gap < 1e-6f, "%g", gap);
    CHECK(q[0] == 0.0f && hw[0] == 1.0f);   // the sky
}

TEST(scene_true_eyes_follow_the_convention) {
    // The crate's front, at 4.2 m, against the screen plane at 2 m, 4.2 m and
    // 9 m: behind, on, and in front of the screen.
    const auto crate_left_edge = [](float eye, float screen) {
        SceneView v;
        v.reversed = true;
        v.eye_offset = eye;
        v.screen_depth = screen;
        scene().render(gpu().ctx.Get(), kW, kH, v);
        const auto q = grab_floats(scene().depth().tex.Get());
        const float want = Scene::nearness_of(4.2f);
        const int y = int(kH / 2 + 0.9f / 4.2f * Scene::kFocal * kW);
        for (int x = 1; x < int(kW); ++x)
            if (std::fabs(q[size_t(y) * kW + x] - want) < 1e-5f) return x;
        return -1;
    };
    const float b = 0.12f;
    for (const float screen : {2.0f, 4.2f, 9.0f}) {
        const int left = crate_left_edge(-b / 2, screen);
        const int right = crate_left_edge(+b / 2, screen);
        const float want = Scene::kFocal * b * (1 / 4.2f - 1 / screen) * kW;
        CHECK_MSG(left > 0 && right > 0 && std::fabs(left - right - want) <= 1.5f,
                  "screen %.1f m: %d - %d, want %.1f", screen, left, right, want);
    }
}

// ---- the relief -----------------------------------------------------------------

TEST(relief_zero_gives_the_picture_back) {
    SceneView v;
    v.reversed = v.hud = v.weapon = true;
    scene().render(gpu().ctx.Get(), 640, 360, v);
    const Image source = grab(scene().color().tex.Get());
    ReliefSettings s;
    s.relief = 0.0f;
    const Rendered r = run(scene().color().srv.Get(), scene().depth().srv.Get(), true, s);
    CHECK_MSG(worst(r.left, source) <= 1, "left: %d", worst(r.left, source));
    CHECK_MSG(worst(r.right, source) <= 1, "right: %d", worst(r.right, source));
}

TEST(relief_flat_picture_moves_as_a_whole) {
    ReliefSettings s;
    s.relief = 0.05f;            // 16 px of 320
    s.convergence_q = 0.1f;
    s.soft = s.hard = 0.06f;
    struct { float q; int shift; } const cases[] = {
        {0.0f, -8}, {0.1f, 0}, {0.15f, 4},   // D = 16 * (q / q0 - 1), halved
    };
    for (const auto& c : cases) {
        const Flat flat(320, 8, c.q);
        const Rendered r = run(flat.color.srv.Get(), flat.depth.srv.Get(), true, s);
        int off = 0;
        for (int x = 20; x < 300; ++x)
            for (int k = 0; k < 3; ++k) {
                off = (std::max)(off, std::abs(r.left.at(x + c.shift, 3)[k] -
                                               flat.image.at(x, 3)[k]));
                off = (std::max)(off, std::abs(r.right.at(x - c.shift, 3)[k] -
                                               flat.image.at(x, 3)[k]));
            }
        CHECK_MSG(off <= 1, "q %.2f: off by %d codes", c.q, off);
    }
}

TEST(relief_near_object_never_exceeds_the_comfort_limit) {
    ReliefSettings s;            // the defaults
    for (const float q : {0.02f, 0.1f, 0.5f, 1.0f}) {
        const Flat flat(640, 8, q);
        const Rendered r = run(flat.color.srv.Get(), flat.depth.srv.Get(), true, s);
        const float d = r.disparity[640 * 3 + 320] / 640.0f;
        CHECK_MSG(d <= s.hard && d >= -s.relief, "q %.2f: %.4f", q, d);
        CHECK(r.left.at(320, 3)[3] == 255);
    }
}

TEST(relief_a_fleeing_floor_is_never_cut) {
    SceneView v;
    v.only_floor = v.reversed = true;
    v.screen_depth = kScreen;
    scene().render(gpu().ctx.Get(), kW, kH, v);
    const Rendered r = run(scene().color().srv.Get(), scene().depth().srv.Get(), true,
                           true_geometry(0.02f));
    int steps = 0, holes = 0;
    const int side = 48;         // the picture's own sides are another matter
    for (int y = 0; y < int(kH); ++y)
        for (int x = side; x < int(kW) - side; ++x) {
            steps += r.info[size_t(y) * kW + x] != 0;
            holes += r.left.at(x, y)[3] < 255 || r.right.at(x, y)[3] < 255;
        }
    CHECK_MSG(steps == 0 && holes == 0, "%d steps, %d holes", steps, holes);
    // ... and there was a floor: the sky at the top, the screen plane at the bottom.
    CHECK(r.disparity[600] < -25.0f && r.disparity[(kH - 1) * kW + 600] > 0.5f);
}

TEST(relief_openings_require_two_matching_rows_across_group_boundary) {
    // Test the projected surface separately, including the boundary
    // between adjacent 8x8 groups. Red here is intentionally above SDR.
    constexpr int w=16,h=16;
    struct Pixel { float r,g,b,d; };
    std::vector<Pixel> input(w*h,{.3f,.3f,.3f,-6.f});
    for (int x=0;x<w;x++) input[8*w+x]={4.f,.1f,.1f,-6.f};
    input[8*w+1].d=4096.f;     // measured
    input[7*w+2].d=4096.f;     // adjacent measured row
    input[9*w+3].d=5.f;        // other surface
    input[7*w+4].r=4.f;        // coherent detail
    auto* dev=gpu().device.Get();
    auto* ctx=gpu().ctx.Get();
    auto source=make_texture(dev,w,h,DXGI_FORMAT_R32G32B32A32_FLOAT,
                             D3D11_BIND_SHADER_RESOURCE,input.data(),w*sizeof(Pixel));
    std::vector<float> red(w*h,4.f);
    auto eye=make_texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,
                          D3D11_BIND_UNORDERED_ACCESS,red.data(),w*sizeof(float));
    struct Constants {
        int size[4]={w,h};
        float fields[8]={};
        float step=.75f,tail[31]={};
    } constants;
    static_assert(sizeof(Constants)==176);
    D3D11_BUFFER_DESC desc{sizeof(Constants),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA data{&constants};
    ComPtr<ID3D11Buffer> cb;
    check(dev->CreateBuffer(&desc,&data,&cb),"opening constants");
    const auto cs=shaders().compute(dev,"relief.hlsl","CS_Openings");
    ctx->ClearState();
    ctx->CSSetConstantBuffers(0,1,cb.GetAddressOf());
    ctx->CSSetShaderResources(5,1,source.srv.GetAddressOf());
    ctx->CSSetUnorderedAccessViews(0,1,eye.uav.GetAddressOf(),nullptr);
    ctx->CSSetShader(cs.Get(),nullptr,0);
    ctx->Dispatch(2,2,1);
    ctx->ClearState();
    auto out=grab_floats(eye.tex.Get());
    for (int x=0;x<w;x++) {
        const bool real=x>=1 && x<=4;
        CHECK(std::abs(out[8*w+x]-(real ? 4.f : .3f))<.001f);
    }
}

TEST(relief_isolated_row_does_not_repeat_in_an_opening) {
    constexpr int w=640,h=96;
    std::vector<float> z(w*h);
    std::vector<uint8_t> rgb(w*h*4,255);
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const bool front=x>=160 && x<480;
        z[y*w+x]=front ? .02f : 0.f;
        // A short mark is visible in the background on either side.
        // Project both real marks. Neither should echo into the gap.
        const bool mark=y==48 && ((x>=146 && x<=153) || (x>=486 && x<=493));
        for (int c=0;c<3;c++) rgb[4*(y*w+x)+c]=front ? 12 : mark ? 30 : 170;
    }
    const auto tex=make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                                D3D11_BIND_SHADER_RESOURCE,rgb.data(),w*4);
    const auto depth=make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R32_FLOAT,
                                  D3D11_BIND_SHADER_RESOURCE,z.data(),w*4);
    auto s=true_geometry(16.f/w);
    s.convergence_q=.01f;
    for (bool economy:{false,true}) {
        s.economy=economy;
        auto r=run(tex.srv.Get(),depth.srv.Get(),true,s);
        for (const Image* eye:{&r.left,&r.right}) {
            int restored=0,echoes=0,marks=0;
            for (int x=120;x<520;x++) {
                const auto* p=eye->at(x,48);
                if (p[3]<32) { ++restored; if (p[0]<120) ++echoes; }
                if (p[3]>245 && p[0]>=29 && p[0]<=31) ++marks;
            }
            std::printf("    opening %d px, echoes %d, original marks %d px\n",restored,echoes,marks);
            CHECK(restored>=12 && echoes==0 && marks>=8);
        }
    }
}

TEST(relief_guided_steps_at_fractional_resolution) {
    // Alternate the subpixel phase of a 58% depth grid against HDR
    // silhouettes. Test both sides of each step, with and without a
    // colour cue. A moving highlight on a single plane has no authority.
    constexpr int w=2560,h=1440,dw=1488,dh=836;
    std::vector<float> z(dw*dh);
    for (int y=0;y<dh;++y) for (int x=0;x<dw;++x)
        z[y*dw+x]=((x/93+y/209)&1) ? .015f : .005f;
    const auto depth=make_texture(gpu().device.Get(),dw,dh,DXGI_FORMAT_R32_FLOAT,
                                  D3D11_BIND_SHADER_RESOURCE,z.data(),dw*4);
    ReliefRenderer renderer(gpu().device.Get(),shaders());
    ReliefSettings s;
    s.relief=8.f/w;
    s.convergence_q=.01f;
    s.soft=s.hard=.06f;
    std::vector<uint16_t> rgb(size_t(w)*h*4,0x3c00);
    for (int shift:{-1,0,1,2}) {
        const bool blank=shift==2;
        const int offset=blank ? 0 : shift;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const size_t i=(y*w+x)*4;
            bool near_pixel=((std::max(0,x-offset)/160+std::max(0,y-offset)/360)&1)!=0;
            // FP16 4.0 and .125. The thin reflection belongs to a wall.
            rgb[i]=rgb[i+1]=rgb[i+2]=!blank && (near_pixel || x%160==40) ? 0x4400 : 0x3000;
        }
        auto colour=make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,
                                 D3D11_BIND_SHADER_RESOURCE,rgb.data(),8*w);
        renderer.render(gpu().ctx.Get(),colour.srv.Get(),depth.srv.Get(),true,s);
        const auto d=grab_floats(renderer.disparity().tex.Get());
        int wrong=0,checked=0,contours=0;
        for (int y=8;y<h-8;++y) for (int x=96;x<w-96;++x) {
            const bool edge_x=(x+3)%160<6,edge_y=(y+3)%360<6;
            if (edge_x && edge_y) continue;
            const bool near_pixel=(((x-offset)/160+(y-offset)/360)&1)!=0;
            if (edge_x || edge_y) ++contours;
            ++checked;
            wrong+=!(std::abs(d[y*w+x]-(near_pixel ? 4.f : -4.f))<.01f);
        }
        std::printf("    HDR shift %+d blank %d: %d wrong, %d contour pixels, %d total\n",
                    offset,int(blank),wrong,contours,checked);
        CHECK(wrong==0);
    }
}

TEST(relief_a_smaller_jittered_depth_leaves_no_contour_behind) {
    // An upscaler's depth: 58% of the picture, sampled at a point that moves
    // inside its pixel from one picture to the next, under a colour that is
    // smoothed and does not move. The depth's contour falls up to one of ITS
    // pixels away from the colour's, and a thin blade is caught in one row and
    // missed in the next. Whatever the phase, a dark blade against a bright sky
    // must leave none of its edge behind in the sky, and stay whole itself.
    constexpr int w=1280,h=720,dw=744,dh=418;
    constexpr float kFar=200.f,kNear=24.f,kNearD=-13.f,kReliefPx=38.4f;
    ReliefRenderer renderer(gpu().device.Get(),shaders());
    ReliefSettings s;
    s.relief=kReliefPx/w;
    s.convergence_q=.01f;
    s.soft=s.hard=.06f;
    const float near_q=s.convergence_q*(1.f+kNearD/kReliefPx);
    // A broad blade, then a spike a few pixels across; edges smoothed over two
    // pixels, then over three; held upright, then lying down: one pixel of the
    // depth up or down is then several pixels of the picture along a row.
    struct Blade { float half,soft; bool lying,night; };
    // Then a strand of four pixels: the depth has two of them for it at most, and
    // holes where it has none. Last the same at night, in an HDR picture whose
    // values are light itself: a sky of 2 nits behind a blade of a quarter of one,
    // as plain to the eye as by day and a tenth of a code apart.
    for (const Blade blade:{Blade{30,1,false},{30,1.5f,false},{3,1,false},{3,1.5f,false},
                            {30,1.5f,true},{4,1.5f,true},{2,1,false},{2,1,true},
                            {30,1.5f,false,true},{4,1.5f,true,true},{2,1,true,true}}) {
        const float half=blade.half,soft=blade.soft;
        // What one level of the daylight picture is worth in the night one.
        const float unit=.025f/kFar;
        const auto distance=[&](float x,float y,float shift) {
            x-=w*.5f+shift;
            y-=h*.5f;
            return blade.lying ? std::abs(y-.5f*x)/std::sqrt(1.25f)-half
                               : std::abs(x-.3f*y)/std::sqrt(1.09f)-half;
        };
        std::vector<uint8_t> rgba(size_t(w)*h*4,255);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const float cover=std::clamp(.5f-.5f*distance(x+.5f,y+.5f,0)/soft,0.f,1.f);
            const auto v=uint8_t(std::lround(kFar+(kNear-kFar)*cover));
            std::fill_n(&rgba[(size_t(y)*w+x)*4],3,v);
        }
        std::vector<uint16_t> light(blade.night ? rgba.size() : 0);
        for (size_t i=0;i<light.size();++i)
            light[i]=DirectX::PackedVector::XMConvertFloatToHalf(i%4==3 ? 1.f : rgba[i]*unit);
        const auto colour=blade.night
            ? make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,
                           D3D11_BIND_SHADER_RESOURCE,light.data(),w*8)
            : make_texture(gpu().device.Get(),w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                           D3D11_BIND_SHADER_RESOURCE,rgba.data(),w*4);
        // An eye's green, in the levels of the daylight picture.
        const auto level=[&](const Image& seen,int x,int y) {
            if (!blade.night) return float(seen.at(x,y)[1]);
            uint16_t half_float;
            std::memcpy(&half_float,&seen.px[(size_t(y)*w+x)*8+2],2);
            return DirectX::PackedVector::XMConvertHalfToFloat(half_float)/unit;
        };
        const auto left_behind=[&](int zw,int zh,float jx,float jy) {
            std::vector<float> z(size_t(zw)*zh);
            for (int y=0;y<zh;++y) for (int x=0;x<zw;++x)
                z[size_t(y)*zw+x]=distance((x+.5f+jx)*w/zw,(y+.5f+jy)*h/zh,0)<0 ? near_q : .0001f;
            const auto depth=make_texture(gpu().device.Get(),zw,zh,DXGI_FORMAT_R32_FLOAT,
                                          D3D11_BIND_SHADER_RESOURCE,z.data(),zw*4);
            renderer.restart();
            renderer.render(gpu().ctx.Get(),colour.srv.Get(),depth.srv.Get(),true,s);
            int count=0;
            for (int eye=0;eye<2;++eye) {
                const Image seen=grab(renderer.eye(eye).tex.Get());
                // The left eye sees a point at x + D/2, the right one at x - D/2.
                const float shift=(eye ? -.5f : .5f)*kNearD;
                for (int y=8;y<h-8;++y) for (int x=w/4;x<3*w/4;++x) {
                    // Away from where the blade's soft edge truly is: sky, or blade.
                    const float d=distance(x+.5f,y+.5f,shift);
                    // An eighth of the range: what shows as a line in the sky.
                    if (d>=soft+2.f) count+=kFar-level(seen,x,y)>32.f;
                    // The heart of a strand is all there is of it: no hole there.
                    if (d<=(half<3.f ? -1.5f : -soft-2.f)) count+=level(seen,x,y)-kNear>32.f;
                }
            }
            return count;
        };
        for (const bool economy:{false,true}) {
            s.economy=economy;
            // The reference: a depth the size of the picture, where the colour is.
            const int whole=left_behind(w,h,0,0);
            int worst=0;
            for (const auto [jx,jy]:{std::pair{-.45f,-.45f},{0.f,0.f},{.45f,.45f},{-.45f,.45f},{.45f,-.45f}})
                worst=(std::max)(worst,left_behind(dw,dh,jx,jy));
            std::printf("    blade %.0f px %s%s, edge %.0f px, economy %d: %d pixels out of place "
                        "with a whole depth, at worst %d with a smaller one\n",2*half,
                        blade.lying ? "lying" : "upright",blade.night ? " at night" : "",
                        2*soft,int(economy),whole,worst);
            // The economy's soft edge is a pixel narrower: it may miss the widest
            // misplacement of a lying contour, here and there.
            CHECK_MSG(whole==0 && worst<=(economy ? 160 : 0),
                      "blade %.0f px %s%s, edge %.0f px, economy %d",2*half,
                      blade.lying ? "lying" : "upright",blade.night ? " at night" : "",
                      2*soft,int(economy));
        }
    }
}

TEST(relief_a_steep_wall_is_never_cut) {
    // A wall whose disparity changes by 1.5 px per pixel: far over the step
    // threshold, and still one surface.
    const uint32_t w = 640, h = 8;
    const Flat flat(w, h, 0.0f);
    ReliefSettings s;
    s.relief = 0.02f;
    s.convergence_q = 0.01f;     // D = 12.8 * (q / 0.01 - 1) px
    s.soft = s.hard = 0.06f;
    std::vector<float> q(size_t(w) * h);
    for (size_t i = 0; i < q.size(); ++i) {
        const int x = int(i % w);
        q[i] = 0.01f + 0.01f / 12.8f * 1.5f * float(std::clamp(x - 320, -8, 8));
    }
    const Texture depth = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R32_FLOAT,
                                       D3D11_BIND_SHADER_RESOURCE, q.data(), w * 4);
    const Rendered r = run(flat.color.srv.Get(), depth.srv.Get(), true, s);
    int cut = 0;
    for (int x = 0; x < int(w); ++x) cut += r.info[3 * w + x] & 1;
    CHECK_MSG(cut == 0, "%d steps", cut);
}

TEST(relief_is_the_same_with_either_depth) {
    SceneView v;
    v.weapon = true;
    v.screen_depth = kScreen;
    v.reversed = true;
    scene().render(gpu().ctx.Get(), 640, 360, v);
    const Rendered a = run(scene().color().srv.Get(), scene().depth().srv.Get(), true,
                           ReliefSettings{});
    v.reversed = false;
    scene().render(gpu().ctx.Get(), 640, 360, v);
    const Rendered b = run(scene().color().srv.Get(), scene().depth().srv.Get(), false,
                           ReliefSettings{});
    // Rounding may move a pixel sitting exactly on a threshold.
    int off = 0;
    for (size_t i = 0; i < a.left.px.size(); ++i)
        off += std::abs(a.left.px[i] - b.left.px[i]) > 1 ||
               std::abs(a.right.px[i] - b.right.px[i]) > 1;
    CHECK_MSG(off < 40, "%d values differ", off);
}

TEST(relief_against_the_two_true_eyes) {
    const float relief = 0.02f;
    const float b = Scene::baseline_for(relief, kScreen);
    SceneView v;
    v.screen_depth = kScreen;
    v.reversed = true;
    Image truth[2];
    std::vector<bool> band[2];
    for (int eye = 0; eye < 2; ++eye) {
        v.eye_offset = eye == 0 ? -b / 2 : b / 2;
        scene().render(gpu().ctx.Get(), kW, kH, v);
        truth[eye] = grab(scene().color().tex.Get());
        band[eye] = contour_band(grab_floats(scene().depth().tex.Get()), kW, kH, relief);
    }
    v.eye_offset = 0.0f;
    scene().render(gpu().ctx.Get(), kW, kH, v);
    const Image source = grab(scene().color().tex.Get());

    const Rendered reference = run(scene().color().srv.Get(),
                                   scene().depth().srv.Get(), true,
                                   true_geometry(relief));
    const auto judge = [&](const char* name, const ReliefSettings& s) {
        const Rendered r = run(scene().color().srv.Get(), scene().depth().srv.Get(),
                               true, s);
        const Score l = score(r.left, truth[0], band[0], reference.left);
        const Score e = score(r.right, truth[1], band[1], reference.right);
        std::printf("    %-12s seen %.1f / %.1f dB, contours %.1f / %.1f dB, "
                    "hidden %.1f / %.1f dB (%.2f / %.2f %%)\n",
                    name, l.all, e.all, l.contours, e.contours, l.hidden, e.hidden,
                    100 * l.invented, 100 * e.invented);
        if (const char* out = std::getenv("SJ3D_TEST_OUT")) {
            const std::filesystem::path dir(out);
            save_png(dir / (std::string(name) + "_left.png"), kW, kH, r.left.px.data());
            save_png(dir / (std::string(name) + "_right.png"), kW, kH,
                     r.right.px.data());
        }
        return Score{(std::min)(l.all, e.all), (std::min)(l.contours, e.contours),
                     (std::min)(l.hidden, e.hidden), (std::max)(l.invented, e.invented)};
    };
    if (const char* out = std::getenv("SJ3D_TEST_OUT")) {
        const std::filesystem::path dir(out);
        save_png(dir / "truth_left.png", kW, kH, truth[0].px.data());
        save_png(dir / "truth_right.png", kW, kH, truth[1].px.data());
        save_png(dir / "source.png", kW, kH, source.px.data());
    }
    ReliefSettings s = true_geometry(relief);
    const Score ours = judge("two_layers", s);
    s.two_layers = false;
    const Score hard = judge("hard_cut", s);
    s.fixed_point = true;
    const Score former = judge("fixed_point", s);
    CHECK(ours.all >= 32.0);
    CHECK(ours.contours > former.contours + 3.0);
    CHECK(ours.contours > hard.contours);
    CHECK(ours.invented < 0.05);
    CHECK(ours.hidden > 22.0);            // invented, not wrong
}

// Where the game's picture had a contour, its far side keeps some of the near
// side's colour. The near side moves away, and what was not taken back shows on
// its own, in places where the true eye has nothing: that is what is judged here,
// three pixels deep, for the contours crossed along a row and along a column.
struct Residue {
    std::vector<bool> beside, above;
};
Residue residue(const std::vector<float>& q, uint32_t w, uint32_t h, float relief,
                float eye_sign) {
    Residue r{std::vector<bool>(size_t(w) * h), std::vector<bool>(size_t(w) * h)};
    const auto d = [&](int x, int y) {
        return relief * float(w) * (q[size_t(y) * w + x] / Scene::nearness_of(kScreen) - 1);
    };
    const auto mark = [&](std::vector<bool>& where, int x, int y) {
        const int at = int(std::lround(x + 0.5f * eye_sign * d(x, y)));
        if (at >= 0 && at < int(w)) where[size_t(y) * w + at] = true;
    };
    for (int y = 4; y + 4 < int(h); ++y)
        for (int x = 4; x + 4 < int(w); ++x)
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                // From far to near, by more than any surface does here.
                if (d(x + dx, y + dy) - d(x, y) < 3.0f) continue;
                for (int k = 0; k < 3; ++k)
                    if (std::fabs(d(x - k * dx, y - k * dy) - d(x, y)) < 3.0f)
                        mark(dy ? r.above : r.beside, x - k * dx, y - k * dy);
            }
    for (size_t i = 0; i < r.above.size(); ++i)
        if (r.beside[i]) r.above[i] = false;
    return r;
}

TEST(relief_of_a_picture_smoothed_over_time) {
    // Prey, December 2026: edges spread over three to four pixels, and a depth
    // taken up to half a pixel away from where the colour says the edge is.
    const float relief = 0.02f;
    const float b = Scene::baseline_for(relief, kScreen);
    const auto measure = [&](const ReliefSettings& s, const char* name) {
        double sums[3] = {};
        constexpr float kJitter[4][2] = {{0.4f, 0.4f}, {-0.4f, 0.3f}, {0.3f, -0.4f},
                                         {-0.3f, -0.3f}};
        for (const auto& jitter : kJitter) {
            SceneView v;
            v.screen_depth = kScreen;
            v.reversed = true;
            v.weapon = true;
            v.spread = 2.2f;
            Image truth[2];
            for (int eye = 0; eye < 2; ++eye) {
                v.eye_offset = eye == 0 ? -b / 2 : b / 2;
                scene().render(gpu().ctx.Get(), kW, kH, v);
                truth[eye] = grab(scene().color().tex.Get());
            }
            v.eye_offset = 0.0f;
            v.jitter_x = jitter[0];
            v.jitter_y = jitter[1];
            scene().render(gpu().ctx.Get(), kW, kH, v);
            const auto q = grab_floats(scene().depth().tex.Get());
            const Rendered r = run(scene().color().srv.Get(), scene().depth().srv.Get(),
                                   true, s);
            for (int eye = 0; eye < 2; ++eye) {
                const Image& got = eye ? r.right : r.left;
                const Residue where = residue(q, kW, kH, relief, eye ? -1.0f : 1.0f);
                const std::vector<bool> none(where.beside.size());
                sums[0] += score(got, truth[eye], none, got).all / 8;
                sums[1] += score(got, truth[eye], where.beside, got).contours / 8;
                sums[2] += score(got, truth[eye], where.above, got).contours / 8;
                if (const char* out = std::getenv("SJ3D_TEST_OUT"); out && &jitter == kJitter)
                    save_png(std::filesystem::path(out) /
                                 (std::string("smoothed_") + name + (eye ? "_right" : "_left") +
                                  ".png"),
                             kW, kH, got.px.data());
            }
        }
        std::printf("    %-12s seen %.1f dB, left behind beside a contour %.1f dB, "
                    "above or below one %.1f dB\n",
                    name, sums[0], sums[1], sums[2]);
        return std::array<double, 3>{sums[0], sums[1], sums[2]};
    };
    ReliefSettings s = true_geometry(relief);
    const auto ours = measure(s, "two_layers");
    s.two_layers = false;
    const auto hard = measure(s, "hard_cut");
    CHECK(ours[0] > hard[0]);
    CHECK(ours[1] > 34.5 && ours[2] > 35.4);
}

// ---- the signals ------------------------------------------------------------------

namespace {

Image packed(Signal signal, ID3D11ShaderResourceView* left, ID3D11ShaderResourceView* right) {
    Gpu& g = gpu();
    static Packer packer(g.device.Get(), shaders());
    const SignalLayout& l = layout_of(signal);
    const Texture target =
        make_texture(g.device.Get(), l.width, l.height,
                     DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D11_BIND_RENDER_TARGET);
    packer.render(g.ctx.Get(), target.rtv.Get(), signal, left, right);
    return grab(target.tex.Get());
}

Image packed(Signal signal, const Texture& left, const Texture& right) {
    return packed(signal, left.srv.Get(), right.srv.Get());
}

// Private captures, same path as sj3d_still. Measure the cyan stroke at
// its foreground projection and at the unwanted background projection.
void replay_star_foreground() {
    const auto& g = gpu();
    EmbeddedHud hud(g.device.Get(), shaders());
    ReliefRenderer renderer(g.device.Get(), shaders());
    ReliefSettings s;
    s.follow = true;
    s.convergence_q = 0.02226788f;
    int number = 0;
    for (const char* file : {"capture_20261214_011500_617.sj3d", "capture_20261214_011525_035.sj3d"}) {
        FrameData f;
        std::string err;
        if (!load_frame(captures() / "StarRuptureGameSteam-Win64-Shipping" / file, f, err) ||
            f.width != 2560 || f.height != 1440 || !f.layout.reversed ||
            f.color_space != ColorSpace::Sdr || !f.clean.empty() || !f.layer.empty()) {
            CHECK_MSG(false, "unexpected StarRupture capture %s: %s", file, err.c_str());
            return;
        }
        const auto in = upload_frame(g.device.Get(), f);
        auto* scene = hud.separate(g.ctx.Get(), in.color.srv.Get(), in.depth.srv.Get(), true, ++number);
        renderer.restart();
        renderer.render(g.ctx.Get(), scene, in.depth.srv.Get(), f.layout, s);
        hud.restore(g.ctx.Get(), in.color.srv.Get(), renderer);
        const auto image = packed(Signal::Fp1080, renderer.eye_linear(0), renderer.eye_linear(1));
        for (int eye : {0, 1}) {
            const auto count = [&](int cx) {
                int n = 0;
                const int cy = (number == 1 ? 635 : 650) + layout_of(Signal::Fp1080).eye[eye].y;
                for (int j = cy - 7; j <= cy + 7; ++j)
                    for (int i = cx - 11; i <= cx + 11; ++i) {
                        const auto* p = image.at(i, j);
                        n += (p[1] + p[2]) / 2 - p[0] > 12;
                    }
                return n;
            };
            const int ghost = count(eye ? 1156 : 1130);
            const int mark = count(eye ? 1129 : 1160);
            std::printf("    %s eye %d: residual %d, mark %d\n", file, eye, ghost, mark);
            CHECK(ghost <= 7 && mark >= 37);
        }
    }
}
const auto star_replay = [] {
    if (std::getenv("SJ3D_STAR_REPLAY"))
        Register("relief_star_foreground_replay", replay_star_foreground);
    return true;
}();

Texture painted(uint32_t w, uint32_t h, uint32_t even, uint32_t odd) {
    std::vector<uint32_t> px(size_t(w) * h);
    for (size_t i = 0; i < px.size(); ++i) px[i] = ((i % w + i / w) & 1) ? odd : even;
    return make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                        D3D11_BIND_SHADER_RESOURCE, px.data(), w * 4);
}

constexpr uint32_t kRed = 0xFF0000FFu, kBlue = 0xFFFF0000u;

}  // namespace

TEST(pack_each_eye_fills_its_place_and_the_gap_is_black) {
    const Texture red = painted(2560, 1440, kRed, kRed);
    const Texture blue = painted(2560, 1440, kBlue, kBlue);
    for (const Signal signal :
         {Signal::Fp720, Signal::Fp1080, Signal::Tab1080, Signal::Sbs1080, Signal::FullSbs}) {
        const SignalLayout& l = layout_of(signal);
        const Image image = packed(signal, red, blue);
        size_t wrong = 0;
        for (int y = 0; y < l.height; ++y)
            for (int x = 0; x < l.width; ++x) {
                const auto in = [&](const Rect& r) {
                    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
                };
                const uint8_t* p = image.at(x, y);
                const int red_want = in(l.eye[0]) ? 255 : 0;
                const int blue_want = in(l.eye[1]) ? 255 : 0;
                wrong += p[0] != red_want || p[1] != 0 || p[2] != blue_want;
            }
        CHECK_MSG(wrong == 0, "%s: %zu pixels", l.name, wrong);
    }
}

TEST(pack_full_sbs_one_pixel_detail_and_eye_order) {
    const Texture left = painted(1920, 1080, kRed, kBlue);
    const Texture right = painted(1920, 1080, kBlue, kRed);
    const Image image = packed(Signal::FullSbs, left, right);
    CHECK(image.w == 3840 && image.h == 1080);
    size_t wrong = 0;
    for (int y = 0; y < int(image.h); ++y)
        for (int x = 0; x < int(image.w); ++x) {
            const auto* p = image.at(x, y);
            const bool blue = ((x + y) & 1) != (x >= 1920);
            wrong += p[0] != (blue ? 0 : 255) || p[1] || p[2] != (blue ? 255 : 0) || p[3] != 255;
        }
    CHECK_MSG(!wrong, "%zu pixels", wrong);
}

TEST(pack_fine_detail_does_not_flicker) {
    // A one-pixel checkerboard halved: one even grey, the same light.
    const Texture checker = painted(2560, 1440, 0xFF000000u, 0xFFFFFFFFu);
    const Image image = packed(Signal::Fp720, checker, checker);
    int lo = 255, hi = 0;
    for (int y = 0; y < 720; ++y)
        for (int x = 0; x < 1280; ++x) {
            lo = (std::min)(lo, int(image.at(x, y)[0]));
            hi = (std::max)(hi, int(image.at(x, y)[0]));
        }
    CHECK_MSG(hi - lo <= 1 && std::abs(lo - 188) <= 1, "%d..%d", lo, hi);
}

TEST(pack_same_size_is_exact) {
    const Flat flat(1280, 720, 0.0f);
    const Texture eye = make_texture(gpu().device.Get(), 1280, 720,
                                     DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                                     D3D11_BIND_SHADER_RESOURCE, flat.image.px.data(),
                                     1280 * 4);
    const Image image = packed(Signal::Fp720, eye, eye);
    int off = 0;
    for (int y = 0; y < 720; ++y)
        for (int x = 0; x < 1280; ++x)
            for (int c = 0; c < 3; ++c) {
                off = (std::max)(off, std::abs(image.at(x, y)[c] - flat.image.at(x, y)[c]));
                off = (std::max)(off,
                                 std::abs(image.at(x, y + 750)[c] - flat.image.at(x, y)[c]));
            }
    CHECK_MSG(off <= 1, "%d codes", off);
}

namespace {

// The nearness of the screen plane chosen for a picture made of two distances: `near_q`
// over a box, `far_q` elsewhere.
struct Gaze {
    static constexpr int kW = 320, kH = 180;
    ReliefRenderer renderer{gpu().device.Get(), shaders()};
    ReliefSettings settings;
    Gaze() {
        settings.follow = true;
        settings.convergence_q = 0.005f;
    }
    float look(const std::function<float(int, int)>& q, float ms = 0.0f,
               DepthLayout layout = {true}) {
        Gpu& g = gpu();
        std::vector<float> depth(size_t(kW) * kH);
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) depth[size_t(y) * kW + x] = q(x, y);
        const std::vector<uint8_t> grey(depth.size() * 4, 128);
        const Texture z = make_texture(g.device.Get(), kW, kH, DXGI_FORMAT_R32_FLOAT,
                                       D3D11_BIND_SHADER_RESOURCE, depth.data(), kW * 4);
        const Texture c = make_texture(g.device.Get(), kW, kH, DXGI_FORMAT_R8G8B8A8_UNORM,
                                       D3D11_BIND_SHADER_RESOURCE, grey.data(), kW * 4);
        renderer.render(g.ctx.Get(), c.srv.Get(), z.srv.Get(), layout, settings, ms);
        D3D11_BUFFER_DESC d;
        renderer.plane()->GetDesc(&d);
        d.Usage = D3D11_USAGE_STAGING;
        d.BindFlags = d.MiscFlags = 0;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        check(g.device->CreateBuffer(&d, nullptr, &staging), "staging");
        g.ctx->CopyResource(staging.Get(), renderer.plane());
        D3D11_MAPPED_SUBRESOURCE map;
        check(g.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "map");
        const float at = *static_cast<const float*>(map.pData);
        g.ctx->Unmap(staging.Get(), 0);
        return at;
    }
};

bool about(float got, float wanted, float by = 0.1f) {
    return got > wanted * (1 - by) && got < wanted * (1 + by);
}

}  // namespace

TEST(relief_continuity_only_the_plane_survives_a_short_gap) {
    Gaze actual, reference;
    const auto wall=[](int,int){return .005f;};
    const auto near_wall=[](int,int){return .015f;};
    Gpu& device=gpu();
    std::vector<uint32_t> rgb(Gaze::kW*Gaze::kH);
    for (unsigned i=0;i<rgb.size();++i) rgb[i]=0xff000000u|(0xffffffu&(i*4717u));
    const auto image=make_texture(device.device.Get(),Gaze::kW,Gaze::kH,
        DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,rgb.data(),Gaze::kW*4);
    auto gap=[&](float ms){
        actual.renderer.render(device.ctx.Get(),image.srv.Get(),nullptr,{true},actual.settings,ms);
        for (int i=0;i<2;++i) {
            const auto eye=read_back(device.device.Get(),device.ctx.Get(),actual.renderer.eye(i).tex.Get());
            CHECK(eye.size()==rgb.size()*4 && !std::memcmp(eye.data(),rgb.data(),eye.size()));
        }
        const auto d=grab_floats(actual.renderer.disparity().tex.Get());
        CHECK(std::all_of(d.begin(),d.end(),[](float v){return v==0;}));
    };
    actual.look(wall);
    reference.look(wall);
    gap(40);
    const float expected=reference.look(near_wall,80);
    CHECK(about(actual.look(near_wall,40),expected,.001f) && expected<.013f);
    gap(240);
    gap(240);
    CHECK(about(actual.look(near_wall,40),.015f));
    gap(40);
    CHECK(about(actual.look([](int,int){return .995f;},40,{false}),.005f));
}

TEST(relief_continuity_small_foreground_and_approaching_world) {
    Gaze g;
    g.settings.convergence_q=.07451747f;
    const float rest=g.look([](int,int){return .005f;});
    for(int rows : {18,22,23,28,21,0}) {
        const float q=g.look([=](int x,int y){return x>=192 && y>=180-rows?.125f:.005f;},42);
        CHECK(about(q,rest,.001f));
    }
    for (int i=0;i<30;++i)
        g.look([](int x,int){return x<300?.125f:.005f;},42);
    CHECK(about(g.look([](int,int){return .125f;},42),.125f));
}

TEST(relief_screen_goes_where_one_looks) {
    Gaze g;
    const auto all = [](float q) { return [q](int, int) { return q; }; };
    // A wall, near or not: the screen is on it.
    for (const float q : {0.004f, 0.012f, 0.06f}) {
        g.renderer.restart();
        const float at = g.look(all(q));
        CHECK_MSG(about(at, q), "%g for %g", at, q);
    }
    // Not further than three times its natural place, nor for a sky alone.
    for (const float q : {0.0f, 0.0002f}) {
        g.renderer.restart();
        CHECK(about(g.look(all(q)), 0.005f / 3, 0.01f));
    }
    // Near walls on both sides of an avenue: they come out, but comfortably.
    g.renderer.restart();
    const auto street = [](int x, int) { return x < 48 || x >= 272 ? 0.02f : 0.001f; };
    const float at = g.look(street);
    CHECK_MSG(about(at, 0.02f / 1.65f), "%g", at);
    // A weapon in the hands is not what one looks at ...
    g.renderer.restart();
    const auto armed = [](int x, int y) { return x > 180 && y > 100 ? 0.08f : 0.004f; };
    CHECK_MSG(about(g.look(armed), 0.004f), "%g", g.look(armed));
    // ... even when the game says so itself.
    g.renderer.restart();
    const auto own = [](int x, int y) { return x > 180 && y > 100 ? 0.95f : 0.004f; };
    CHECK(about(g.look(own, 0, {true, 0.9f, 1.0f}), 0.004f));
    // What the player asks for on top of it.
    g.renderer.restart();
    g.settings.closer = 2.0f;
    CHECK(about(g.look(all(0.006f)), 0.012f));
    // And when it must not follow, nothing moves.
    g.settings.follow = false;
    CHECK(g.look(all(0.06f)) == 0.005f);
}

TEST(relief_screen_moves_without_a_jump) {
    Gaze g;
    const auto all = [](float q) { return [q](int, int) { return q; }; };
    CHECK(about(g.look(all(0.004f)), 0.004f));
    // A little nearer: not followed, the scene stays still.
    float at = g.look(all(0.004f));
    CHECK(g.look(all(0.00425f), 40.0f) == at);
    // Much nearer: most of the way in half a second, never past it, never back.
    int steps = 0;
    for (float was = at; steps < 12; ++steps, was = at) {
        at = g.look(all(0.03f), 40.0f);
        CHECK(at > was && at <= 0.03f);
        CHECK(at / was < 1.6f);
    }
    CHECK_MSG(at > 0.02f, "%g", at);
    // Away again: without haste.
    const float from = at;
    for (int i = 0; i < 12; ++i) at = g.look(all(0.004f), 40.0f);
    CHECK_MSG(at < from && at > 0.007f, "%g", at);
    for (int i = 0; i < 100; ++i) at = g.look(all(0.004f), 40.0f);
    CHECK_MSG(about(at, 0.004f, 0.15f), "%g", at);
}

TEST(auto_budget_preserves_extreme_displacements_for_both_eyes) {
    for (float q:{0.f,0.1f,0.9f}) {
        const Flat flat(641,18,q);
        for (float strength:{.006f,.015f,.04f,.06f}) {
            ReliefSettings s;
            s.relief=strength;
            s.convergence_q=.1f;
            const auto full=run(flat.color.srv.Get(),flat.depth.srv.Get(),true,s);
            s.economy=true;
            const auto light=run(flat.color.srv.Get(),flat.depth.srv.Get(),true,s);
            CHECK(full.disparity==light.disparity);
            CHECK(full.left.px==light.left.px && full.right.px==light.right.px);
        }
    }
}

// Compare every RGBA byte with the unpruned traversal. Alpha is consumed
// by hole repair, so an identical RGB image alone is insufficient.
TEST(relief_visibility_matches_exhaustive_search) {
    auto* dev = gpu().device.Get();
    auto* ctx = gpu().ctx.Get();
    ReliefRenderer reference(dev, shaders(), ReliefRenderer::EyeSearch::Exhaustive);
    ReliefRenderer pruned(dev, shaders());
    const auto compare = [&](const Texture& color, const Texture& depth, bool reversed,
                             const ReliefSettings& s) {
        reference.render(ctx, color.srv.Get(), depth.srv.Get(), {reversed}, s);
        pruned.render(ctx, color.srv.Get(), depth.srv.Get(), {reversed}, s);
        for (int eye : {0, 1})
            CHECK(grab(reference.eye(eye).tex.Get()).px == grab(pruned.eye(eye).tex.Get()).px);
    };
    for (bool reversed : {false, true}) {
        SceneView v;
        v.time = 1.5f;
        v.reversed = reversed;
        v.jitter_x = 0.25f;
        v.spread = 1.75f;
        scene().render(ctx, 641, 181, v);
        for (bool economy : {false, true}) for (bool layers : {false, true}) {
            ReliefSettings s;
            s.economy = economy;
            s.two_layers = layers;
            s.relief = economy ? .06f : .015f;
            compare(scene().color(), scene().depth(), reversed, s);
        }
    }
    // Partial packets, single-column views, thin openings and oblique bars.
    for (int w : {1, 7, 8, 9, 127, 512, 1027}) {
        constexpr int h = 13;
        const Flat flat(w, h, .1f);
        std::vector<float> z(w * h);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            const int a = (x + 2 * y) % 47;
            z[y * w + x] = a < 3 || a == 9 || a >= 22 ? .16f : .004f;
        }
        auto depth = make_texture(dev, w, h, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE,
                                  z.data(), w * 4);
        ReliefSettings s;
        s.hard = s.relief = .06f;
        compare(flat.color, depth, true, s);
    }
}

TEST(auto_budget_preserves_occlusion_geometry) {
    SceneView v;
    v.time=1.5f;
    scene().render(gpu().ctx.Get(),640,360,v);
    ReliefSettings s;
    s.relief=.04f;
    const auto full=run(scene().color().srv.Get(),scene().depth().srv.Get(),v.reversed,s);
    s.economy=true;
    const auto light=run(scene().color().srv.Get(),scene().depth().srv.Get(),v.reversed,s);
    CHECK(full.disparity==light.disparity);
    CHECK(full.left.px!=full.right.px && light.left.px!=light.right.px);
}

// Opt in to a real GPU run. A readback is allowed on the bench, never in the
// live timer. Alternate modes and discard warmup to reduce ordering bias.
TEST(auto_budget_pass_benchmark) {
    if (use_warp() || !std::getenv("SJ3D_GPU_BENCH")) {
        std::puts("    NOT DONE: set SJ3D_GPU_BENCH=1 and run on hardware");
        return;
    }
    auto* dev=gpu().device.Get();
    auto* ctx=gpu().ctx.Get();
    ReliefRenderer renderer(dev,shaders());
    ReliefRenderer::Markers marks;
    ComPtr<ID3D11Query> disjoint;
    D3D11_QUERY_DESC q={D3D11_QUERY_TIMESTAMP_DISJOINT,0};
    check(dev->CreateQuery(&q,&disjoint),"benchmark clock");
    q.Query=D3D11_QUERY_TIMESTAMP;
    for (auto& m:marks) check(dev->CreateQuery(&q,&m),"benchmark marker");
    SceneView v;
    v.time=1.5f;
    scene().render(ctx,2560,1440,v);
    for (float strength:{.015f,.04f}) {
        std::vector<double> samples[2][6];
        for (int i=0;i<32;++i) {
            ReliefSettings s;
            s.relief=strength;
            const int mode=i%2;
            s.economy=mode!=0;
            ctx->Begin(disjoint.Get());
            renderer.render(ctx,scene().color().srv.Get(),scene().depth().srv.Get(),
                            {v.reversed},s,0,&marks);
            ctx->End(disjoint.Get());
            ctx->Flush();
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
            const auto deadline=GetTickCount64()+3000;
            HRESULT hr;
            do {
                hr=ctx->GetData(disjoint.Get(),&clock,sizeof clock,D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if (hr==S_FALSE) Sleep(1);
            } while (hr==S_FALSE && GetTickCount64()<deadline);
            if (hr!=S_OK) { CHECK(hr==S_OK); return; }
            if (i<8 || clock.Disjoint || !clock.Frequency) continue;
            UINT64 t[6]={};
            for (int j=0;j<6;++j) {
                hr=ctx->GetData(marks[j].Get(),&t[j],sizeof(UINT64),D3D11_ASYNC_GETDATA_DONOTFLUSH);
                if (hr!=S_OK) { CHECK(hr==S_OK); return; }
            }
            const double tick=1000./double(clock.Frequency);
            for (int j=0;j<5;++j) samples[mode][j].push_back(double(t[j+1]-t[j])*tick);
            samples[mode][5].push_back(double(t[5]-t[0])*tick);
        }
        for (int mode:{0,1}) {
            if (samples[mode][5].size()<8) { CHECK(false); return; }
            std::printf("    1440p %.1f%% %s, median ms (setup, disparity, matte, L, R, total):",
                        100.*strength,mode?"economy":"full");
            for (auto& pass:samples[mode]) {
                std::sort(pass.begin(),pass.end());
                std::printf(" %.3f",pass[pass.size()/2]);
            }
            std::puts("");
        }
    }
}
