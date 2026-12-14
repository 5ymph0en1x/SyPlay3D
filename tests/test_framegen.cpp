#include <algorithm>
#include <cmath>
#include <cstring>

#include "check.h"
#include "core/capture.h"
#include "gpu_for_tests.h"
#include "relief/framegen.h"
#include "relief/relief.h"

using namespace sj3d;

TEST(framegen_cadence) {
    FrameCadence policy;
    using A=FrameCadence::Action;
    for (uint64_t i=1;i<=16;++i) CHECK(policy.next(i,double(i)*19.,1000./24)==A::Skip);
    CHECK(policy.next(17,344,20)==A::Seed);
    CHECK(policy.next(18,384,20)==A::Interpolate);
    CHECK(policy.delay_ms()==20);
    CHECK(policy.next(20,424,20)==A::Skip);
    CHECK(policy.next(21,700,20)==A::Skip);
    CHECK(policy.next(22,740,20)==A::Seed);
    CHECK(policy.next(23,780,20)==A::Interpolate);
    CHECK(policy.next(24,800,20)==A::Skip);
    policy.reset();
    CHECK(policy.next(25,840,20)==A::Skip);
}

namespace {
FrameData tile(int x0,bool reversed=false,int width=137,int extent=35) {
    FrameData f;
    f.width=f.depth_width=width;
    f.height=f.depth_height=81;
    f.layout={reversed};
    for (int y=0;y<81;++y) for (int x=0;x<width;++x) {
        const bool front=x>=x0 && x<x0+extent && y>=12 && y<70;
        const float q=front?.25f:.03125f;
        f.depth.push_back(reversed?q:1-q);
        f.rgba.push_back(front?uint8_t(176+((x-x0)*17+y)%66):uint8_t(20));
        f.rgba.push_back(front?35:100);
        f.rgba.push_back(front?44:180);
        f.rgba.push_back(255);
    }
    return f;
}
FrameData result(const Gpu& g,const FrameGenerator& fg,bool reversed=false) {
    FrameData f;
    std::string err;
    CHECK(capture_frame(g.device.Get(),g.ctx.Get(),fg.color().srv.Get(),fg.depth().srv.Get(),
                        nullptr,nullptr,{reversed},ColorSpace::Sdr,f,err));
    return f;
}
bool submit(const Gpu& g,FrameGenerator& fg,const FrameData& f) {
    const auto t=upload_frame(g.device.Get(),f);
    return fg.push(g.ctx.Get(),t.color.srv.Get(),t.depth.srv.Get(),f.layout,true);
}
}  // namespace

TEST(framegen_motion_keeps_colour_and_depth_together) {
    const auto& g=test::gpu();
    const ShaderLibrary shaders;
    FrameGenerator fg(g.device.Get(),shaders,FrameGenerator::Backend::LabReference);
    ReliefRenderer stereo(g.device.Get(),shaders);
    for (bool reversed : {false,true}) for (int width : {35,3}) {
        fg.reset();
        const auto truth=tile(36,reversed,137,width);
        CHECK(!submit(g,fg,tile(28,reversed,137,width)));
        CHECK(submit(g,fg,tile(44,reversed,137,width)));
        const auto mid=result(g,fg,reversed);
        if (mid.depth.size()!=truth.depth.size()) { CHECK(false); return; }
        int wrong=0, split=0;
        for (size_t i=0;i<mid.depth.size();++i) {
            wrong+=mid.depth[i]!=truth.depth[i];
            split+=((mid.rgba[4*i]>120)!=(mid.depth[i]==(reversed?.25f:.75f)));
        }
        CHECK_MSG(wrong<width*6,"width %d, wrong %d",width,wrong);
        CHECK(split==0);
        stereo.render(g.ctx.Get(),fg.color().srv.Get(),fg.depth().srv.Get(),truth.layout,{});
        CHECK(read_back(g.device.Get(),g.ctx.Get(),stereo.eye(0).tex.Get())!=
              read_back(g.device.Get(),g.ctx.Get(),stereo.eye(1).tex.Get()));
    }
}

TEST(framegen_cut_static_resize_and_missing_depth) {
    const auto& g=test::gpu();
    FrameGenerator fg(g.device.Get(),ShaderLibrary{},FrameGenerator::Backend::LabReference);
    auto a=tile(22);
    CHECK(!submit(g,fg,a));
    CHECK(submit(g,fg,a));
    auto m=result(g,fg);
    CHECK(m.depth==a.depth && m.rgba==a.rgba);
    auto b=a;
    std::fill(b.rgba.begin(),b.rgba.end(),uint8_t(255));
    std::fill(b.depth.begin(),b.depth.end(),.5f);
    CHECK(submit(g,fg,b));
    m=result(g,fg);
    CHECK(m.rgba==b.rgba && m.depth==b.depth);
    const auto flag=read_back(g.device.Get(),g.ctx.Get(),fg.cut().tex.Get());
    float v=0;
    std::memcpy(&v,flag.data(),4);
    CHECK(v==1);
    CHECK(!submit(g,fg,tile(20,true)));
    CHECK(!submit(g,fg,tile(20,true,128)));
    CHECK(!fg.push(g.ctx.Get(),nullptr,nullptr,{},true));
    CHECK(!submit(g,fg,a));
    a.depth_width=68;
    a.depth_height=40;
    a.depth.assign(68*40,.875f);
    CHECK(!submit(g,fg,a));
    CHECK(submit(g,fg,a));
    m=result(g,fg);
    CHECK(m.rgba==a.rgba && m.depth.size()==137*81 &&
          std::all_of(m.depth.begin(),m.depth.end(),[](float z){ return z==.875f; }));
}

TEST(framegen_nvidia_bidirectional) {
    const auto& g=test::gpu();
    if (test::use_warp()) {
        // The shipping path must decline software adapters, even when the
        // development-only reference shader is present.
        FrameGenerator fg(g.device.Get(),ShaderLibrary{});
        try {
            submit(g,fg,tile(32,false,640));
            CHECK(false);
        } catch (const GpuError& e) {
            CHECK(std::strstr(e.what(),"NVIDIA adapter")!=nullptr);
        }
        return;
    }
    constexpr int w=640,h=360;
    auto* ctx=g.ctx.Get();
    std::unique_ptr<NvidiaFlow> flow;
    try {
        flow=std::make_unique<NvidiaFlow>(g.device.Get(),ctx,w,h);
    } catch (const GpuError& e) {
        std::printf("NOT DONE: %s\n",e.what());
        return;
    }
    // A translated noise pattern provides unambiguous correspondences.
    // Reverse the direction on the same pair of registered output buffers.
    for (int dx : {16,-12,8,-4,0,12}) {
        for (int i=0;i<2;++i) {
            ComPtr<ID3D11Resource> input;
            flow->input(i)->GetResource(&input);
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
            flow->input(i)->GetDesc(&view);
            const int stride=view.Format==DXGI_FORMAT_R8_UNORM?1:4;
            std::vector<uint8_t> pixels(w*h*stride);
            for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
                uint32_t v=y*w+(x-i*dx+w)%w;
                v=(v^(v>>16))*0x7feb352du;
                v=(v^(v>>15))*0x846ca68bu;
                std::fill_n(pixels.data()+(y*w+x)*stride,stride,uint8_t(v>>24));
            }
            ctx->UpdateSubresource(input.Get(),0,nullptr,pixels.data(),w*stride,0);
        }
        flow->execute();
        for (int i=0;i<2;++i) {
            ComPtr<ID3D11Resource> output;
            ComPtr<ID3D11Texture2D> texture;
            flow->vectors(i)->GetResource(&output);
            check(output.As(&texture),"flow readback");
            const auto data=read_back(g.device.Get(),ctx,texture.Get());
            int good=0,total=0;
            for (int y=8;y<h/4-8;++y) for (int x=8;x<w/4-8;++x) {
                int16_t v[2];
                std::memcpy(v,data.data()+4*(y*(w/4)+x),sizeof(v));
                good+=std::abs(v[0]-(i?-dx:dx)*32)<=32 && std::abs(v[1])<=32;
                ++total;
            }
            int16_t centre[2];
            std::memcpy(centre,data.data()+4*((h/8)*(w/4)+w/8),sizeof(centre));
            std::printf("dx=%d, direction %d, centre (%.2f,%.2f), %d/%d within one pixel\n",
                        dx,i,centre[0]/32.,centre[1]/32.,good,total);
            CHECK(good>.9*total);
        }
    }
}
