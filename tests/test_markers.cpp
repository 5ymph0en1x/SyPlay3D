// The tracked objective and its distance must remain one object in both eyes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <cstring>
#include <filesystem>

#include "check.h"
#include "core/capture.h"
#include "relief/colour.h"
#include "relief/interface.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

struct Marker {
    float x, y, disparity, weight;
};
using Tracks = std::array<Marker, 4>;

Tracks read_tracks(ID3D11Buffer* buffer) {
    Tracks t{};
    if (!buffer) return t;
    D3D11_BUFFER_DESC d = {};
    buffer->GetDesc(&d);
    CHECK(d.ByteWidth == sizeof t);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> copy;
    check(gpu().device->CreateBuffer(&d, nullptr, &copy), "marker staging");
    auto* ctx = gpu().ctx.Get();
    ctx->CopyResource(copy.Get(), buffer);
    D3D11_MAPPED_SUBRESOURCE map = {};
    check(ctx->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "read markers");
    std::memcpy(t.data(), map.pData, sizeof t);
    ctx->Unmap(copy.Get(), 0);
    return t;
}

struct View {
    InterfaceLayer hud{gpu().device.Get(), shaders()};
    ReliefRenderer relief{gpu().device.Get(), shaders()};
    InterfaceSettings settings;
    FrameData frame;

    View() {
        settings.markers = true;
        frame.width = frame.depth_width = 1280;
        frame.height = frame.depth_height = 720;
        frame.layout = {true};
        frame.depth.resize(1280 * 720, 0.005f);
        frame.layer.resize(1280 * 720 * 4);
    }

    void paint(int x, int y, bool yellow = true) {
        auto* p = &frame.layer[(y * frame.width + x) * 4];
        p[0] = 245;
        p[1] = yellow ? 128 : 245;
        p[2] = yellow ? 10 : 245;
        p[3] = 255;
    }
    // At 720p: a ring with a stem, a dot and a line of short strokes under it.
    void icon(int x, int y, bool caption = true, bool yellow = true) {
        for (int j = -6; j <= 6; ++j)
            for (int i = -6; i <= 6; ++i)
                if (std::abs(std::sqrt(float(i*i + j*j)) - 5) < 0.65f ||
                    (std::abs(i) <= 1 && ((j >= -3 && j <= 0) || j == 3)))
                    paint(x+i, y+j, yellow);
        if (caption)
            for (int j = 15; j <= 22; ++j)
                for (int i = -13; i <= 13; ++i)
                    if (i % 3 || j == 15) paint(x+i, y+j, yellow);
    }
    Tracks show(float elapsed = 42.0f, bool separate = true) {
        auto* ctx = gpu().ctx.Get();
        frame.rgba = frame.layer;   // black background
        const auto in = upload_frame(gpu().device.Get(), frame);
        auto* clean = separate ? hud.under(ctx, in.color.srv.Get(), in.layer.srv.Get(), settings)
                               : in.color.srv.Get();
        relief.render(ctx, clean, in.depth.srv.Get(), frame.layout, {});
        hud.render(ctx, in.color.srv.Get(), clean, relief, settings, elapsed);
        return read_tracks(hud.markers());
    }
};

// Relative displacement of the centres of light in the two eyes.
float shift(const Image& left, const Image& right, int x, int top, int bottom) {
    const auto centre = [&](const Image& image) {
        double sum = 0, mass = 0;
        for (int y = top; y < bottom; ++y)
            for (int i = x-36; i <= x+36; ++i) {
                const double light = image.at(i, y)[0];
                sum += light * (i - x);
                mass += light;
            }
        CHECK(mass > 1000);
        return float(sum / (std::max)(1.0, mass));
    };
    return centre(left) - centre(right);
}

}  // namespace

TEST(markers_eyes_move_the_symbol_and_caption_together) {
    View v;
    v.icon(400, 300);
    v.icon(881, 301);
    for (int y = 250; y < 350; ++y)
        for (int x = 840; x < 930; ++x) v.frame.depth[y*1280+x] = 0.035f;
    auto t = v.show();
    if (t[0].x > t[1].x) std::swap(t[0], t[1]);
    CHECK_MSG(t[0].weight > 0 && t[1].weight > 0 && t[2].weight == 0,
              "marker x %.0f, %.0f, %.0f", t[0].x, t[1].x, t[2].x);
    CHECK(t[0].disparity < -10 && t[1].disparity > 5);
    const auto left = grab(v.hud.eye(0).tex.Get()), right = grab(v.hud.eye(1).tex.Get());
    for (int i = 0; i < 2; ++i) {
        int x = i ? 881 : 400;
        const float symbol = shift(left, right, x, 290, 310);
        const float label = shift(left, right, x, 313, 330);
        CHECK_MSG(std::abs(symbol - t[i].disparity) < 0.15f, "%g vs %g", symbol, t[i].disparity);
        CHECK_MSG(std::abs(symbol - label) < 0.15f, "%g vs %g", symbol, label);
    }
}

TEST(markers_leave_arrows_text_and_other_colours_on_the_hud) {
    View v;
    v.icon(40, 350);                   // pinned to the side
    v.icon(620, 686);                  // pinned to the bottom
    v.icon(400, 250, false);           // no distance
    v.icon(880, 300, true, false);     // a white symbol
    for (int y = 180; y < 205; ++y)
        for (int x = 990; x < 1190; ++x)
            if (x % 5) v.paint(x, y);  // gold quest text
    CHECK(v.show()[0].weight == 0);
    const auto before = grab(v.hud.eye(0).tex.Get());
    v.settings.markers = false;
    v.show();
    CHECK(!v.hud.markers());
    CHECK(worst(before, grab(v.hud.eye(0).tex.Get())) == 0);
}

TEST(markers_follow_motion_and_ignore_a_passing_post) {
    View v;
    v.icon(400, 300);
    const Marker distant = v.show()[0];
    CHECK(distant.disparity < -10);
    std::fill(v.frame.layer.begin(), v.frame.layer.end(), uint8_t(0));
    v.icon(430, 300);
    for (int y = 240; y < 360; ++y)
        for (int x = 428; x <= 431; ++x) v.frame.depth[y*1280+x] = 0.08f;
    const Marker moved = v.show()[0];
    CHECK(std::abs(moved.x - 430) <= 2 && std::abs(moved.disparity - distant.disparity) < 1);
    std::fill(v.frame.depth.begin(), v.frame.depth.end(), 0.035f);
    const Marker wall = v.show()[0];
    CHECK(wall.disparity > distant.disparity && wall.disparity < 0);
    CHECK(v.show(400)[0].disparity > 5);
    std::fill(v.frame.layer.begin(), v.frame.layer.end(), uint8_t(0));
    CHECK(v.show()[0].weight == 0);
    v.icon(430, 300);
    std::fill(v.frame.depth.begin(), v.frame.depth.end(), 0.005f);
    CHECK(v.show()[0].disparity < -10);
}

TEST(markers_leave_the_sight_alone_and_release_the_layer) {
    View v;
    v.icon(640, 360);
    // The white sight hides part of the stem, including the centre.
    for (int y = 358; y <= 361; ++y)
        for (int x = 638; x <= 641; ++x) v.paint(x, y, false);
    CHECK(v.show()[0].weight == 1);
    const auto mask = read_back(gpu().device.Get(), gpu().ctx.Get(), v.hud.sight().tex.Get());
    CHECK(mask[360 * 1280 + 645] == 64);
    CHECK(mask[360 * 1280 + 640] == 255);
    CHECK(mask[375 * 1280 + 639] == 64);
    // With no separate layer, never reuse the previous picture's marker.
    v.show(42, false);
    CHECK(!v.hud.markers());
    std::fill(v.frame.depth.begin(), v.frame.depth.end(), 0.035f);
    CHECK(v.show()[0].disparity > 5);
    v.settings.follow = false;
    v.show();
    CHECK(!v.hud.markers());
}

TEST(markers_fade_to_the_edge_and_stop_for_a_menu) {
    View v;
    for (const int x : {82, 325, 640, 990}) v.icon(x, 280);
    auto t = v.show();
    std::sort(t.begin(), t.end(), [](const Marker& a, const Marker& b) { return a.x < b.x; });
    CHECK(t[0].weight > 0 && t[0].weight < 0.5f);
    for (int i = 1; i < 4; ++i) CHECK(t[i].weight == 1);
    for (size_t i = 3; i < v.frame.layer.size(); i += 4) v.frame.layer[i] = 255;
    CHECK(v.show()[0].weight == 0);
}

namespace {

// Time only HUD extraction and composition for both eyes, on the same
// already rendered scene. Alternate order to limit clock drift.
template<class Draw>
void time_hud(Draw draw, ID3D11Buffer* fence) {
    auto* ctx = gpu().ctx.Get();
    ComPtr<ID3D11Query> clock, a, b;
    D3D11_QUERY_DESC q = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    check(gpu().device->CreateQuery(&q, &clock), "clock");
    q.Query = D3D11_QUERY_TIMESTAMP;
    check(gpu().device->CreateQuery(&q, &a), "start");
    check(gpu().device->CreateQuery(&q, &b), "end");
    std::vector<double> times[2];
    constexpr int n = 5;
    for (int pair = 0; pair <= 7; ++pair)
        for (int i = 0; i < 2; ++i) {
            const int enabled = (pair + i) % 2;
            ctx->Begin(clock.Get());
            ctx->End(a.Get());
            for (int j = 0; j < n; ++j) draw(enabled != 0);
            ctx->End(b.Get());
            ctx->End(clock.Get());
            read_tracks(fence);
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT freq = {};
            UINT64 start = 0, end = 0;
            if (pair && ctx->GetData(clock.Get(), &freq, sizeof freq, 0) == S_OK &&
                !freq.Disjoint && freq.Frequency &&
                ctx->GetData(a.Get(), &start, sizeof start, 0) == S_OK &&
                ctx->GetData(b.Get(), &end, sizeof end, 0) == S_OK && end > start)
                times[enabled].push_back(double(end - start) * 1000 / double(freq.Frequency) / n);
        }
    for (auto& series : times) {
        std::sort(series.begin(), series.end());
        if (!series.empty())
            std::printf("    HUD %s: %.3f ms median (%zu batches of %d)\n",
                        &series == times ? "alone" : "with markers", series[series.size()/2],
                        series.size(), n);
    }
}

// Optional local replay. Each line is a 1440p file name and the expected
// uncurved centre, or 0 0 for no marker. No recordings are distributed.
void replay_markers() {
    const std::filesystem::path list(std::getenv("SJ3D_MARKER_REPLAY"));
    std::ifstream input(list);
    if (!input) { CHECK_MSG(false, "Cannot read marker replay manifest"); return; }
    struct Sample { std::string file; int x, y; };
    std::vector<Sample> samples;
    for (std::string line; std::getline(input, line);) {
        if (line.empty() || line[0] == '#') continue;
        Sample s{};
        std::istringstream fields(line);
        if (!(fields >> s.file >> s.x >> s.y) ||
            (s.x == 0 ? s.y != 0 : (s.x < 80 || s.x >= 2480 || s.y < 80 || s.y >= 1360))) {
            CHECK_MSG(false, "Invalid marker replay entry"); return;
        }
        samples.push_back(s);
    }
    CHECK(!samples.empty());
    bool timed = false;
    auto* dev = gpu().device.Get();
    auto* ctx = gpu().ctx.Get();
    InterfaceLayer hud(dev, shaders());
    ReliefRenderer relief(dev, shaders());
    ColourConverter colour(dev, shaders());
    InterfaceSettings h;
    h.markers = true;
    h.curve_x = 0.0093f;
    h.curve_y = 0.0825f;
    ReliefSettings s;
    s.follow = true;
    s.convergence_q = 0.005f;
    const auto dir = list.parent_path();
    for (const auto& sample : samples) {
        FrameData f;
        std::string err;
        const auto path = dir / sample.file;
        if (!load_frame(path, f, err) || f.layer.empty() || f.width != 2560 || f.height != 1440) {
            CHECK_MSG(false, "%s missing frame or layer: %s", sample.file.c_str(), err.c_str());
            continue;
        }
        hud.restart();
        relief.restart();
        const auto in = upload_frame(dev, f);
        auto* whole = colour.to_sdr(ctx, in.color.srv.Get(), f.color_space, {300,400}, 0);
        auto* clean = hud.under(ctx, whole, in.layer.srv.Get(), h);
        relief.render(ctx, clean, in.depth.srv.Get(), f.layout, s);
        hud.render(ctx, whole, clean, relief, h, 0);
        const auto t = read_tracks(hud.markers());
        CHECK_MSG((t[0].weight > 0) == (sample.x != 0) && t[1].weight == 0,
                  "%s: (%.0f, %.0f) (%.0f, %.0f)", sample.file.c_str(), t[0].x, t[0].y, t[1].x, t[1].y);
        if (!sample.x || !t[0].weight) continue;
        const auto& m = t[0];
        const float u = (m.x + 0.5f) * 2 / f.width - 1, v = (m.y + 0.5f) * 2 / f.height - 1;
        const float dx = m.x - u * v * v * h.curve_x * f.width / 2 - sample.x;
        const float dy = m.y - v * u * u * h.curve_y * f.height / 2 - sample.y;
        if (std::abs(dx) >= 4 || std::abs(dy) >= 4) {
            CHECK_MSG(false, "%s: centre off by (%.2f, %.2f)", sample.file.c_str(), dx, dy);
            continue;
        }
        const auto mask = read_back(dev, ctx, hud.sight().tex.Get());
        const auto layer = grab(hud.layer().tex.Get());
        int icon = 0, caption = 0, left = 0;
        for (int j = -20; j <= 56; ++j)
            for (int i = -44; i <= 44; ++i) {
                const int x = int(m.x) + i, y = int(m.y) + j;
                if (mask[y*f.width+x] == 64)
                    ++(j < 23 ? icon : caption);
                else if (layer.at(x,y)[3] > 24) ++left;
            }
        std::printf("    %s: (%.0f, %.0f) %+.2f px, mask %d + %d, outside %d\n",
                    sample.file.c_str(), m.x, m.y, m.disparity, icon, caption, left);
        CHECK(icon >= 100 && caption >= 100 && left == 0);
        CHECK(m.disparity <= h.limit * f.width && m.disparity >= -0.012f * f.width);
        if (!timed && !use_warp()) {
            timed = true;
            time_hud([&](bool enabled) {
                auto mode = h;
                mode.markers = enabled;
                auto* scene = hud.under(ctx, whole, in.layer.srv.Get(), mode);
                hud.render(ctx, whole, scene, relief, mode, 42);
            }, hud.markers());
        }
    }
}

const auto replay_enabled = [] {
    if (std::getenv("SJ3D_MARKER_REPLAY"))
        Register("markers_replay", replay_markers);
    return true;
}();

}  // namespace
