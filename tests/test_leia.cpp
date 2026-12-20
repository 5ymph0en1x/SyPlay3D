#include "apps/leia_output.h"
#include "check.h"
#include "relief/interface.h"
#include "relief_for_tests.h"
#include "scene/scene.h"

#include <cmath>
#include <limits>

using namespace sj3d;
using namespace sj3d::test;

namespace {

// No vendor SDK or display. Exercise the real GPU handoff up to the exact
// point where the optical weaver takes over.
struct Probe final : LeiaDevice {
    LeiaPanel calibration{2, 0.0128535f, 0, 1};
    bool adjustable = true, refuse = false;
    int reads = 0, writes = 0;
    bool read_panel(LeiaPanel& values) noexcept override {
        ++reads;
        values = calibration;
        return adjustable;
    }
    bool write_panel(const LeiaPanel& values) noexcept override {
        ++writes;
        if (refuse) return false;
        calibration = values;
        return true;
    }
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
        output.update(left.picture, right.picture);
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
        output.update(right.picture, left.picture);
        CHECK(probe.sets == 1 && read()[0] == 7);
        Eye smaller(12, 9, 0xff8844aa);
        output.update(smaller.picture, smaller.picture);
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

TEST(leia_weaver_uses_measured_values_without_compounding) {
    Probe probe;
    probe.calibration = {2, 0.0128535f, 0.003f, 0.98f};
    const auto factory = probe.calibration;
    {
        LeiaOutput output(LeiaPtr(&probe), gpu().ctx.Get(), nullptr, probe.rect);
        CHECK(output.adjustable() && probe.reads == 1 && probe.writes == 0);
        LeiaTuning t{-1, 1.3f, 0.97f, 1, 0};
        output.configure(t, shaders());
        CHECK(probe.calibration.mode == 2 && probe.writes == 1);
        CHECK(probe.calibration.fixed == factory.fixed * 1.3f);
        CHECK(probe.calibration.dynamic == factory.dynamic * 1.3f);
        CHECK(probe.calibration.contrast == factory.contrast * 0.97f);
        output.configure(t, shaders());
        t.lift = 0.02f;
        output.configure(t, shaders());
        CHECK(probe.writes == 1);
        t.mode = 1;
        t.strength = 2;
        output.configure(t, shaders());
        CHECK(probe.calibration.mode == 1 && probe.calibration.fixed == factory.fixed * 2);
        t.mode = 0;
        output.configure(t, shaders());
        CHECK(probe.calibration.mode == 0);
        output.configure({}, shaders());
        CHECK(probe.calibration == factory && probe.reads == 1);
        t.mode = 2;
        output.configure(t, shaders());
    }
    CHECK(probe.calibration == factory && probe.released);
}

TEST(leia_optional_panel_settings_and_invalid_input) {
    Probe probe;
    LeiaOutput output(LeiaPtr(&probe), gpu().ctx.Get(), nullptr, probe.rect);
    LeiaTuning t{-1, 1.3f, 0.97f, 0.95f, 0.02f};
    output.configure(t, shaders());
    CHECK(probe.calibration.dynamic == 0 && probe.calibration.fixed > 0.016f);
    probe.refuse = true;
    t.strength = 2;
    output.configure(t, shaders());
    CHECK(!output.adjustable() && output.tuning().remap());
    const int writes = probe.writes;
    output.configure({}, shaders());
    CHECK(probe.writes == writes);
    Probe invalid;
    invalid.calibration.fixed = std::numeric_limits<float>::quiet_NaN();
    LeiaOutput fallback(LeiaPtr(&invalid), gpu().ctx.Get(), nullptr, invalid.rect);
    fallback.configure(t, shaders());
    CHECK(!fallback.adjustable() && invalid.writes == 0);
    for (auto bad : {LeiaTuning{3}, LeiaTuning{-1, 3.1f}, LeiaTuning{-1, 1, 0.49f},
                     LeiaTuning{-1, 1, 1, 0.69f}, LeiaTuning{-1, 1, 1, 1, 0.11f},
                     LeiaTuning{-1, std::numeric_limits<float>::quiet_NaN()}}) {
        try {
            fallback.configure(bad, shaders());
            CHECK(false);
        } catch (const LeiaError&) {}
    }
}

TEST(leia_sdr_ghost_reduction_matches_gamma_and_keeps_captures_clean) {
    Probe probe;
    probe.adjustable = false;
    LeiaOutput output(LeiaPtr(&probe), gpu().ctx.Get(), nullptr, probe.rect);
    Eye left(12, 9, 0xff802000), right(12, 9, 0xff4090ff);
    output.update(left.picture, right.picture);
    const auto read = [&] { return read_back(gpu().device.Get(), gpu().ctx.Get(), output.pair().tex.Get()); };
    const auto raw = read();
    CHECK(raw[8] == 0 && raw[72] == 255);
    for (auto t : {LeiaTuning{-1, 1.3f, 0.97f, 0.95f, 0.02f}, LeiaTuning{-1, 1, 1, 1, 0.03f},
                   LeiaTuning{-1, 1, 1, 0.9f, 0}}) {
        output.configure(t, shaders());
        output.update(left.picture, right.picture);
        const auto adjusted = read();
        CHECK(adjusted.size() == raw.size() && adjusted[8] > 0 && adjusted[8] < 100);
        for (size_t i = 0; i < raw.size(); ++i) {
            const auto x = (i / 4) % 16;
            if (i % 4 == 3 || x < 2 || x >= 14) {
                CHECK(adjusted[i] == raw[i]);
                continue;
            }
            const double light = std::pow(raw[i] / 255.0, 2.2);
            const double encoded = std::pow(((light - 0.5) * t.squeeze + 0.5) * (1 - t.lift) + t.lift, 1 / 2.2);
            CHECK(std::abs(adjusted[i] - 255 * encoded) < 1.1);
        }
        const auto capture = output.capture();
        CHECK(read_back(gpu().device.Get(), gpu().ctx.Get(), capture.Get()) == raw);
        CHECK(read() == adjusted && !output.adjustable() && !probe.writes);
    }
    output.configure({}, shaders());
    output.update(left.picture, right.picture);
    CHECK(read() == raw && probe.sets == 1);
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
    output.update(hud.eye(0), hud.eye(1));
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
