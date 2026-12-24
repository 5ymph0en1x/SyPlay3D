// sj3d_source: a game that is not one. It renders the test scene at a game's
// pace and feeds the engine through the same bridge a real game will use.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "bridge/own_views.h"
#include "apps/args.h"
#include "bridge/producer.h"
#include "core/capture.h"
#include "scene/scene.h"

#include <timeapi.h>

using namespace sj3d;

namespace {

double now_ms() {
    static const double per_ms = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart) / 1000.0;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return double(t.QuadPart) / per_ms;
}

}  // namespace

int main(int argc, char** argv) try {
    Args args(argc, argv);
    const int frames = int(args.number("--frames", 0));
    // Bound a load test even when the card cannot keep up with the requested fps.
    const double seconds = args.number("--seconds", 0);
    const double fps = args.number("--fps", 60.0);
    SceneView view;
    view.reversed = args.flag("--reversed");
    const bool baked_hud = args.flag("--baked-hud");
    view.hud = args.flag("--hud") || baked_hud;
    view.weapon = args.flag("--weapon");
    const bool warp = args.flag("--warp");
    // Started as a game told to draw its own two views is: the engine reads it on
    // the command line, and takes the picture for those two views.
    args.flag("-emulatestereo");
    // And as one whose capture made it draw each view as an eye's whole picture: it
    // says so where the engine reads it.
    const bool whole_views = args.flag("--whole-views");
    // The replay's layer is the game's interface alone, and its picture comes without
    // it: as the capture sends a game that draws its own two views.
    const bool over = args.flag("--over");
    // As the capture sends such a game: no depth comes with its pictures.
    const bool no_depth = args.flag("--no-depth");
    const char* replay = args.value("--replay");
    const int resize_every = int(args.number("--resize-every", 0));
    const uint32_t burn = uint32_t((std::max)(args.number("--burn", 0), 0.0));
    unsigned width = 2560, height = 1440;
    if (const char* size = args.value("--size");
        size && (std::sscanf(size, "%ux%u", &width, &height) != 2 || width < 64 ||
                 height < 64 || width > 8192 || height > 8192)) {
        std::fprintf(stderr, "--size 2560x1440\n");
        return 2;
    }
    if (!args.rest().empty() || !(fps >= 1.0 && fps <= 1000.0) ||
        !(seconds >= 0.0 && std::isfinite(seconds))) {
        std::fprintf(stderr,
                     "sj3d_source [--size 2560x1440] [--fps 60] [--frames N] [--seconds N] "
                     "[--reversed] [--hud | --baked-hud] [--weapon]\n            "
                     "[--resize-every N] [--burn rounds] [--warp] [--replay capture.sj3d] [--whole-views] [--over]\n            "
                     "[--no-depth]\n");
        return 2;
    }
    const Gpu gpu = make_gpu(warp);
    // Let a local capture exercise the actual live path (including the
    // asynchronous probes). Identical views never train a distinct scene.
    FrameTextures recorded;
    FrameInfo info{};
    info.reversed_depth=view.reversed;
    ViewsLink views;
    if (whole_views && views.create(GetCurrentProcessId())) {
        ViewsBlock* told = views.block();
        views_float(told->shape, float(width) / float(height));
        views_float(told->horizon, kViewsHorizon);
        views_float(told->field, 90.0f);
        InterlockedExchange(&told->calls, 1);
        InterlockedExchange(&told->state, LONG(ViewsState::applied));
    }
    if (replay) {
        FrameData f;
        std::string why;
        if (!load_frame(replay,f,why)) {
            std::fprintf(stderr,"replay: %s\n",why.c_str());
            return 1;
        }
        if ((!f.layer.empty() && !over) || view.hud || view.weapon || view.reversed || resize_every) {
            std::fprintf(stderr,"replay expects a Direct3D 11 capture without scene overrides\n");
            return 2;
        }
        recorded=upload_frame(gpu.device.Get(),f);
        info.reversed_depth=f.layout.reversed;
        info.own_from=f.layout.own_from;
        info.own_to=f.layout.own_to;
        info.color_space=f.color_space;
    }
    Scene scene(gpu.device.Get(), ShaderLibrary());
    // The same picture before its interface, as the capture finds it in a game.
    Scene clean(gpu.device.Get(), ShaderLibrary());
    // A heavy game: sixteen passes that keep the card busy.
    ComPtr<ID3D11ComputeShader> burner;
    ComPtr<ID3D11Buffer> rounds, ashes;
    ComPtr<ID3D11UnorderedAccessView> ashes_uav;
    if (burn) {
        burner = ShaderLibrary().compute(gpu.device.Get(), "scene.hlsl", "CS_Burn");
        const uint32_t values[4] = {burn};
        const D3D11_SUBRESOURCE_DATA data = {values, 0, 0};
        const D3D11_BUFFER_DESC c = {16, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER, 0,
                                     0, 0};
        check(gpu.device->CreateBuffer(&c, &data, &rounds), "burn");
        const D3D11_BUFFER_DESC u = {65536 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_UNORDERED_ACCESS,
                                     0, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 4};
        check(gpu.device->CreateBuffer(&u, nullptr, &ashes), "burn");
        check(gpu.device->CreateUnorderedAccessView(ashes.Get(), nullptr, &ashes_uav), "burn");
    }
    BridgeProducer bridge;
    std::string err;
    if (!bridge.open(gpu.device.Get(), kDefaultBridge, err)) {
        std::fprintf(stderr, "bridge: %s\n", err.c_str());
        return 1;
    }
    // A game may not run further ahead of its card than DXGI's queue allows.
    constexpr uint64_t kQueue = 3;
    ComPtr<ID3D11Fence> done;
    check(gpu.device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&done)), "fence");
    const HANDLE turn = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    timeBeginPeriod(1);
    int count[5] = {};
    double worst_gap = 0, worst_publish = 0, start = now_ms(), last = start;
    for (int i = 0; frames <= 0 || i < frames; ++i) {
        const double due = start + i * 1000.0 / fps;
        if (seconds > 0 && due - start >= 1000.0 * seconds) break;
        while (now_ms() < due) Sleep(due - now_ms() > 2.0 ? 1 : 0);
        const double t = now_ms();
        if (seconds > 0 && t - start >= 1000.0 * seconds) break;
        if (i > 1) worst_gap = (std::max)(worst_gap, t - last);
        last = t;
        view.time = float((t - start) / 1000.0);
        const bool half = resize_every > 0 && (i / resize_every) % 2;
        if (!replay)
            scene.render(gpu.ctx.Get(), half ? width / 2 : width, half ? height / 2 : height,
                         view);
        if (view.hud && !baked_hud) {
            SceneView bare = view;
            bare.hud = false;
            clean.render(gpu.ctx.Get(), half ? width / 2 : width, half ? height / 2 : height,
                         bare);
        }
        if (burn) {
            gpu.ctx->CSSetShader(burner.Get(), nullptr, 0);
            gpu.ctx->CSSetConstantBuffers(1, 1, rounds.GetAddressOf());
            gpu.ctx->CSSetUnorderedAccessViews(0, 1, ashes_uav.GetAddressOf(), nullptr);
            for (int pass = 0; pass < 16; ++pass) gpu.ctx->Dispatch(60000, 1, 1);
            gpu.ctx->ClearState();
        }
        LARGE_INTEGER qpc;
        QueryPerformanceCounter(&qpc);
        const double before = now_ms();
        info.frame_id=uint64_t(i)+1;
        info.qpc=qpc.QuadPart;
        const bool laid_over = replay && over && recorded.layer.tex;
        // A game that draws its views asks how to frame each, every picture.
        if (ViewsBlock* told = views.block(); told && told->state == LONG(ViewsState::applied))
            InterlockedExchangeAdd(&told->calls, 2);
        const Publish result = bridge.publish(gpu.ctx.Get(),
            replay ? recorded.color.tex.Get() : scene.color().tex.Get(),
            no_depth ? nullptr : replay ? recorded.depth.srv.Get() : scene.depth().srv.Get(),info,
            laid_over ? recorded.layer.tex.Get() :
            replay ? recorded.clean.tex.Get() : view.hud && !baked_hud ? clean.color().tex.Get() : nullptr,
            laid_over ? Extra::Over : Extra::Clean);
        // The first pictures after a connection create the textures.
        if (result == Publish::Done && count[int(Publish::Done)] > 2)
            worst_publish = (std::max)(worst_publish, now_ms() - before);
        if (result == Publish::Failed && count[int(Publish::Failed)] == 0)
            std::fprintf(stderr, "publish: %s\n", bridge.last_error().c_str());
        ++count[int(result)];
        const uint64_t id = uint64_t(i) + 1;
        gpu.ctx->Signal(done.Get(), id);
        gpu.ctx->Flush();
        if (id > kQueue && done->GetCompletedValue() < id - kQueue &&
            SUCCEEDED(done->SetEventOnCompletion(id - kQueue, turn)))
            WaitForSingleObject(turn, 1000);
    }
    timeEndPeriod(1);
    const int all = count[0] + count[1] + count[2] + count[3] + count[4];
    std::printf("source: %.1f pictures a second; %d sent, %d idle, %d busy, %d settling, %d failed; worst gap %.1f ms, "
                "worst publish %.2f ms\n",
                all * 1000.0 / (std::max)(now_ms() - start, 1.0), count[0], count[1], count[2],
                count[3], count[4], worst_gap, worst_publish);
    return count[int(Publish::Failed)] ? 1 : 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
