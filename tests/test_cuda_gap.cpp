#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "check.h"
#include "relief/cuda_gap.h"
#include "relief_for_tests.h"
#include "scene/scene.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {
bool nvidia() {
    if (use_warp()) return false;
    ComPtr<IDXGIDevice> dx;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC desc{};
    check(gpu().device.As(&dx), "DXGI");
    check(dx->GetAdapter(&adapter), "CUDA test adapter");
    check(adapter->GetDesc(&desc), "CUDA test adapter description");
    return desc.VendorId == 0x10de;
}

using Pair = std::array<Image, 2>;
Pair read_eyes(const ReliefRenderer& r) {
    return {grab(r.eye(0).tex.Get()), grab(r.eye(1).tex.Get())};
}
bool identical(const Pair& a, const Pair& b) {
    return a[0].px == b[0].px && a[1].px == b[1].px;
}
}  // namespace

TEST(cuda_gaps_only_empty_pixels_and_no_history) {
    if (!nvidia()) {
        std::puts("    NOT DONE: CUDA requires a compatible NVIDIA adapter");
        return;
    }
    auto* dev = gpu().device.Get();
    auto* ctx = gpu().ctx.Get();
    Scene scene(dev, shaders());
    ReliefRenderer renderer(dev, shaders());
    CudaGap gaps(dev, shaders());
    // Odd pitch, buffer growth and reuse with different row boundaries.
    for (unsigned w : {641u, 1280u, 733u}) {
        const unsigned h = w * 9 / 16;
        SceneView v;
        v.reversed = w != 1280;
        scene.render(ctx, w, h, v);
        ReliefSettings s;
        s.convergence_q = Scene::nearness_of(4.f);
        s.relief = .02f;
        s.soft = s.hard = .06f;
        const auto render = [&] {
            renderer.render(ctx, scene.color().srv.Get(), scene.depth().srv.Get(), {v.reversed}, s);
        };
        render();
        const auto base = read_eyes(renderer);
        const auto disparity = grab_floats(renderer.disparity().tex.Get());
        std::vector<uint32_t> mask(w*h, 0xff000000u);
        auto protected_area = make_texture(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,
                                          D3D11_BIND_SHADER_RESOURCE,mask.data(),4*w);
        gaps.process(ctx,renderer,s,protected_area.srv.Get());
        CHECK(identical(base,read_eyes(renderer)));
        auto economy = s;
        economy.economy = true;
        gaps.process(ctx,renderer,economy);
        CHECK(identical(base,read_eyes(renderer)));
        gaps.process(ctx,renderer,s);
        const auto refined = read_eyes(renderer);
        CHECK(disparity == grab_floats(renderer.disparity().tex.Get()));
        for (int eye : {0,1}) {
            unsigned changed=0, protected_changes=0, alpha_changes=0;
            const auto& a=base[eye].px;
            const auto& b=refined[eye].px;
            for (size_t i=0; i<a.size(); i+=4) {
                alpha_changes += a[i+3] != b[i+3];
                if (std::memcmp(&a[i],&b[i],3)) {
                    ++changed;
                    protected_changes += a[i+3] != 0;
                }
            }
            CHECK(changed > 0);
            CHECK(!protected_changes && !alpha_changes);
        }
        // The next frame is flat, even though its old disparity resources
        // and the previous CUDA buffer still exist.
        renderer.render(ctx, scene.color().srv.Get(), nullptr, {v.reversed}, s);
        const auto flat = read_eyes(renderer);
        gaps.process(ctx,renderer,s);
        CHECK(identical(flat,read_eyes(renderer)));
        render();
        gaps.process(ctx,renderer,s);
        CHECK(identical(refined,read_eyes(renderer)));
    }
}

TEST(cuda_gaps_against_two_independent_cameras) {
    if (!nvidia()) {
        std::puts("    NOT DONE: CUDA requires a compatible NVIDIA adapter");
        return;
    }
    auto* dev = gpu().device.Get();
    auto* ctx = gpu().ctx.Get();
    Scene scene(dev, shaders());
    ReliefRenderer renderer(dev, shaders());
    CudaGap gaps(dev, shaders());
    constexpr unsigned w=1280,h=720;
    ReliefSettings s;
    s.relief=.02f;
    s.soft=s.hard=.06f;
    s.convergence_q=Scene::nearness_of(4.f);
    const float baseline=Scene::baseline_for(s.relief,4.f);
    uint64_t before[2]{},after[2]{},mae0[2]{},mae1[2]{};
    for (int k=0;k<6;++k) {
        SceneView v;
        v.time=.63f*k;
        v.reversed=(k&1)!=0;
        v.spread=1.f+.25f*(k%3);
        v.jitter_x=k%2 ? -.25f : .25f;
        scene.render(ctx,w,h,v);
        renderer.render(ctx,scene.color().srv.Get(),scene.depth().srv.Get(),{v.reversed},s);
        const auto base=read_eyes(renderer);
        gaps.process(ctx,renderer,s);
        const auto refined=read_eyes(renderer);
        for (int eye : {0,1}) {
            v.eye_offset=(eye ? .5f : -.5f)*baseline;
            scene.render(ctx,w,h,v);
            const auto truth=grab(scene.color().tex.Get());
            for (size_t i=0;i<truth.px.size();i+=4) {
                if (base[eye].px[i+3]!=0) continue;
                for (int j=0;j<3;++j) {
                    const int a=int(base[eye].px[i+j])-truth.px[i+j];
                    const int b=int(refined[eye].px[i+j])-truth.px[i+j];
                    before[eye]+=a*a;
                    after[eye]+=b*b;
                    mae0[eye]+=std::abs(a);
                    mae1[eye]+=std::abs(b);
                }
            }
        }
    }
    for (int eye : {0,1}) {
        CHECK(after[eye] < before[eye]);
        CHECK(mae1[eye] < mae0[eye]);
        std::printf("    CUDA eye %d, holes: absolute error %+.2f%%, squared error %+.2f%%\n",eye,
                    100.*(double(mae1[eye])/mae0[eye]-1),100.*(double(after[eye])/before[eye]-1));
    }
}

// Shift a door jamb one pixel at a time over a stationary background.
// Compare only points genuinely visible to the eye in both frames.
// A quantised dark ramp and a crisp stripe must keep the original result.
TEST(cuda_gaps_moving_jamb_preserves_unresolved_detail) {
    if (!nvidia()) {
        std::puts("    NOT DONE: CUDA requires a compatible NVIDIA adapter");
        return;
    }
    auto* dev = gpu().device.Get();
    auto* ctx = gpu().ctx.Get();
    ReliefRenderer renderer(dev,shaders());
    CudaGap gaps(dev,shaders());
    constexpr int w=1280,h=48;
    ReliefSettings s;
    s.relief=20.f/w;
    s.convergence_q=.1f;
    s.soft=s.hard=.06f;
    std::vector<uint32_t> px(w*h);
    std::vector<float> z(w*h);
    Pair prior[2];
    uint64_t drift[2]{}, changed=0, protected_changes=0, common=0;
    for (int step=0;step<24;++step) {
        const int jamb=480+step;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const bool front=x>=jamb && x<jamb+96;
            const float a=std::sin(.041f*x+.013f*y);
            const int c=front ? 180 : y<16 ? int(128.f+48.f*a) :
                        y<32 ? int(15.f+6.f*a) : ((x/15)%2 ? 25 : 180);
            px[y*w+x]=0xff000000u | unsigned(c)*0x10101u;
            z[y*w+x]=front ? .20f : .04f;
        }
        auto color=make_texture(dev,w,h,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,px.data(),4*w);
        auto depth=make_texture(dev,w,h,DXGI_FORMAT_R32_FLOAT,D3D11_BIND_SHADER_RESOURCE,z.data(),4*w);
        renderer.render(ctx,color.srv.Get(),depth.srv.Get(),{true},s);
        Pair frames[2];
        frames[0]=read_eyes(renderer);
        gaps.process(ctx,renderer,s);
        frames[1]=read_eyes(renderer);
        for (int e : {0,1}) for (int y=0;y<h;++y) for (int x=420;x<660;++x) {
            const auto* a=frames[0][e].at(x,y);
            const auto* b=frames[1][e].at(x,y);
            if (std::memcmp(a,b,4)) {
                ++changed;
                protected_changes+=y>=16 || a[3] || b[3];
            }
            const int source=x+(e ? 10 : -10);
            if (!step || y>=16 || (source>=jamb-1 && source<jamb+96) ||
                a[3] || prior[0][e].at(x,y)[3]) continue;
            ++common;
            for (int k : {0,1})
                drift[k]+=std::abs(int(frames[k][e].at(x,y)[0])-prior[k][e].at(x,y)[0]);
        }
        for (int k : {0,1}) prior[k]=std::move(frames[k]);
    }
    CHECK(common>0 && changed>0);
    CHECK(protected_changes==0);
    CHECK(drift[1]<drift[0]);
}
