// A still picture over a depth that trembles (shaders/steady.hlsl).
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <memory>

#include "check.h"
#include "bridge/motion_channel.h"
#include "relief/steady.h"
#include "relief_for_tests.h"
#include "scene/scene.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

// Unreal's eight positions of the camera inside the pixel (Halton 2, 3).
float halton(int i, int base) {
    float f = 1, r = 0;
    for (; i; i /= base) { f /= float(base); r += f * float(i % base); }
    return r - .5f;
}

struct Wall {
    int w, h;
    std::vector<float> z;
    std::vector<uint8_t> rgb;
    Wall(int width, int height, float q) : w(width), h(height), z(w * h, q), rgb(w * h * 4, 90) {}
    std::pair<Texture, Texture> textures() const {
        auto* d = gpu().device.Get();
        return {make_texture(d, w, h, DXGI_FORMAT_R32_FLOAT, D3D11_BIND_SHADER_RESOURCE, z.data(), w * 4),
                make_texture(d, w, h, DXGI_FORMAT_R8G8B8A8_UNORM, D3D11_BIND_SHADER_RESOURCE, rgb.data(), w * 4)};
    }
};

struct Bench {
    SteadyDepth steady{gpu().device.Get(), shaders()};
    uint64_t id = 0;
    double ms = 1000;
    std::vector<float> operator()(const Wall& p, bool reversed = true, uint32_t excluded = 0,
                                  double step = 42) {
        const auto [z, c] = p.textures();
        ms += step;
        auto* out = steady.process(gpu().ctx.Get(), z.srv.Get(), c.srv.Get(), reversed, ++id, ms, excluded);
        ComPtr<ID3D11Resource> r;
        out->GetResource(&r);
        ComPtr<ID3D11Texture2D> t;
        check(r.As(&t), "steady output");
        return grab_floats(t.Get());
    }
};

constexpr float kNear = .0037f, kFar = .0019f;   // a bar of Hellraiser's grid, its wall

}  // namespace

TEST(steady_holds_a_trembling_edge_on_its_near_plane) {
    for (bool reversed : {true, false}) {
        Bench b;
        const auto hw = [&](float q) { return reversed ? q : 1 - q; };
        Wall p(16, 16, hw(kFar));
        std::vector<float> out;
        for (int n = 0; n < 40; ++n) {
            p.z[5 * 16 + 5] = hw(n % 2 ? kFar : kNear);
            out = b(p, reversed);
            if (n < 3) CHECK(out[5 * 16 + 5] == p.z[5 * 16 + 5]);        // nothing known yet
            if (n >= 4) CHECK(std::fabs(out[5 * 16 + 5] - hw(kNear)) < 4e-6f);
            CHECK(out[4 * 16 + 5] == hw(kFar));                        // nothing spreads
        }
    }
}

TEST(steady_follows_every_single_event_at_once) {
    // An object arrives, stays, leaves: with the same dark colour throughout.
    Bench b;
    Wall p(16, 16, kFar);
    for (int n = 0; n < 60; ++n) {
        const bool here = n >= 10 && n < 14 || n >= 30 && n < 50;
        for (int y = 4; y < 12; ++y) for (int x = 4; x < 12; ++x) p.z[y * 16 + x] = here ? kNear : kFar;
        CHECK(b(p) == p.z);
    }
}

TEST(steady_lets_go_of_what_moves_and_of_what_has_gone) {
    const int at = 5 * 16 + 5;
    const auto learn = [&](Bench& b, Wall& p) {
        // Two pictures in three on the near plane, the last one on the far one.
        std::vector<float> out;
        for (int n = 0; n < 13; ++n) { p.z[at] = n % 3 ? kNear : kFar; out = b(p); }
        CHECK(out[at] != p.z[at]);   // held
    };
    // The colour of the pixel, or of one beside it, changes: raw at once.
    for (int moved : {at, at + 1, at - 16}) {
        Bench b; Wall p(16, 16, kFar); learn(b, p);
        p.rgb[4 * moved] += 12;
        CHECK(b(p) == p.z);
    }
    // The bar has gone for good, under an unchanged colour.
    { Bench b; Wall p(16, 16, kFar); learn(b, p);
      for (int n = 0; n < 13; ++n) b(p);
      for (int n = 0; n < 5; ++n) CHECK(b(p) == p.z); }
    // Another plane than the two known ones is an event.
    { Bench b; Wall p(16, 16, kFar); learn(b, p);
      p.z[at] = .0090f; CHECK(b(p) == p.z);
      p.z[at] = .0027f; CHECK(b(p) == p.z); }
    // A pause, another shape of depth, an excluded tile: nothing is kept.
    { Bench b; Wall p(16, 16, kFar); learn(b, p); CHECK(b(p, true, 0, 300) == p.z); }
    { Bench b; Wall p(16, 16, kFar); learn(b, p); CHECK(b(p, false) == p.z); }
    { Bench b; Wall p(16, 16, kFar); learn(b, p); CHECK(b(p, true, 0xFFF) == p.z); CHECK(b(p) == p.z); }
}

TEST(steady_an_original_shown_again_teaches_nothing) {
    Bench b;
    Wall p(16, 16, kFar);
    const int at = 5 * 16 + 5;
    std::vector<float> first;
    for (int n = 0; n < 8; ++n) {
        p.z[at] = n % 2 ? kFar : kNear;
        first = b(p);
        for (int k = 0; k < 3; ++k) { --b.id; CHECK(b(p, true, 0, 0) == first); }
    }
}

// The whole way to the eyes: a still scene, its camera trembling inside the pixel.
TEST(steady_eyes_of_a_still_scene_stand_still) {
    static Scene scene(gpu().device.Get(), shaders());
    auto* ctx = gpu().ctx.Get();
    const float relief = .02f, screen = 4.0f, b = Scene::baseline_for(relief, screen);
    for (const auto [w, h] : {std::pair{640u, 360u}, {1280u, 720u}}) {
        double flicker[2]{}, error[2]{};
        for (int on : {0, 1}) {
            ReliefRenderer renderer(gpu().device.Get(), shaders());
            ReliefSettings s;
            s.relief = relief;
            s.convergence_q = Scene::nearness_of(screen);
            s.soft = s.hard = .06f;
            s.steady = on;
            SceneView v;
            v.screen_depth = screen;
            v.reversed = true;
            v.spread = 2.2f;
            Image truth[2], last[2];
            for (int eye : {0, 1}) {
                v.eye_offset = eye ? b / 2 : -b / 2;
                scene.render(ctx, w, h, v);
                truth[eye] = grab(scene.color().tex.Get());
            }
            v.eye_offset = 0;
            size_t changed = 0, seen = 0;
            double squares = 0;
            for (int n = 0; n < 40; ++n) {
                const int phase = 5 * n % 8;      // one original in five is shown
                v.jitter_x = halton(phase + 1, 2);
                v.jitter_y = halton(phase + 1, 3);
                scene.render(ctx, w, h, v);
                renderer.render(ctx, scene.color().srv.Get(), scene.depth().srv.Get(), {true}, s,
                                42, nullptr, {uint64_t(n + 1), 1000 + 42. * n, 0, true});
                if (n < 23) continue;
                for (int eye : {0, 1}) {
                    const Image now = grab(renderer.eye(eye).tex.Get());
                    for (size_t i = 0; n > 23 && i < now.px.size(); i += 4) {
                        int most = 0;
                        for (int c = 0; c < 3; ++c) {
                            most = (std::max)(most, std::abs(now.px[i + c] - last[eye].px[i + c]));
                            squares += std::pow(now.px[i + c] - truth[eye].px[i + c], 2) / 3;
                        }
                        changed += most > 8;
                        ++seen;
                    }
                    last[eye] = now;
                }
            }
            flicker[on] = 100. * changed / seen;
            error[on] = 10 * std::log10(65025. * seen / squares);
        }
        std::printf("    %ux%u: pixels that change between two pictures %.3f %% -> %.3f %%, "
                    "against the true eyes %.2f dB -> %.2f dB\n",
                    w, h, flicker[0], flicker[1], error[0], error[1]);
        CHECK(flicker[0] > .05);                 // the fault is there
        CHECK(flicker[1] < .2 * flicker[0]);
        CHECK(error[1] > error[0] - .2);
    }
}

// A wire mesh finer than a pixel, as Hellraiser's: its two true eyes are known, the
// wall and the wires each moving as a whole.
TEST(steady_thin_wires_keep_their_plane) {
    constexpr int w = 640, h = 360;
    constexpr float q0 = .0028f;
    auto* ctx = gpu().ctx.Get();
    const auto d_of = [](float q) { return .015f * w * (q / q0 - 1); };
    for (const float width : {.4f, .7f, 1.2f, 2.5f}) {
        const auto wire = [&](float x, float y) {
            return std::fabs(std::remainder(x + .07f * y, 24.f)) < width / 2 ||
                   std::fabs(std::remainder(y - .05f * x, 31.f)) < width / 2;
        };
        const auto wall = [](float x, float y) { return 120 + 50 * std::sin(x * .31f) * std::cos(y * .23f); };
        const auto shot = [&](float sign) {
            Image out{w, h, std::vector<uint8_t>(w * h * 4, 255)};
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                float sum = 0;
                // Two pixels wide: what the game's smoothing leaves of an edge.
                for (int k = 0; k < 64; ++k) {
                    const float sx = x + .5f + ((k % 8 + .5f) / 8 - .5f) * 2, sy = y + .5f + ((k / 8 + .5f) / 8 - .5f) * 2;
                    sum += wire(sx - sign * d_of(kNear) / 2, sy) ? 25.f : wall(sx - sign * d_of(kFar) / 2, sy);
                }
                for (int c = 0; c < 3; ++c) out.px[4 * (y * w + x) + c] = uint8_t(std::lround(sum / 64));
            }
            return out;
        };
        const Image truth[2] = {shot(1), shot(-1)};
        Wall p(w, h, kFar);
        p.rgb = shot(0).px;
        double flicker[2]{}, error[2]{};
        for (int on : {0, 1}) {
            ReliefRenderer renderer(gpu().device.Get(), shaders());
            ReliefSettings s;
            s.convergence_q = q0;
            s.soft = s.hard = .06f;
            s.steady = on;
            Image last[2];
            size_t changed = 0, seen = 0;
            double squares = 0;
            for (int n = 0; n < 40; ++n) {
                const int phase = 5 * n % 8;
                for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
                    p.z[y * w + x] = wire(x + .5f + halton(phase + 1, 2), y + .5f + halton(phase + 1, 3)) ? kNear : kFar;
                const auto [z, c] = p.textures();
                renderer.render(ctx, c.srv.Get(), z.srv.Get(), {true}, s, 42, nullptr,
                                {uint64_t(n + 1), 1000 + 42. * n, 0, true});
                if (n < 23) continue;
                for (int eye : {0, 1}) {
                    const Image now = grab(renderer.eye(eye).tex.Get());
                    for (int y = 0; n > 23 && y < h; ++y) for (int x = 48; x < w - 48; ++x) {
                        const size_t i = 4 * (y * w + x);
                        changed += std::abs(now.px[i] - last[eye].px[i]) > 8;
                        squares += std::pow(now.px[i] - truth[eye].px[i], 2);
                        ++seen;
                    }
                    last[eye] = now;
                }
            }
            flicker[on] = 100. * changed / seen;
            error[on] = 10 * std::log10(65025. * seen / squares);
        }
        std::printf("    wires of %.1f pixel: pixels that change %.2f %% -> %.2f %%, against the true "
                    "eyes %.2f dB -> %.2f dB\n", width, flicker[0], flicker[1], error[0], error[1]);
        CHECK(flicker[1] < .1 * flicker[0]);
        CHECK(error[1] > error[0]);
    }
}

// Nothing can be held in a picture that moves. The colour of that very picture still
// draws the silhouette: the depth goes to that line, whatever the tremble.
TEST(steady_contours_follow_the_drawing_while_everything_moves) {
    constexpr int w = 480, h = 120;
    const auto bar = [](float x, float y) { return std::fabs(std::remainder(x + .13f * y, 61.f)) < 11; };
    for (const bool reversed : {true, false}) for (const bool painted : {true, false}) {
        Bench b;
        Wall p(w, h, kFar);
        std::vector<float> was_raw, was_out;
        size_t raw = 0, out = 0, wrong = 0, seen = 0, invented = 0;
        for (int n = 0; n < 24; ++n) {
            const int move = 3 * n, phase = 5 * n % 8;
            for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
                const float q = bar(x + move + halton(phase + 1, 2), y + halton(phase + 1, 3)) ? kNear : kFar;
                p.z[y * w + x] = reversed ? q : 1 - q;
                float cover = 0;
                // Two pixels wide, as the game's smoothing leaves an edge.
                for (int k = 0; k < 256; ++k) cover += bar(x + move + (k % 16 - 7.5f) / 8, y + (k / 16 - 7.5f) / 8) ? 1 / 16.f : 0;
                for (int c = 0; c < 3; ++c)
                    p.rgb[4 * (y * w + x) + c] = painted ? uint8_t(std::lround(120 - 90 * cover / 16)) : uint8_t(90 + 20 * (n % 2));
            }
            const auto now = b(p, reversed);
            for (int y = 4; n > 4 && y < h - 4; ++y) for (int x = 8; x < w - 8; ++x) {
                const size_t i = y * w + x;
                const auto front = [&](float z) { return (reversed ? z : 1 - z) > (kNear + kFar) / 2; };
                raw += front(p.z[i]) != front(was_raw[i + 3]);
                out += front(now[i]) != front(was_out[i + 3]);
                wrong += front(now[i]) != bar(float(x + move), float(y));
                const float q = reversed ? now[i] : 1 - now[i];
                invented += std::min(std::fabs(q - kNear), std::fabs(q - kFar)) > 1e-6f;
                ++seen;
            }
            if (!painted) CHECK(now == p.z);     // no line to follow: the depth as it is
            was_raw = p.z;
            was_out = now;
        }
        std::printf("    %s, %s: points that change side %.3f %% -> %.3f %%, off the true line %.3f %%\n",
                    reversed ? "reversed" : "forward", painted ? "painted" : "plain",
                    100. * raw / seen, 100. * out / seen, 100. * wrong / seen);
        CHECK(raw * 100 > seen);                 // the fault is there
        CHECK(!invented);                        // one of the two planes, never between
        if (painted) CHECK(out * 5 < raw && wrong * 5 < raw);
    }
}

// The real grids of Hellraiser, one original after the other.
TEST(steady_replay_of_real_grids) {
    const char* path = std::getenv("SJ3D_STEADY_REPLAY");
    if (!path) { std::puts("    NOT DONE: set SJ3D_STEADY_REPLAY to a motion recording"); return; }
    std::ifstream in(path, std::ios::binary);
    std::vector<std::unique_ptr<MotionGrid>> grids;
    for (;;) {
        auto g = std::make_unique<MotionGrid>();
        if (!in.read(reinterpret_cast<char*>(g.get()), sizeof *g)) break;
        grids.push_back(std::move(g));
    }
    CHECK(grids.size() > 60);
    for (int step : {1, 4, 5}) {
        Bench b;
        Wall p(kSignalWidth, kSignalHeight, 0);
        std::vector<float> raw, held;
        size_t before = 0, after = 0, count = 0, changed = 0;
        for (size_t n = 0; n < grids.size(); n += step) {
            const auto& g = grids[n]->pixels;
            for (size_t i = 0; i < g.size(); ++i) {
                p.z[i] = g[i].z;
                std::memcpy(&p.rgb[4 * i], &g[i].rgb, 4);
            }
            const auto out = b(p);
            for (size_t i = 0; n >= size_t(16 * step) && i < out.size(); ++i) {
                const auto jump = [&](float x, float y) { return std::fabs(x - y) > .02f * (std::max)(x, y); };
                before += jump(p.z[i], raw[i]);
                after += jump(out[i], held[i]);
                changed += out[i] != p.z[i];
                ++count;
            }
            raw = p.z;
            held = out;
        }
        std::printf("    one original in %d: samples that change plane %.3f %% -> %.3f %%, held %.3f %%\n",
                    step, 100. * before / count, 100. * after / count, 100. * changed / count);
    }
}

// Its share of a 24 Hz picture, at the size Hellraiser is played at.
TEST(steady_costs_little) {
    if (use_warp()) return;
    auto* ctx = gpu().ctx.Get();
    Wall p(2560, 1440, kFar);
    for (int i = 0; i < 2560 * 1440; ++i) {
        if (i % 2560 / 8 % 3 == 0) p.z[i] = kNear;
        p.rgb[i * 4] = uint8_t(i % 2560 / 8 * 9);
    }
    const auto [z, c] = p.textures();
    SteadyDepth steady(gpu().device.Get(), shaders());
    D3D11_QUERY_DESC q = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    ComPtr<ID3D11Query> clock, from, to;
    gpu().device->CreateQuery(&q, &clock);
    q.Query = D3D11_QUERY_TIMESTAMP;
    gpu().device->CreateQuery(&q, &from);
    gpu().device->CreateQuery(&q, &to);
    std::vector<double> times;
    uint64_t id = 0;
    for (int n = 0; n < 60; ++n) {
        ctx->Begin(clock.Get());
        ctx->End(from.Get());
        // In batches: alone, the card would be timed at the pace it idles at.
        for (int k = 0; k < 20; ++k) steady.process(ctx, z.srv.Get(), c.srv.Get(), true, ++id, 1000 + 42. * double(id), 0);
        ctx->End(to.Get());
        ctx->End(clock.Get());
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
        UINT64 a = 0, b = 0;
        while (ctx->GetData(clock.Get(), &d, sizeof d, 0) == S_FALSE) {}
        while (ctx->GetData(from.Get(), &a, sizeof a, 0) == S_FALSE) {}
        while (ctx->GetData(to.Get(), &b, sizeof b, 0) == S_FALSE) {}
        if (n >= 10 && !d.Disjoint) times.push_back(1000. / 20 * double(b - a) / double(d.Frequency));
    }
    CHECK(!times.empty());
    if (times.empty()) return;
    std::sort(times.begin(), times.end());
    std::printf("    2560x1440: median %.3f ms, longest %.3f ms\n", times[times.size() / 2], times.back());
    CHECK(times[times.size() / 2] < 2);
}
