#include "apps/leia_output.h"
#include "check.h"
#include "relief/interface.h"
#include "relief_for_tests.h"
#include "scene/scene.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

// No vendor SDK or display. Exercise the real GPU handoff up to the exact
// point where the optical weaver takes over.
struct Probe final : LeiaDevice {
    RECT rect{-32, 0, 0, 18};
    bool available = true, started = false, active = false, failed = false, released = false;
    int sets = 0, weaves = 0, width = 0, height = 0;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11ShaderResourceView* input = nullptr;
    bool display(RECT& desktop) noexcept override {
        desktop = rect;
        return available;
    }
    bool start(ID3D11DeviceContext* context, HWND) noexcept override {
        ctx = context;
        started = true;
        return !failed;
    }
    bool stereo(ID3D11ShaderResourceView* pair, int w, int h) noexcept override {
        input = pair;
        width = w;
        height = h;
        ++sets;
        return true;
    }
    bool lens(bool on) noexcept override { active = on; return true; }
    bool weave() noexcept override {
        ++weaves;
        UINT count = 1;
        D3D11_VIEWPORT viewport{};
        ctx->RSGetViewports(&count, &viewport);
        UINT scissors = 1;
        D3D11_RECT scissor{};
        ctx->RSGetScissorRects(&scissors, &scissor);
        ComPtr<ID3D11RenderTargetView> target;
        ctx->OMGetRenderTargets(1, &target, nullptr);
        return active && started && target && count == 1 && viewport.Width == 32 &&
               viewport.Height == 18 && scissors == 1 && scissor.left == 0 && scissor.top == 0 &&
               scissor.right == 32 && scissor.bottom == 18 && !failed;
    }
    void release() noexcept override { active = false; released = true; }
};

struct Eye {
    ComPtr<ID3D11ShaderResourceView> view;
    Texture picture;
    Eye(UINT w, UINT h, unsigned colour) : picture(make_eye(gpu().device.Get(), w, h, view)) {
        std::vector<unsigned> pixels(w * h, colour);
        gpu().ctx->UpdateSubresource(picture.tex.Get(), 0, nullptr, pixels.data(), w * 4, 0);
    }
};

}  // namespace

TEST(leia_exact_panel_only) {
    Probe probe;
    CHECK(matches_panel(probe, probe.rect, 32, 18));
    CHECK(!matches_panel(probe, {0, 0, 32, 18}, 32, 18));
    CHECK(!matches_panel(probe, probe.rect, 16, 9));
    probe.available = false;
    CHECK(!matches_panel(probe, probe.rect, 32, 18));
    try {
        LeiaOutput output(LeiaPtr(&probe), gpu().ctx.Get(), nullptr, probe.rect);
        CHECK(false);
    } catch (const LeiaError&) {}
    CHECK(probe.released && !probe.started);
}

TEST(leia_full_sbs_cached_between_refreshes) {
    Probe probe;
    const auto target = make_texture(gpu().device.Get(), 32, 18, DXGI_FORMAT_R8G8B8A8_UNORM,
                                     D3D11_BIND_RENDER_TARGET);
    {
        LeiaOutput output(LeiaPtr(&probe), gpu().ctx.Get(), nullptr, probe.rect);
        CHECK(probe.started && !probe.active);
        Eye left(16, 9, 0xff002381), right(16, 9, 0xff105307);
        output.update(left.view.Get(), right.view.Get());
        D3D11_TEXTURE2D_DESC packed{};
        output.pair().tex->GetDesc(&packed);
        CHECK(probe.input == output.pair().srv.Get() && probe.width == 16 && probe.height == 9);
        CHECK(packed.Width == 2u * UINT(probe.width) && packed.Height == UINT(probe.height));
        CHECK(packed.Format == DXGI_FORMAT_R8G8B8A8_UNORM);
        const auto read = [&] {
            return read_back(gpu().device.Get(), gpu().ctx.Get(), output.pair().tex.Get());
        };
        auto pixels = read();
        CHECK(pixels.size() == 32 * 9 * 4);
        CHECK(pixels[0] == 0x81 && pixels[15 * 4] == 0x81 && pixels[16 * 4] == 7 &&
              pixels[31 * 4] == 7 && pixels[31 * 4 + 1] == 0x53);
        for (int i = 0; i < 3; ++i) output.present(target.rtv.Get());
        CHECK(probe.active && probe.weaves == 3 && probe.sets == 1);
        output.suspend();
        CHECK(!probe.active);
        output.update(right.view.Get(), left.view.Get());
        CHECK(probe.sets == 1 && read()[0] == 7);
        Eye smaller(12, 9, 0xff8844aa);
        output.update(smaller.view.Get(), smaller.view.Get());
        pixels = read();
        CHECK(probe.sets == 2 && probe.width == 16 && probe.height == 9);
        CHECK(pixels[0] == 0 && pixels[4] == 0 && pixels[8] == 0xaa && pixels[14 * 4] == 0);
        probe.failed = true;
        try {
            output.present(target.rtv.Get());
            CHECK(false);
        } catch (const LeiaError&) {}
        probe.available = false;
        CHECK(!output.connected());
    }
    CHECK(probe.released && !probe.active);
}

TEST(leia_scene_with_hud_survives_full_width_copy) {
    auto& g = gpu();
    Probe probe;
    LeiaOutput output(LeiaPtr(&probe), g.ctx.Get(), nullptr, probe.rect);
    Scene clean(g.device.Get(), shaders()), whole(g.device.Get(), shaders());
    ReliefRenderer renderer(g.device.Get(), shaders());
    InterfaceLayer hud(g.device.Get(), shaders());
    SceneView view;
    view.reversed = true;
    constexpr int w = 640, h = 360;
    clean.render(g.ctx.Get(), w, h, view);
    view.hud = true;
    whole.render(g.ctx.Get(), w, h, view);
    renderer.render(g.ctx.Get(), clean.color().srv.Get(), clean.depth().srv.Get(),
                    DepthLayout(true), ReliefSettings{});
    hud.render(g.ctx.Get(), whole.color().srv.Get(), clean.color().srv.Get(), renderer,
               InterfaceSettings{}, 0.0f);
    output.update(hud.eye_linear(0), hud.eye_linear(1));
    const auto pair = grab(output.pair().tex.Get());
    CHECK(probe.width == w && probe.height == h);
    CHECK(pair.w == 2 * w && pair.h == h);
    if (pair.w != 2 * w || pair.h != h) return;
    const auto left = grab(hud.eye(0).tex.Get()), right = grab(hud.eye(1).tex.Get());
    CHECK(worst(left, right) > 0);
    CHECK(worst(left, grab(renderer.eye(0).tex.Get())) > 0);
    for (int y = 0; y < h; ++y) {
        CHECK(std::memcmp(pair.at(0, y), left.at(0, y), 4 * w) == 0);
        CHECK(std::memcmp(pair.at(w, y), right.at(0, y), 4 * w) == 0);
    }
}
