// The interface, laid over the relief like subtitles.
#include <cmath>
#include <optional>
#include <random>

#include "addon/interface_watch.h"
#include "addon/kept_watch.h"
#include "addon/layer_watch.h"
#include "check.h"
#include "relief/interface.h"
#include "relief_for_tests.h"
#include "scene/scene.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

constexpr int kW = 640, kH = 360;

// A clean picture with a flat nearness, and things drawn over it.
struct Stage {
    Image clean{uint32_t(kW), uint32_t(kH), std::vector<uint8_t>(size_t(kW) * kH * 4)};
    Image whole;
    std::vector<float> q = std::vector<float>(size_t(kW) * kH, 0.0f);
    ReliefSettings relief;
    DepthLayout layout = {true};

    Stage() {
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                uint8_t* p = &clean.px[(size_t(y) * kW + x) * 4];
                p[0] = uint8_t(40 + (x * 3 + y) % 90);
                p[1] = uint8_t(60 + (x + y * 5) % 70);
                p[2] = uint8_t(30 + (x * 7) % 100);
                p[3] = 255;
            }
        whole = clean;
        relief.relief = 0.02f;
        relief.convergence_q = 0.025f;
    }
    void nearness(int x0, int y0, int x1, int y1, float value) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) q[size_t(y) * kW + x] = value;
    }
    void paint(int x0, int y0, int x1, int y1, uint8_t level = 255) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x)
                for (int c = 0; c < 3; ++c) whole.px[(size_t(y) * kW + x) * 4 + c] = level;
    }

    struct Laid {
        Image left, right, bare_left, layer;
        float depth, sight;             // chosen, as fractions of the width
        std::vector<float> disparity;
    };
    Laid lay(const InterfaceSettings& s, InterfaceLayer* kept = nullptr, float ms = 0.0f) {
        Gpu& g = gpu();
        static ReliefRenderer renderer(g.device.Get(), shaders());
        std::optional<InterfaceLayer> own;
        if (!kept) own.emplace(g.device.Get(), shaders());
        InterfaceLayer& layer = kept ? *kept : *own;
        const auto upload = [&](const Image& i) {
            return make_texture(g.device.Get(), i.w, i.h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                D3D11_BIND_SHADER_RESOURCE, i.px.data(), i.w * 4);
        };
        const Texture w = upload(whole), c = upload(clean);
        const Texture z = make_texture(g.device.Get(), kW, kH, DXGI_FORMAT_R32_FLOAT,
                                       D3D11_BIND_SHADER_RESOURCE, q.data(), kW * 4);
        renderer.render(g.ctx.Get(), c.srv.Get(), z.srv.Get(), layout, relief);
        layer.render(g.ctx.Get(), w.srv.Get(), c.srv.Get(), renderer, s, ms);

        D3D11_BUFFER_DESC desc;
        layer.chosen()->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> staging;
        check(g.device->CreateBuffer(&desc, nullptr, &staging), "staging");
        g.ctx->CopyResource(staging.Get(), layer.chosen());
        D3D11_MAPPED_SUBRESOURCE map;
        check(g.ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "map");
        float chosen[2];
        std::memcpy(chosen, map.pData, sizeof chosen);
        g.ctx->Unmap(staging.Get(), 0);
        return {grab(layer.eye(0).tex.Get()),    grab(layer.eye(1).tex.Get()),
                grab(renderer.eye(0).tex.Get()), grab(layer.layer().tex.Get()),
                chosen[0] / kW,                  chosen[1] / kW,
                grab_floats(renderer.disparity().tex.Get())};
    }
};

// First white pixel of a row, -1 without any.
int first_white(const Image& i, int y) {
    for (int x = 0; x < int(i.w); ++x)
        if (i.at(x, y)[0] > 250 && i.at(x, y)[1] > 250 && i.at(x, y)[2] > 250) return x;
    return -1;
}

}  // namespace

TEST(interface_layer_gives_the_picture_back) {
    // Whatever was blended: the layer over the clean picture is the game's picture.
    Stage s;
    std::mt19937 dice(7);
    for (size_t i = 0; i < s.whole.px.size(); i += 4) {
        const float a = (dice() % 5) / 4.0f;
        for (int c = 0; c < 3; ++c)
            s.whole.px[i + c] = uint8_t(std::lround(s.clean.px[i + c] * (1 - a) +
                                                    (dice() % 256) * a));
    }
    const auto laid = s.lay({});
    int worst = 0;
    for (size_t i = 0; i < s.whole.px.size(); i += 4)
        for (int c = 0; c < 3; ++c) {
            const float back = laid.layer.px[i + c] +
                               s.clean.px[i + c] * (1.0f - laid.layer.px[i + 3] / 255.0f);
            worst = (std::max)(worst, std::abs(int(std::lround(back)) - s.whole.px[i + c]));
        }
    CHECK_MSG(worst <= 1, "%d", worst);
}

TEST(layers_white_ink_in_linear_light) {
    Stage s;
    const uint8_t bg[]={33,105,173};
    for (size_t i=0;i<s.clean.px.size();i+=4) for (int c=0;c<3;++c) {
        const double v=std::pow((bg[c]/255.+.055)/1.055,2.4);
        const double blended=1.055*std::pow(.5+.5*v,1/2.4)-.055;
        s.clean.px[i+c]=bg[c];
        s.whole.px[i+c]=uint8_t(std::lround(255*blended));
    }
    InterfaceSettings mode;
    mode.follow=false;
    CHECK(s.lay(mode).layer.at(440,28)[3]>150);
    mode.linear_hud=true;
    const auto laid=s.lay(mode);
    CHECK(std::abs(laid.layer.at(440,28)[3]-128)<=2);
    for (const Image* eye:{&laid.left,&laid.right})
        for (int c=0;c<3;++c)
            CHECK(std::abs(eye->at(440,28)[c]-s.whole.at(440,28)[c])<=1);
}

TEST(interface_none_changes_nothing) {
    Stage s;
    s.nearness(200, 100, 300, 250, 0.05f);
    const auto laid = s.lay({});
    CHECK(worst(laid.left, laid.bare_left) == 0);
}

TEST(interface_is_flat_and_at_its_depth) {
    Stage s;
    s.nearness(0, 0, kW, kH, 0.02f);
    s.nearness(80, 300, 120, 330, 0.04f);   // would cut the bar in two in the relief
    s.paint(50, 310, 200, 320);
    InterfaceSettings set;
    set.follow = false;
    set.depth = 10.0f / kW;                 // ten pixels in front
    const auto laid = s.lay(set);
    for (int y : {311, 315, 319}) {
        CHECK_MSG(first_white(laid.left, y) == 55, "%d", first_white(laid.left, y));
        CHECK_MSG(first_white(laid.right, y) == 45, "%d", first_white(laid.right, y));
        int wide = 0;
        for (int x = 0; x < kW; ++x) wide += laid.left.at(x, y)[0] == 255;
        CHECK_MSG(wide == 150, "%d", wide);
    }
}

TEST(interface_stays_in_front_of_what_it_covers) {
    Stage s;
    s.nearness(0, 0, kW, kH, 0.02f);
    s.paint(40, 300, 180, 330);
    const auto over_far = s.lay({});
    CHECK_MSG(std::abs(over_far.depth) < 0.001f, "%g", over_far.depth);   // the screen
    s.nearness(0, 260, 320, kH, 0.035f);    // something comes out right there
    const auto over_near = s.lay({});
    const float there = over_near.disparity[size_t(310) * kW + 100] / kW;
    CHECK(there > 0.004f);
    CHECK_MSG(over_near.depth > there && over_near.depth < there + 0.004f, "%g against %g",
              over_near.depth, there);
    // Never beyond the limit, however near the thing.
    s.nearness(0, 260, 320, kH, 1.0f);
    CHECK(s.lay({}).depth <= InterfaceSettings().limit * 1.001f);
    // A corner of it over a rifle does not pull it all forward.
    s.nearness(0, 260, 320, kH, 0.02f);
    s.nearness(172, 300, 320, kH, 1.0f);
    CHECK(s.lay({}).depth < 0.001f);
}

TEST(interface_sight_goes_where_it_aims) {
    for (const float aimed : {0.005f, 0.035f}) {
        Stage s;
        s.nearness(0, 0, kW, kH, 0.02f);
        s.nearness(280, 140, 360, 220, aimed);
        s.paint(kW / 2 - 1, kH / 2 - 8, kW / 2 + 1, kH / 2 + 8);     // the sight
        s.paint(40, 300, 180, 330);                                  // the rest
        const auto laid = s.lay({});
        const float there = laid.disparity[size_t(kH / 2) * kW + kW / 2] / kW;
        CHECK_MSG(std::abs(laid.sight - there) < 0.0008f, "%g against %g", laid.sight, there);
        CHECK(std::abs(laid.depth) < 0.001f);
        const int expected = int(std::lround(kW / 2 - 1 + 0.5f * laid.sight * kW));
        CHECK_MSG(std::abs(first_white(laid.left, kH / 2) - expected) <= 1, "%d against %d",
                  first_white(laid.left, kH / 2), expected);
    }
}

TEST(interface_sight_where_the_game_has_it) {
    // Prey: the sight is at 57.5 % of the height, its lines as far as 120 pixels of
    // 1440 from there; names of places come and go around it.
    Stage s;
    s.nearness(0, 0, kW, kH, 0.005f);               // all of it far behind
    const int cx = 320, cy = 207;                   // the pixel after the point
    const auto tick = [&](int x0, int y0, int x1, int y1) { s.paint(x0, y0, x1, y1); };
    tick(cx - 1, cy - 30, cx + 1, cy - 25);         // above, below, left, right
    tick(cx - 1, cy + 25, cx + 1, cy + 30);
    tick(cx - 30, cy - 1, cx - 25, cy + 1);
    tick(cx + 25, cy - 1, cx + 30, cy + 1);
    s.paint(260, 180, 300, 186);                    // a name, well inside its place
    s.paint(200, 190, 290, 196);                    // another, across its edge
    InterfaceSettings set;
    set.sight_y = 0.575f;
    const auto laid = s.lay(set);
    const float there = laid.disparity[size_t(cy) * kW + cx] / kW;
    CHECK(there < -0.01f);
    CHECK_MSG(std::abs(laid.sight - there) < 0.0008f, "%g against %g", laid.sight, there);
    CHECK_MSG(std::abs(laid.depth) < 0.001f, "%g", laid.depth);
    // All four lines moved by the same, the names not at all.
    const int by = int(std::lround(0.5f * laid.sight * kW));
    const auto white = [&](int x, int y) { return laid.left.at(x, y)[0] > 225; };
    CHECK(white(cx + by, cy - 28) && !white(cx - by, cy - 28));
    CHECK(white(cx + by, cy + 28) && !white(cx - by, cy + 28));
    CHECK(white(cx - 28 + by, cy) && white(cx + 28 + by, cy));
    for (int x : {262, 280, 298}) CHECK_MSG(white(x, 183), "%d", x);
    for (int x : {202, 250, 288}) CHECK_MSG(white(x, 193), "%d", x);
    CHECK(!white(258, 183) && !white(302, 183));
}

TEST(interface_sight_ignores_the_weapon_that_shakes) {
    // Prey: at rest the barrel is 22 pixels from the point aimed at; when it shakes
    // it covers it. The sight must not jump to the barrel and back.
    for (const bool all_of_it : {false, true}) {
        Stage s;
        s.layout = {true, 0.88f, 1.0f};
        s.nearness(0, 0, kW, kH, 0.005f);
        s.paint(kW / 2 - 1, kH / 2 - 8, kW / 2 + 1, kH / 2 + 8);
        InterfaceLayer layer(gpu().device.Get(), shaders());
        const float at_rest = s.lay({}, &layer).sight;
        CHECK(at_rest < -0.01f);
        const int a = all_of_it ? 60 : 1;               // the whole middle, or most of it
        s.nearness(kW / 2 - a, kH / 2 - a, kW, kH, 0.892f);
        float worst = 0;
        for (int i = 0; i < 12; ++i)
            worst = (std::max)(worst,
                               std::abs(s.lay({}, &layer, 16.7f).sight - at_rest));
        CHECK_MSG(worst < 0.0008f, "%g", worst);
    }
}

TEST(interface_sight_that_opens_stays_whole) {
    // Shooting: its lines go twice as far from the middle as at rest.
    Stage s;
    s.nearness(0, 0, kW, kH, 0.005f);
    const int cx = kW / 2, cy = kH / 2;
    for (const int out : {30, 60, 70}) {
        s.whole = s.clean;
        s.paint(cx - 1, cy - out - 5, cx + 1, cy - out);
        s.paint(cx - 1, cy + out, cx + 1, cy + out + 5);
        s.paint(cx - out - 5, cy - 1, cx - out, cy + 1);
        s.paint(cx + out, cy - 1, cx + out + 5, cy + 1);
        const auto laid = s.lay({});
        const int by = int(std::lround(0.5f * laid.sight * kW));
        CHECK(by <= -4);
        CHECK_MSG(laid.left.at(cx + by, cy - out - 3)[0] > 225 &&
                      laid.left.at(cx + by, cy + out + 3)[0] > 225 &&
                      laid.left.at(cx - out - 3 + by, cy)[0] > 225 &&
                      laid.left.at(cx + out + 3 + by, cy)[0] > 225,
                  "%d", out);
    }
}

TEST(interface_sight_follows_its_target_at_once) {
    Stage s;
    s.nearness(0, 0, kW, kH, 0.005f);
    s.paint(kW / 2 - 1, kH / 2 - 8, kW / 2 + 1, kH / 2 + 8);
    InterfaceLayer layer(gpu().device.Get(), shaders());
    const float start = s.lay({}, &layer).sight;
    s.nearness(0, 0, kW, kH, 0.035f);
    const float end = s.lay({}).sight;
    float now = start;
    for (int i = 0; i < 6; ++i) now = s.lay({}, &layer, 16.7f).sight;   // a tenth of a second
    CHECK_MSG(now > start + 0.9f * (end - start), "%g, from %g to %g", now, start, end);
}

TEST(interface_a_menu_over_the_middle_stays_in_one_piece) {
    Stage s;
    s.nearness(0, 0, kW, kH, 0.005f);
    s.paint(200, 150, 440, 210, 200);
    const auto laid = s.lay({});
    CHECK_MSG(laid.sight == laid.depth, "%g against %g", laid.sight, laid.depth);
}

TEST(interface_depth_moves_smoothly) {
    Stage s;
    s.nearness(0, 0, kW, kH, 0.02f);
    s.paint(40, 300, 180, 330);
    InterfaceLayer layer(gpu().device.Get(), shaders());
    const float start = s.lay({}, &layer).depth;
    s.nearness(0, 260, 320, kH, 0.035f);
    const float soon = s.lay({}, &layer, 16.7f).depth;
    float later = soon;
    for (int i = 0; i < 90; ++i) later = s.lay({}, &layer, 16.7f).depth;
    const float end = s.lay({}).depth;
    CHECK(soon > start && soon < start + 0.15f * (end - start));
    CHECK_MSG(std::abs(later - end) < 0.0003f, "%g against %g", later, end);
}

TEST(interface_against_the_two_true_eyes) {
    // The true eyes of the test scene have their interface on the screen plane.
    const float relief = 0.02f, screen = 4.0f;
    const uint32_t w = 1280, h = 720;
    Scene scene(gpu().device.Get(), shaders());
    SceneView v;
    v.screen_depth = screen;
    v.reversed = v.weapon = true;
    const float b = Scene::baseline_for(relief, screen);
    ReliefSettings s;
    s.relief = relief;
    s.convergence_q = Scene::nearness_of(screen);
    s.soft = s.hard = 0.06f;

    v.eye_offset = -b / 2;
    scene.render(gpu().ctx.Get(), w, h, v);
    const Image bare = grab(scene.color().tex.Get());
    v.hud = true;
    scene.render(gpu().ctx.Get(), w, h, v);
    const Image truth = grab(scene.color().tex.Get());
    v.eye_offset = 0;
    scene.render(gpu().ctx.Get(), w, h, v);
    const Image whole = grab(scene.color().tex.Get());
    v.hud = false;
    scene.render(gpu().ctx.Get(), w, h, v);
    const Texture whole_tex = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                           D3D11_BIND_SHADER_RESOURCE, whole.px.data(), w * 4);
    ReliefRenderer renderer(gpu().device.Get(), shaders());
    // As it was: the interface follows the depth of what is behind it.
    renderer.render(gpu().ctx.Get(), whole_tex.srv.Get(), scene.depth().srv.Get(), true, s);
    const Image followed = grab(renderer.eye(0).tex.Get());
    renderer.render(gpu().ctx.Get(), scene.color().srv.Get(), scene.depth().srv.Get(), true, s);
    InterfaceLayer layer(gpu().device.Get(), shaders());
    InterfaceSettings flat;
    flat.follow = false;
    layer.render(gpu().ctx.Get(), whole_tex.srv.Get(), scene.color().srv.Get(), renderer, flat,
                 0);
    const Image laid = grab(layer.eye(0).tex.Get());
    // Where the interface is, and where it may have strayed to.
    std::vector<bool> around(size_t(w) * h);
    for (int y = 0; y < int(h); ++y)
        for (int x = 0; x < int(w); ++x)
            if (std::abs(truth.at(x, y)[0] - bare.at(x, y)[0]) +
                    std::abs(truth.at(x, y)[1] - bare.at(x, y)[1]) >= 12)
                for (int k = (std::max)(x - 20, 0); k <= (std::min)(x + 20, int(w) - 1); ++k)
                    around[size_t(y) * w + k] = true;
    const auto quality = [&](const Image& got) {
        double sum = 0, count = 0;
        for (size_t i = 0; i < truth.px.size(); ++i) {
            if (i % 4 == 3 || !around[i / 4]) continue;
            sum += std::pow(double(got.px[i]) - truth.px[i], 2);
            ++count;
        }
        return 10 * std::log10(65025 * count / (sum + 1e-9));
    };
    // The same when only the interface alone is known.
    InterfaceLayer other(gpu().device.Get(), shaders());
    ID3D11ShaderResourceView* const under =
        other.under(gpu().ctx.Get(), whole_tex.srv.Get(), layer.layer().srv.Get());
    renderer.render(gpu().ctx.Get(), under, scene.depth().srv.Get(), true, s);
    other.render(gpu().ctx.Get(), whole_tex.srv.Get(), under, renderer, flat, 0);
    const Image alone = grab(other.eye(0).tex.Get());
    std::printf("    interface in the relief %.1f dB, laid over it %.1f dB, from a layer alone "
                "%.1f dB\n", quality(followed), quality(laid), quality(alone));
    CHECK(quality(laid) > quality(followed) + 6);
    CHECK(quality(alone) > quality(laid) - 2);
}

TEST(interface_picture_under_a_layer) {
    // Far from the interface, the picture to the bit; under it, what is around; a veil
    // over everything stays with the scene; and all of it covered is all interface.
    Gpu& g = gpu();
    Image whole{uint32_t(kW), uint32_t(kH), std::vector<uint8_t>(size_t(kW) * kH * 4, 255)};
    Image alone{uint32_t(kW), uint32_t(kH), std::vector<uint8_t>(size_t(kW) * kH * 4, 0)};
    const auto value = [](int x, int y, int c) { return uint8_t(60 + x / 8 + (c ? y / 8 : 0)); };
    const auto covered = [](int x, int y) {
        return (x >= 100 && x < 420 && y >= 60 && y < 200) || (x >= 500 && x < 503) ||
               (y >= 300 && y < 304 && x > 40);
    };
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x)
            for (int c = 0; c < 3; ++c) {
                const size_t at = (size_t(y) * kW + x) * 4;
                whole.px[at + c] = covered(x, y) ? uint8_t(250 - 120 * c) : value(x, y, c);
                alone.px[at + 3] = covered(x, y) ? 200 : 8;
            }
    InterfaceLayer layer(g.device.Get(), shaders());
    const auto under = [&] {
        const auto upload = [&](const Image& i) {
            return make_texture(g.device.Get(), i.w, i.h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                D3D11_BIND_SHADER_RESOURCE, i.px.data(), i.w * 4);
        };
        const Texture w = upload(whole), a = upload(alone);
        ComPtr<ID3D11Resource> r;
        layer.under(g.ctx.Get(), w.srv.Get(), a.srv.Get())->GetResource(&r);
        ComPtr<ID3D11Texture2D> t;
        check(r.As(&t), "a texture");
        return grab(t.Get());
    };
    const Image got = under();
    int kept = 0, filled = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            bool near_it = false;
            for (int k = 0; k < 25; ++k) near_it |= covered(x + k % 5 - 2, y + k / 5 - 2);
            for (int c = 0; c < 3; ++c) {
                const int off = std::abs(got.at(x, y)[c] - value(x, y, c));
                (near_it ? filled : kept) = (std::max)(near_it ? filled : kept, off);
            }
        }
    std::printf("    worst difference: %d far from it, %d under it\n", kept, filled);
    CHECK(kept == 0);
    CHECK(filled <= 14);
    // All of it covered, as by a menu: all of it is interface.
    for (uint8_t& v : alone.px) v = 200;
    CHECK(int(under().at(320, 180)[0]) == 0);
}

TEST(interface_bent_like_an_old_screen) {
    // Cyberpunk lays its interface on a curved glass: the layer is straight, the picture is
    // not. What is under it must be looked for where it is shown.
    Gpu& g = gpu();
    InterfaceSettings bent;
    bent.curve_x = 0.0093f;
    bent.curve_y = 0.0825f;
    const auto in_layer = [](int x, int y) {        // a map in the corner, and a line
        return (x >= 540 && x < 620 && y >= 25 && y < 100) || (x > 20 && x < 120 && y == 330);
    };
    Image whole{uint32_t(kW), uint32_t(kH), std::vector<uint8_t>(size_t(kW) * kH * 4, 255)};
    Image alone{uint32_t(kW), uint32_t(kH), std::vector<uint8_t>(size_t(kW) * kH * 4, 0)};
    const auto scene = [](int x, int y) { return uint8_t(40 + x / 10 + y / 10); };
    int moved = 0;
    for (int y = 0; y < kH; ++y)
        for (int x = 0; x < kW; ++x) {
            if (in_layer(x, y)) alone.px[(size_t(y) * kW + x) * 4 + 3] = 200;
            const float nx = (x + 0.5f) / kW * 2 - 1, ny = (y + 0.5f) / kH * 2 - 1;
            const int lx = int(((nx * (1 - bent.curve_x * ny * ny)) * 0.5f + 0.5f) * kW);
            const int ly = int(((ny * (1 - bent.curve_y * nx * nx)) * 0.5f + 0.5f) * kH);
            const bool here = in_layer(lx, ly);
            moved += here != in_layer(x, y);
            for (int c = 0; c < 3; ++c)
                whole.px[(size_t(y) * kW + x) * 4 + c] = here ? 250 : scene(x, y);
        }
    CHECK(moved > 500);                             // it does matter
    InterfaceLayer layer(g.device.Get(), shaders());
    const auto worst_left = [&](const InterfaceSettings& s) {
        const auto upload = [&](const Image& i) {
            return make_texture(g.device.Get(), i.w, i.h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                D3D11_BIND_SHADER_RESOURCE, i.px.data(), i.w * 4);
        };
        const Texture w = upload(whole), a = upload(alone);
        ComPtr<ID3D11Resource> r;
        layer.under(g.ctx.Get(), w.srv.Get(), a.srv.Get(), s)->GetResource(&r);
        ComPtr<ID3D11Texture2D> t;
        check(r.As(&t), "a texture");
        const Image got = grab(t.Get());
        int worst = 0;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x)
                worst = (std::max)(worst, std::abs(int(got.at(x, y)[0]) - scene(x, y)));
        return worst;
    };
    CHECK_MSG(worst_left(bent) <= 12, "%d", worst_left(bent));
    CHECK(worst_left({}) > 100);                    // taken as straight: the map is left there
}

TEST(interface_that_hides_everything_is_flat) {
    // Cyberpunk's opening film, 12 December 2026: it is played in the interface, solid,
    // over a world that is empty but for its floor. The film took the floor's relief.
    Gpu& g = gpu();
    Stage s;
    for (int y = kH / 2; y < kH; ++y) s.nearness(0, y, kW, y + 1, 0.06f * (y - kH / 2) / kH);
    Image solid{uint32_t(kW), uint32_t(kH), std::vector<uint8_t>(size_t(kW) * kH * 4, 255)};
    InterfaceLayer layer(g.device.Get(), shaders());
    ReliefRenderer renderer(g.device.Get(), shaders());
    const auto upload = [&](const Image& i) {
        return make_texture(g.device.Get(), i.w, i.h, DXGI_FORMAT_R8G8B8A8_UNORM,
                            D3D11_BIND_SHADER_RESOURCE, i.px.data(), i.w * 4);
    };
    const Texture film = upload(s.whole), z = make_texture(
        g.device.Get(), kW, kH, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE, s.q.data(),
        kW * 4);
    const auto show = [&](const Image& alone) {
        const Texture a = upload(alone);
        ID3D11ShaderResourceView* const under =
            layer.under(g.ctx.Get(), film.srv.Get(), a.srv.Get());
        renderer.render(g.ctx.Get(), under, z.srv.Get(), s.layout, s.relief);
        layer.render(g.ctx.Get(), film.srv.Get(), under, renderer, {}, 16.0f);
        return (std::max)(worst(grab(layer.eye(0).tex.Get()), s.whole),
                          worst(grab(layer.eye(1).tex.Get()), s.whole));
    };
    Image nothing = solid;
    for (uint8_t& v : nothing.px) v = 0;
    CHECK(show(nothing) > 20);              // the world itself: in relief
    CHECK_MSG(show(solid) <= 1, "%d", show(solid));
    CHECK(show(nothing) > 20);
}

TEST(interface_layer_found_among_others) {
    using What = LayerWatch::What;
    LayerWatch w;
    w.add({1, What::Laid, 0}, 640);         // nobody saw it emptied
    CHECK(!w.choose().id);
    w.add({2, What::Emptied, 1}, 640);
    CHECK(!w.choose().id);                  // nothing on it: no interface
    w.add({2, What::Laid, 0}, 640);
    CHECK(w.choose().id == 2 && w.choose().empty_alpha == 1 && w.choose().draws == 1);
    w.add({0, What::Elsewhere, 456});       // a small picture of something
    CHECK(w.choose().id == 2);
    w.add({0, What::Elsewhere, 640});       // as large: the picture is not finished
    CHECK(!w.choose().id);
    w.add({2, What::Laid, 0}, 640);
    CHECK(w.choose().id == 2 && w.choose().draws == 2);
    w.add({2, What::Covered, 0}, 640);      // a whole picture, or a scene with its depth
    w.add({2, What::Laid, 0}, 640);
    CHECK(!w.choose().id);
    w.add({3, What::Emptied, 0}, 640);
    w.add({3, What::Laid, 0}, 640);
    CHECK(w.choose().id == 3 && w.choose().empty_alpha == 0);
    w.next_frame();
    CHECK(!w.choose().id);
}

// Unreal, in HDR: the interface on a layer of its own, the finished picture kept as it
// is, the layer laid over it, and that picture copied onto the shown one.
TEST(interface_layer_laid_over_a_picture_that_stands_for_the_shown_one) {
    using What = LayerWatch::What;
    LayerWatch w;
    w.add({0, What::Elsewhere, 640, 59});   // the scene, on the game's own picture
    w.add({7, What::Emptied, 0}, 640);
    w.add({7, What::Laid, 0}, 640);
    CHECK(w.choose().id == 7);
    w.add({0, What::Kept, 0, 59});          // nothing to this watch
    w.add({0, What::Elsewhere, 640, 59});   // the layer is laid: as large, elsewhere
    CHECK(!w.choose().id);
    w.add({0, What::Stood, 0, 59});         // but that picture is the one shown
    CHECK(w.choose().id == 7);
    w.add({0, What::Final, 640, 3});        // and a draw on the shown one changes nothing
    CHECK(w.choose().id == 7);

    // Another picture drawn on as well: nothing says the layer was the last thing.
    w.next_frame();
    w.add({7, What::Emptied, 0}, 640);
    w.add({7, What::Laid, 0}, 640);
    w.add({0, What::Elsewhere, 640, 59});
    w.add({0, What::Elsewhere, 640, 60});
    w.add({0, What::Stood, 0, 59});
    CHECK(!w.choose().id);
    // Not named, as a capture that does not follow such pictures tells it: never.
    w.next_frame();
    w.add({7, What::Emptied, 0}, 640);
    w.add({7, What::Laid, 0}, 640);
    w.add({0, What::Elsewhere, 640});
    w.add({0, What::Stood, 0, 59});
    CHECK(!w.choose().id);
    // Another picture than the one drawn on is shown.
    w.next_frame();
    w.add({7, What::Emptied, 0}, 640);
    w.add({7, What::Laid, 0}, 640);
    w.add({0, What::Elsewhere, 640, 59});
    w.add({0, What::Stood, 0, 60});
    CHECK(!w.choose().id);
    // A new picture: nothing is remembered.
    w.next_frame();
    w.add({0, What::Stood, 0, 59});
    CHECK(!w.choose().id);
}

// Which of the copies a game made is its picture before the interface. Layer 7, 640
// wide; the game's own picture 59; the shown one 3.
TEST(interface_kept_picture_is_the_one_before_the_layer_was_laid) {
    // Unreal, in HDR: the layer, a copy of the picture, the layer laid over it, and
    // the picture copied whole onto the shown one.
    KeptWatch w;
    w.drew(59, 640);                        // the scene
    w.drawn(7);
    w.kept(59, 0);
    w.drew(59, 640);
    CHECK(w.under(7, 640, 3).copy == -1);   // nothing says yet that it is shown
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == 0 && w.under(7, 640, 3).same);
    CHECK(w.under(8, 640, 3).copy == -1);   // another layer was never drawn on

    // Kept once more after the layer was laid: the first one is the picture under.
    w.next_frame();
    w.drawn(7);
    w.kept(59, 0);
    w.drew(59, 640);
    w.kept(59, 1);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == 0);
    // Kept twice before: the last one.
    w.next_frame();
    w.kept(59, 0);
    w.drew(59, 640);
    w.drawn(7);
    w.kept(59, 1);
    w.drew(59, 640);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == 1);
    // Kept before the layer was drawn, and nothing else drawn on the picture since.
    w.next_frame();
    w.drew(59, 640);
    w.kept(59, 0);
    w.drawn(7);
    w.drew(59, 640);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == 0);

    // The layer laid on the shown picture itself, kept before.
    w.next_frame();
    w.drew(3, 640);
    w.drawn(7);
    w.kept(3, 0);
    w.drew(3, 640);
    CHECK(w.under(7, 640, 3).copy == 0 && w.under(7, 640, 3).same);
    // The picture copied onto the shown one first, the layer laid there.
    w.next_frame();
    w.drew(59, 640);
    w.stood(59);
    w.drawn(7);
    w.kept(3, 0);
    w.drew(3, 640);
    CHECK(w.under(7, 640, 3).copy == 0);
    // Kept from one picture, laid over another that is then shown: taken, and said.
    w.next_frame();
    w.drawn(7);
    w.kept(59, 0);
    w.drew(60, 640);
    w.stood(60);
    CHECK(w.under(7, 640, 3).copy == 0 && !w.under(7, 640, 3).same);
    // One draw for each eye, half as wide.
    w.next_frame();
    w.drawn(7);
    w.kept(59, 0);
    w.drew(59, 320);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == 0);

    // Nothing kept: the interface stays in the picture, and why is said.
    w.next_frame();
    w.drawn(7);
    w.drew(59, 640);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == -1 && std::string(w.under(7, 640, 3).why).find("no copy") == 0);
    // Kept only after the layer was laid.
    w.next_frame();
    w.drawn(7);
    w.drew(59, 640);
    w.kept(59, 0);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == -1);
    // Only small things drawn after the layer: a pointer, a mark.
    w.next_frame();
    w.drawn(7);
    w.kept(59, 0);
    w.drew(59, 64);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == -1 &&
          std::string(w.under(7, 640, 3).why).find("nothing wide") == 0);
    // Drawn on a picture that is never shown.
    w.next_frame();
    w.drawn(7);
    w.kept(59, 0);
    w.drew(59, 640);
    CHECK(w.under(7, 640, 3).copy == -1 &&
          std::string(w.under(7, 640, 3).why).find("not shown") != std::string::npos);
    // The scene finished after the layer was drawn, then kept, then the layer laid.
    w.next_frame();
    w.drawn(7);
    w.drew(59, 640);
    w.kept(59, 0);
    w.drew(59, 640);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == 0);
    // The layer blended straight over the picture, which is kept only afterwards, for
    // something else: that copy has the interface on it.
    w.next_frame();
    w.drawn(7);
    w.drew(59, 640, true);
    w.kept(59, 0);
    w.drew(59, 640);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == -1 &&
          std::string(w.under(7, 640, 3).why).find("blended") != std::string::npos);
    // Kept before the layer, but the picture went on being drawn: not the last state.
    w.next_frame();
    w.kept(59, 0);
    w.drew(59, 640);
    w.drawn(7);
    w.drew(59, 640);
    w.stood(59);
    CHECK(w.under(7, 640, 3).copy == -1);
    // The scene drawn before the layer does not count as laying it.
    w.next_frame();
    w.kept(59, 0);
    w.drew(59, 640);
    w.stood(59);
    w.drawn(7);
    CHECK(w.under(7, 640, 3).copy == -1);
    CHECK(w.account() == "1 copies kept, 1 pictures drawn on, 1 copied onto the shown one");
}

TEST(interface_watch_intermediate_needs_a_complete_chain) {
    IntermediateWatch w;
    CHECK(!w.draw(96, 3, false, true, true));
    CHECK(w.draw(96, 18, true, true, true));
    CHECK(!w.ready());
    for (int i=1;i<28;++i) CHECK(!w.draw(96, 42, true, true, true));
    CHECK(w.accepts(96) && !w.accepts(95));
    w.discard(95);
    CHECK(w.accepts(96));
    w.discard(96);
    CHECK(!w.ready());
    CHECK(!w.draw(96, 6, false, false, true));
    CHECK(!w.draw(96, 12, true, true, true));
    CHECK(!w.draw(96, 6, false, true, true));
    CHECK(w.draw(96, 12, true, true, true));
    CHECK(!w.draw(96, 12, true, true, false));
    CHECK(!w.draw(96, 12, true, true, true));
    CHECK(!w.ready());
}

TEST(interface_watch_finds_the_last_clean_moment) {
    InterfaceWatch w;
    CHECK(!w.draw(50000, false, true));     // the scene itself
    CHECK(!w.draw(3, true, true));          // over no finished picture: unknown
    CHECK(!w.known());
    w.next_frame();
    CHECK(!w.draw(3, false, true));         // the finished picture
    CHECK(!w.known());
    CHECK(w.draw(270, true, true) && w.known());
    CHECK(!w.draw(4, false, true));         // a mask
    CHECK(!w.draw(410, true, true) && w.known());
    CHECK(!w.draw(3, false, true));         // the whole picture redone
    CHECK(!w.known());
    CHECK(w.draw(64, true, true) && w.known());
    w.next_frame();
    CHECK(!w.known());
    CHECK(!w.draw(3, false, false));        // a corner of it is not the picture
    CHECK(!w.draw(64, true, true));
    w.next_frame();
    CHECK(!w.draw(6, false, true));         // two triangles, nothing before
    CHECK(w.draw(64, true, true));
    w.next_frame();
    w.replaced();
    CHECK(w.draw(64, true, true));
}
