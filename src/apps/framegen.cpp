// Off-screen, reproducible interpolation benchmark. Only A and B enter the
// generator. The independent camera render at t=0 is kept for scoring.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "apps/args.h"
#include "core/capture.h"
#include "relief/framegen.h"
#include "relief/relief.h"
#include "scene/scene.h"

using namespace sj3d;
namespace fs = std::filesystem;

int main(int argc,char** argv) try {
    Args args(argc,argv);
    const char* dir=args.value("--out");
    const bool hardware=args.flag("--nvidia");
    const bool reversed=args.flag("--reversed");
    const bool pan=args.flag("--pan");
    if (args.flag("--help") || !args.rest().empty()) {
        std::puts("sj3d_framegen [--out folder] [--pan] [--reversed] [--nvidia]  (default: WARP reference)");
        return 2;
    }
    const auto g=make_gpu(!hardware);
    auto* dev=g.device.Get();
    auto* ctx=g.ctx.Get();
    ShaderLibrary shaders;
    Scene scene(dev,shaders);
    FrameGenerator gen(dev,shaders,hardware?FrameGenerator::Backend::Nvidia:FrameGenerator::Backend::LabReference);
    ReliefRenderer stereo(dev,shaders);
    const fs::path out=dir ? fs::path(dir) : fs::path("build/FrameGen");
    fs::create_directories(out);
    constexpr int w=640,h=360;
    auto read=[&](const Texture& t){ return read_back(dev,ctx,t.tex.Get()); };
    auto render=[&](float t) {
        SceneView v;
        if (pan) v.eye_offset=t;
        else v.time=t;
        v.reversed=reversed;
        scene.render(ctx,w,h,v);
    };
    render(-.095f);
    const auto a=read(scene.color()), za=read(scene.depth());
    gen.push(ctx,scene.color().srv.Get(),scene.depth().srv.Get(),{reversed},false);
    render(.095f);
    const auto b=read(scene.color());
    if (!gen.push(ctx,scene.color().srv.Get(),scene.depth().srv.Get(),{reversed},true))
        throw GpuError("no pair");
    const auto middle=read(gen.color()), zm=read(gen.depth());
    stereo.render(ctx,gen.color().srv.Get(),gen.depth().srv.Get(),{reversed},{});
    for (int eye=0;eye<2;++eye)
        save_png(out/(eye?"right.png":"left.png"),w,h,read(stereo.eye(eye)).data());
    FrameData result;
    std::string err;
    if (!capture_frame(dev,ctx,gen.color().srv.Get(),gen.depth().srv.Get(),nullptr,nullptr,
                       {reversed},ColorSpace::Sdr,result,err) || !save_frame(out/"middle.sj3d",result,err))
        throw GpuError(err);
    render(0);
    const auto truth=read(scene.color()), zt=read(scene.depth());
    save_png(out/"a.png",w,h,a.data());
    save_png(out/"b.png",w,h,b.data());
    save_png(out/"middle.png",w,h,middle.data());
    save_png(out/"reference.png",w,h,truth.data());
    int pixels=0;
    double hold=0, blend=0, generated=0, hold_z=0, gen_z=0;
    const auto depth=[](const auto& data,int index) {
        float z;
        std::memcpy(&z,data.data()+index,4);
        return z;
    };
    for (int i=0;i<w*h*4;i+=4) {
        if (std::abs(a[i]-b[i])+std::abs(a[i+1]-b[i+1])+std::abs(a[i+2]-b[i+2])<=12) continue;
        ++pixels;
        for (int j=i;j<i+3;++j) {
            hold+=std::abs(a[j]-truth[j]);
            blend+=std::abs((a[j]+b[j])*.5-truth[j]);
            generated+=std::abs(middle[j]-truth[j]);
        }
        hold_z+=std::abs(depth(za,i)-depth(zt,i));
        gen_z+=std::abs(depth(zm,i)-depth(zt,i));
    }
    if (!pixels) return 1;
    std::printf("%s, %d changed pixels, %s Z\nRGB MAE /255: hold %.3f, blend %.3f, generated %.3f\n"
                "Raw depth MAE: hold %.7f, generated %.7f\n",
                hardware?"NVIDIA Optical Flow 5.0 D3D11":"WARP reference",pixels,reversed?"reversed":"normal",hold/(3*pixels),
                blend/(3*pixels),generated/(3*pixels),hold_z/pixels,gen_z/pixels);
    return generated<blend && generated<hold && gen_z<hold_z ? 0 : 1;
} catch (const std::exception& e) {
    std::fprintf(stderr,"%s\n",e.what());
    return 1;
}
