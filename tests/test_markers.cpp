// The small things a game pins on its world each go on what they cover; what never
// moves stays on the sheet. No drawing and no colour is known to the engine: the
// "icon" below is only something small with a caption.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <set>
#include <utility>

#include "check.h"
#include "core/capture.h"
#include "relief/interface.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

using Tracks = std::array<Marker, InterfaceMarkers::kMarkers>;

template<class T>
bool read_buffer(ID3D11Buffer* buffer, T& out) {
    if (!buffer) return false;
    D3D11_BUFFER_DESC d = {};
    buffer->GetDesc(&d);
    if (d.ByteWidth != sizeof out) return false;
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Buffer> copy;
    check(gpu().device->CreateBuffer(&d, nullptr, &copy), "marker staging");
    auto* ctx = gpu().ctx.Get();
    ctx->CopyResource(copy.Get(), buffer);
    D3D11_MAPPED_SUBRESOURCE map = {};
    check(ctx->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "read markers");
    std::memcpy(&out, map.pData, sizeof out);
    ctx->Unmap(copy.Get(), 0);
    return true;
}

struct View {
    InterfaceLayer hud{gpu().device.Get(), shaders()};
    ReliefRenderer relief{gpu().device.Get(), shaders()};
    InterfaceSettings settings;
    ReliefSettings relief_settings;
    FrameData frame;
    int w, h;

    explicit View(int width = 1280, int height = 720) : w(width), h(height) {
        frame.width = frame.depth_width = uint32_t(w);
        frame.height = frame.depth_height = uint32_t(h);
        frame.layout = {true};
        frame.depth.resize(size_t(w) * h, 0.005f);
        frame.layer.resize(size_t(w) * h * 4);
    }

    void clear() { std::fill(frame.layer.begin(), frame.layer.end(), uint8_t(0)); }
    void paint(int x, int y, int alpha = 255, bool yellow = true) {
        auto* p = &frame.layer[(size_t(y) * w + x) * 4];
        p[0] = uint8_t(245 * alpha / 255);
        p[1] = uint8_t((yellow ? 128 : 245) * alpha / 255);
        p[2] = uint8_t((yellow ? 10 : 245) * alpha / 255);
        p[3] = uint8_t(alpha);
    }
    void block(int x0, int y0, int x1, int y1, int alpha = 255, bool yellow = false) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) paint(x, y, alpha, yellow);
    }
    void erase(int x0, int y0, int x1, int y1) { block(x0, y0, x1, y1, 0); }
    // Something small: a ring with a stem, a dot and a line of short strokes under it.
    void icon(int x, int y, bool caption = true) {
        for (int j = -6; j <= 6; ++j)
            for (int i = -6; i <= 6; ++i)
                if (std::abs(std::sqrt(float(i*i + j*j)) - 5) < 0.65f ||
                    (std::abs(i) <= 1 && ((j >= -3 && j <= 0) || j == 3)))
                    paint(x+i, y+j);
        if (caption)
            for (int j = 15; j <= 22; ++j)
                for (int i = -13; i <= 13; ++i)
                    if (i % 3 || j == 15) paint(x+i, y+j);
    }
    void depth(float value) { std::fill(frame.depth.begin(), frame.depth.end(), value); }
    void depth(int x0, int y0, int x1, int y1, float value) {
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) frame.depth[size_t(y) * w + x] = value;
    }

    Tracks show(float elapsed = 42.0f, bool separate = true) {
        auto* ctx = gpu().ctx.Get();
        frame.rgba = settings.curve_x || settings.curve_y ? bent() : frame.layer;   // black background
        const auto in = upload_frame(gpu().device.Get(), frame);
        auto* clean = separate ? hud.under(ctx, in.color.srv.Get(), in.layer.srv.Get(), settings)
                               : in.color.srv.Get();
        relief.render(ctx, clean, in.depth.srv.Get(), frame.layout, relief_settings);
        hud.render(ctx, in.color.srv.Get(), clean, relief, settings, elapsed);
        Tracks t{};
        read_buffer(hud.markers(), t);
        return t;
    }
    // The layer as the game lays it over its picture: see layer_place in interface.hlsl.
    std::vector<uint8_t> bent() const {
        std::vector<uint8_t> out(frame.layer.size());
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const float mx = (x + 0.5f) / w * 2 - 1, my = (y + 0.5f) / h * 2 - 1;
                const float fx = (mx * (1 - settings.curve_x * my * my) * 0.5f + 0.5f) * w - 0.5f;
                const float fy = (my * (1 - settings.curve_y * mx * mx) * 0.5f + 0.5f) * h - 0.5f;
                const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
                const float tx = fx - x0, ty = fy - y0;
                for (int c = 0; c < 4; ++c) {
                    const auto texel = [&](int i, int j) {
                        i = std::clamp(i, 0, w - 1);
                        j = std::clamp(j, 0, h - 1);
                        return float(frame.layer[(size_t(j) * w + i) * 4 + c]);
                    };
                    const float top = texel(x0, y0) * (1 - tx) + texel(x0 + 1, y0) * tx;
                    const float bottom = texel(x0, y0 + 1) * (1 - tx) + texel(x0 + 1, y0 + 1) * tx;
                    out[(size_t(y) * w + x) * 4 + c] = uint8_t(std::lround(top * (1 - ty) + bottom * ty));
                }
            }
        return out;
    }
    // Shown again and again, nothing changed.
    Tracks rest(int pictures) {
        Tracks t{};
        for (int i = 0; i < pictures; ++i) t = show();
        return t;
    }
    // An icon seen to move, then left where it is until it is fully in the scene.
    Tracks acquire(int x, int y) {
        icon(x - 3, y);
        show();
        clear();
        icon(x, y);
        return rest(5);
    }
    MarkerCounts counts() {
        std::array<uint32_t, InterfaceMarkers::kState> n{};
        CHECK(read_buffer(hud.marker_numbers(), n));
        return {n[6], n[5], n[3], n[1]};
    }
    int kind(int x, int y) {
        return read_back(gpu().device.Get(), gpu().ctx.Get(), hud.sight().tex.Get())[size_t(y) * w + x];
    }
};

// The record whose ink is centred near (x, y); an empty one when there is none.
Marker at(const Tracks& tracks, int x, int y) {
    for (const auto& m : tracks)
        if (m.group && std::abs(m.x - x) <= 24 && std::abs(m.y - y) <= 24) return m;
    return {};
}
int found(const Tracks& tracks) {
    return int(std::count_if(tracks.begin(), tracks.end(), [](const Marker& m) { return m.group != 0; }));
}

// Relative displacement of the centres of light in the two eyes.
float shift(const Image& left, const Image& right, int x, int top, int bottom, int reach = 36) {
    const auto centre = [&](const Image& image) {
        double sum = 0, mass = 0;
        for (int y = top; y < bottom; ++y)
            for (int i = x-reach; i <= x+reach; ++i) {
                const double light = image.at(i, y)[0];
                sum += light * (i - x);
                mass += light;
            }
        CHECK(mass > 1000);
        return float(sum / (std::max)(1.0, mass));
    };
    return centre(left) - centre(right);
}
float shift(View& v, int x, int top, int bottom) {
    return shift(grab(v.hud.eye(0).tex.Get()), grab(v.hud.eye(1).tex.Get()), x, top, bottom);
}

}  // namespace

TEST(markers_carry_symbol_and_caption_to_what_is_behind) {
    View v;
    v.settings.at_once = true;
    v.icon(400, 300);
    v.icon(881, 301);
    v.depth(840, 250, 930, 350, 0.035f);
    const auto t = v.show();
    const Marker far_one = at(t, 400, 309), near_one = at(t, 881, 310);
    CHECK_MSG(found(t) == 2 && far_one.group && near_one.group, "%d records", found(t));
    CHECK(far_one.moving == 1 && near_one.moving == 1 && far_one.shown == 1 && near_one.shown == 1);
    CHECK_MSG(far_one.disparity < -10 && near_one.disparity > 5, "%g and %g", far_one.disparity,
              near_one.disparity);
    const auto left = grab(v.hud.eye(0).tex.Get()), right = grab(v.hud.eye(1).tex.Get());
    for (int i = 0; i < 2; ++i) {
        const int x = i ? 881 : 400, y = i ? 301 : 300;
        const float wanted = (i ? near_one : far_one).disparity;
        const float symbol = shift(left, right, x, y - 10, y + 10);
        const float label = shift(left, right, x, y + 13, y + 30);
        CHECK_MSG(std::abs(symbol - wanted) < 0.15f, "%g vs %g", symbol, wanted);
        CHECK_MSG(std::abs(symbol - label) < 0.15f, "%g vs %g", symbol, label);
        const int ring = v.kind(x + 5, y), caption = v.kind(x + 1, y + 15);
        CHECK_MSG(ring == caption && ring != 0 && ring != 255, "kinds %d and %d", ring, caption);
    }
}

TEST(markers_leave_a_still_island_on_the_sheet) {
    View v, plain;
    plain.settings.markers = false;
    v.icon(400, 300);
    plain.icon(400, 300);
    for (int i = 0; i < 12; ++i) {
        v.depth(i % 2 ? 0.035f : 0.005f);
        plain.depth(i % 2 ? 0.035f : 0.005f);
        const Marker m = at(v.show(), 400, 309);
        plain.show();
        CHECK_MSG(m.group && m.moving == 0 && m.shown == 0, "picture %d: group %u moving %u shown %g",
                  i, m.group, m.moving, m.shown);
        CHECK(v.kind(405, 300) == 0);
        CHECK(worst(grab(v.hud.eye(0).tex.Get()), grab(plain.hud.eye(0).tex.Get())) == 0);
    }
    CHECK(v.counts().views >= 10 && v.counts().sheet == 1 && v.counts().scene == 0);
}

TEST(markers_begin_when_an_island_moves_and_stay) {
    View v;
    v.icon(400, 300);
    CHECK(at(v.rest(2), 400, 309).moving == 0);
    v.clear();
    v.icon(401, 300);   // one pixel: under the fifth of a hundredth of the height
    CHECK(at(v.show(), 401, 309).moving == 0);
    v.clear();
    v.icon(403, 300);
    const Marker begun = at(v.show(), 403, 309);
    CHECK_MSG(begun.moving == 1 && begun.shown > 0.2f && begun.shown < 0.35f, "moving %u shown %g",
              begun.moving, begun.shown);
    const Marker later = at(v.rest(10), 403, 309);
    CHECK(later.moving == 1 && later.shown == 1);
    CHECK(v.kind(408, 300) != 0 && v.counts().scene == 1 && v.counts().returned == 0);
    CHECK_MSG(std::abs(shift(v, 403, 290, 310) - later.disparity) < 0.2f, "%g vs %g",
              shift(v, 403, 290, 310), later.disparity);
}

TEST(markers_return_after_four_views_and_two_seconds_exactly_still) {
    View v;
    CHECK(v.acquire(403, 300)[0].moving == 1);
    const float own = at(v.show(), 403, 309).disparity;
    CHECK(own < -8);
    // Four changes of view in a sixth of a second: someone runs, the objective dead ahead.
    for (int i = 0; i < 4; ++i) {
        v.depth(i % 2 ? 0.005f : 0.010f);
        const Marker m = at(v.show(), 403, 309);
        CHECK_MSG(m.moving == 1 && m.shown == 1, "change %d: moving %u, shown %g", i, m.moving, m.shown);
    }
    // A second and a half later it has not moved a hair: not long enough yet.
    const Marker waiting = at(v.rest(30), 403, 309);
    CHECK_MSG(waiting.moving == 1 && waiting.shown == 1 && v.counts().returned == 0, "moving %u, shown %g",
              waiting.moving, waiting.shown);
    // Two seconds: it is a part of the interface, and goes back little by little.
    int between = 0, gone = -1;
    float before = 1;
    for (int i = 0; i < 20; ++i) {
        const Marker m = at(v.show(), 403, 309);
        CHECK_MSG(before - m.shown < 0.29f, "picture %d: from %g to %g at once", i, before, m.shown);
        before = m.shown;
        if (m.moving == 0 && gone < 0) gone = i;
        const float seen = shift(v, 403, 290, 310);
        if (seen > -9.5f && seen < -1) ++between;
        if (i == 19) CHECK_MSG(m.shown == 0 && std::abs(seen) < 0.2f, "shown %g, eyes %g", m.shown, seen);
    }
    CHECK_MSG(gone >= 4 && gone <= 12 && between >= 2, "gone at picture %d, %d pictures on the way back", gone,
              between);
    CHECK(v.counts().returned == 1 && v.counts().scene == 0 && v.counts().sheet == 1);
    // It only leaves again by really moving.
    CHECK(at(v.rest(3), 403, 309).moving == 0);
    v.clear();
    v.icon(406, 300);
    CHECK(at(v.show(), 406, 309).moving == 1);
}

// Walked straight at, a far marker creeps: a thirtieth of a pixel in a picture, nothing
// from one picture to the next, a pixel in a second.
TEST(markers_stay_out_when_they_creep) {
    View v;
    v.block(397, 300, 427, 330, 255, true);
    v.show();
    v.clear();
    v.block(400, 300, 430, 330, 255, true);
    CHECK(at(v.rest(5), 415, 315).moving == 1);
    for (int i = 0; i < 70; ++i) {
        v.depth(i % 2 ? 0.005f : 0.010f);
        v.erase(400 + i / 30, 300 + i % 30, 401 + i / 30, 301 + i % 30);
        v.block(430 + i / 30, 300 + i % 30, 431 + i / 30, 301 + i % 30, 255, true);
        const Marker m = at(v.show(), 415, 315);
        CHECK_MSG(m.moving == 1 && m.shown == 1, "picture %d: moving %u, shown %g, still %g", i, m.moving,
                  m.shown, m.still);
        if (m.moving != 1) break;
    }
    CHECK(v.counts().views >= 60 && v.counts().returned == 0);
}

// A marker slides past something small of the interface and lands nearer to it than to
// where it was itself: each keeps what it was.
TEST(markers_are_not_mixed_up_with_a_fixed_piece_they_pass) {
    View v;
    v.block(500, 296, 508, 304);
    v.icon(377, 300);
    v.show();
    v.erase(350, 280, 400, 330);
    v.icon(380, 300);
    auto t = v.rest(5);
    CHECK(at(t, 380, 309).moving == 1 && at(t, 380, 309).shown == 1 && at(t, 504, 300).moving == 0);
    v.erase(350, 280, 400, 330);
    v.icon(450, 300);
    t = v.show();
    const Marker bubble = at(t, 450, 309), fixed = at(t, 504, 300);
    CHECK_MSG(found(t) == 2 && bubble.moving == 1 && bubble.shown == 1, "%d records, moving %u, shown %g",
              found(t), bubble.moving, bubble.shown);
    CHECK_MSG(fixed.group && fixed.moving == 0 && fixed.shown == 0 && v.kind(504, 300) == 0,
              "the fixed piece: moving %u, shown %g, kind %d", fixed.moving, fixed.shown, v.kind(504, 300));
    CHECK(v.counts().scene == 1 && v.counts().sheet == 1);
}

// A quick turn: two markers side by side cross more than half of what parts them in one
// picture. A symbol with its caption is not a bare symbol: each keeps its own distance.
TEST(markers_keep_their_own_distance_in_a_quick_turn) {
    View v;
    const auto draw = [&](int x) {
        v.clear();
        v.icon(x, 300);                 // over the far distance
        v.icon(x + 60, 300, false);     // over something near
        v.depth(0.005f);
        v.depth(x + 30, 250, x + 90, 350, 0.035f);
    };
    draw(397);
    v.show();
    draw(400);
    auto t = v.rest(6);
    const Marker far_one = at(t, 400, 309), near_one = at(t, 460, 300);
    CHECK_MSG(found(t) == 2 && far_one.shown == 1 && near_one.shown == 1 && far_one.disparity < -10 &&
              near_one.disparity > 5, "%d records, %g and %g", found(t), far_one.disparity, near_one.disparity);
    for (int i = 1; i <= 5; ++i) {
        draw(400 + 40 * i);
        t = v.show();
        const Marker a = at(t, 400 + 40 * i, 309), b = at(t, 460 + 40 * i, 300);
        CHECK_MSG(a.shown == 1 && b.shown == 1 && std::abs(a.disparity - far_one.disparity) < 1.5f &&
                  std::abs(b.disparity - near_one.disparity) < 1.5f,
                  "picture %d: shown %g and %g, %g (was %g) and %g (was %g)", i, a.shown, b.shown,
                  a.disparity, far_one.disparity, b.disparity, near_one.disparity);
    }
}

// A shade comes up around a marker in one picture, a pop-up's shadow: the marker goes
// to the sheet in a sixth of a second, as it does for anything else, and comes back so.
TEST(markers_meet_a_shade_little_by_little) {
    View v;
    v.acquire(403, 300);
    const Marker clear = at(v.show(), 403, 309);
    CHECK(clear.edge == 1 && clear.shown == 1 && clear.disparity < -8);
    v.block(300, 200, 500, 400, 60);
    v.icon(403, 300);
    float before = 1;
    int between = 0;
    for (int i = 0; i < 6; ++i) {
        const Marker m = at(v.show(), 403, 309);
        CHECK_MSG(m.moving == 1 && before - m.edge < 0.29f && m.edge <= before, "picture %d: weight from %g to %g",
                  i, before, m.edge);
        before = m.edge;
        const float seen = shift(v, 403, 290, 310);
        if (seen < -1 && seen > clear.disparity + 1) ++between;
    }
    CHECK_MSG(before == 0 && between >= 2 && v.kind(403, 295) == 0, "weight %g, %d pictures on the way", before,
              between);
    v.clear();
    v.icon(403, 300);
    for (int i = 0; i < 6; ++i) {
        const Marker m = at(v.show(), 403, 309);
        CHECK_MSG(m.edge - before < 0.29f && m.edge >= before, "picture %d: weight from %g to %g", i, before,
                  m.edge);
        before = m.edge;
    }
    CHECK(before == 1);
    // The border is another matter: there its place says its weight, in that very picture.
    for (const int x : {293, 183, 93}) {
        v.clear();
        v.icon(x, 300);
        before = at(v.show(), x, 309).edge;
    }
    CHECK_MSG(before > 0 && before < 0.5f, "weight %g at the border", before);
}

TEST(markers_keep_one_dead_ahead_whose_caption_changes) {
    View v;
    v.acquire(403, 300);
    for (int i = 0; i < 20; ++i) {
        v.depth(i % 2 ? 0.005f : 0.010f);
        // The distance counts down: a digit changes, the icon hardly moves.
        if (i % 2) v.erase(417, 316, 420, 319); else v.block(417, 316, 420, 319, 255, true);
        const Marker m = at(v.show(), 403, 309);
        CHECK_MSG(m.moving == 1 && m.shown == 1, "picture %d: moving %u shown %g", i, m.moving, m.shown);
    }
    CHECK(v.counts().views >= 19 && v.counts().returned == 0);
}

TEST(markers_do_not_take_the_plane_or_a_passer_by_for_a_turn) {
    View v;
    v.acquire(403, 300);
    const auto views = v.counts().views;
    // The screen's plane follows the gaze: every disparity changes, no distance does.
    for (int i = 0; i < 10; ++i) {
        v.relief_settings.convergence_q = i % 2 ? 0.025f : 0.02f;
        CHECK(at(v.show(), 403, 309).moving == 1);
    }
    CHECK_MSG(v.counts().views == views, "%u changes of view", v.counts().views - views);
    // Something crosses a quarter of the picture and is gone.
    v.depth(640, 360, 1280, 720, 0.035f);
    v.show();
    v.depth(0.005f);
    v.show();
    CHECK_MSG(v.counts().views == views + 2, "%u changes of view", v.counts().views - views);
    const Marker m = at(v.rest(4), 403, 309);
    CHECK(m.moving == 1 && m.shown == 1 && v.counts().returned == 0);
}

TEST(markers_count_a_very_slow_turn) {
    View v;
    v.acquire(403, 300);
    const auto views = v.counts().views;
    float z = 0.005f;
    for (int i = 0; i < 60; ++i) {
        v.depth(z *= 1.01f);    // from one picture to the next, nothing to see
        v.show();
    }
    CHECK_MSG(v.counts().views >= views + 4, "%u changes of view", v.counts().views - views);
    CHECK(at(v.show(), 403, 309).moving == 0 && v.counts().returned == 1);
}

TEST(markers_follow_one_beside_a_large_box) {
    View v;
    v.block(200, 120, 440, 240);    // a third of the height wide: the fixed interface
    v.icon(180, 150);               // its caption ends 8 pixels from the box
    v.show();
    v.erase(160, 140, 200, 176);
    v.icon(178, 150);
    const auto t = v.rest(5);
    const Marker m = at(t, 178, 159);
    CHECK_MSG(found(t) == 1 && m.moving == 1 && m.shown == 1 && m.box[2] == 192,
              "%d records, moving %u, right edge %g", found(t), m.moving, m.box[2]);
    CHECK_MSG(v.kind(300, 170) == 0 && v.kind(201, 150) == 0 && v.kind(183, 150) != 0, "kinds %d, %d, %d",
              v.kind(300, 170), v.kind(201, 150), v.kind(183, 150));
}

TEST(markers_are_not_tied_to_a_box_by_a_soft_shadow) {
    View v;
    const auto draw = [&](int x) {
        v.clear();
        v.block(140, 80, 470, 280, 90);     // the box's shadow reaches under the icon
        v.block(200, 120, 440, 240);
        v.icon(x, 150);
    };
    draw(180);
    v.show();
    draw(178);
    const auto t = v.rest(5);
    const Marker m = at(t, 178, 159);
    // Its own island still, and seen to move. But it stands on the shadow: see the next test.
    CHECK_MSG(found(t) == 1 && m.moving == 1 && m.box[2] == 192, "%d records, moving %u, right edge %g",
              found(t), m.moving, m.box[2]);
    CHECK_MSG(m.edge == 0 && v.kind(300, 170) == 0 && v.kind(183, 150) == 0, "weight %g, kinds %d, %d", m.edge,
              v.kind(300, 170), v.kind(183, 150));
}

// A shade of the interface carries on the sheet the world seen through it (CS_Known in
// interface.hlsl): there, the sheet is what is behind a marker. One taken to the depth of the
// scene would stand behind what it hides, and tear a piece of the shade away with it.
TEST(markers_stay_with_a_shade_of_the_interface) {
    View v;
    const auto draw = [&](int dx) {
        v.clear();
        v.block(700, 200, 1100, 520, 60);   // a quarter opaque, far wider than any marker
        v.icon(900 + dx, 300);              // on it
        v.icon(400 + dx, 300);              // clear of it
        v.icon(682 + dx, 400);              // beside it: two cells more and it would touch
        v.icon(660 + dx, 250);              // seven cells from it
    };
    draw(-3);
    v.show();
    draw(0);
    const auto t = v.rest(5);
    const Marker on = at(t, 900, 309), clear = at(t, 400, 309), beside = at(t, 682, 409),
                 aside = at(t, 660, 259);
    CHECK_MSG(found(t) == 4 && on.moving == 1 && clear.moving == 1 && beside.moving == 1,
              "%d records, moving %u %u %u", found(t), on.moving, clear.moving, beside.moving);
    CHECK_MSG(on.edge == 0 && clear.edge == 1 && aside.edge == 1, "weights %g, %g, %g", on.edge, clear.edge,
              aside.edge);
    CHECK_MSG(v.kind(900, 295) == 0 && v.kind(400, 295) != 0 && v.kind(660, 245) != 0, "kinds %d, %d, %d",
              v.kind(900, 295), v.kind(400, 295), v.kind(660, 245));
    // On the sheet before anything of the shade is within its reach: nothing is ever torn.
    CHECK_MSG(beside.edge == 0 && v.kind(682, 395) == 0, "beside it: weight %g, kind %d", beside.edge,
              v.kind(682, 395));
    // The shade itself, whole.
    int torn = 0;
    const auto kinds = read_back(gpu().device.Get(), gpu().ctx.Get(), v.hud.sight().tex.Get());
    for (int y = 200; y < 520; ++y)
        for (int x = 700; x < 1100; ++x) torn += kinds[size_t(y) * v.w + x] != 0;
    CHECK_MSG(torn == 0, "%d pixels of the shade taken away", torn);
    // Two are carried, two lie on the sheet with the shade: the account says so.
    CHECK_MSG(v.counts().scene == 2 && v.counts().sheet == 2, "%u in the scene, %u on the sheet",
              v.counts().scene, v.counts().sheet);
}

TEST(markers_ignore_a_passing_post_but_not_a_wall) {
    View v;
    v.settings.at_once = true;
    v.icon(400, 300);
    const Marker distant = at(v.show(), 400, 309);
    CHECK(distant.disparity < -10);
    v.clear();
    v.icon(430, 300);
    v.depth(428, 240, 432, 360, 0.08f);
    const Marker moved = at(v.show(), 430, 309);
    CHECK_MSG(std::abs(moved.x - 430) <= 2 && std::abs(moved.disparity - distant.disparity) < 1,
              "x %g, %g vs %g", moved.x, moved.disparity, distant.disparity);
    v.depth(0.035f);
    const Marker wall = at(v.show(), 430, 309);
    CHECK_MSG(wall.disparity > distant.disparity && wall.disparity < 0, "%g", wall.disparity);
    CHECK(at(v.show(400), 430, 309).disparity > 5);
    v.clear();
    CHECK(found(v.show()) == 0);
    v.icon(430, 300);
    v.depth(0.005f);
    CHECK(at(v.show(), 430, 309).disparity < -10);
}

TEST(markers_fade_to_the_edge_and_stop_for_a_menu) {
    View v;
    v.settings.at_once = true;
    for (const int x : {82, 325, 640, 990}) v.icon(x, 280);
    const auto t = v.show();
    CHECK(found(t) == 4);
    const Marker edge = at(t, 82, 289);
    CHECK_MSG(edge.edge > 0 && edge.edge < 0.5f, "%g", edge.edge);
    for (const int x : {325, 640, 990}) CHECK(at(t, x, 289).edge == 1);
    // Half way to the sheet, as its place says.
    const float seen = shift(v, 82, 270, 290);
    CHECK_MSG(std::abs(seen - edge.disparity * edge.edge) < 0.3f, "%g vs %g", seen,
              edge.disparity * edge.edge);
    for (size_t i = 3; i < v.frame.layer.size(); i += 4) v.frame.layer[i] = 255;
    CHECK(found(v.show()) == 0);
    CHECK(worst(grab(v.hud.eye(0).tex.Get()), grab(v.hud.eye(1).tex.Get())) == 0);
}

TEST(markers_beyond_twenty_four_stay_on_the_sheet) {
    View v;
    v.settings.at_once = true;
    for (int j = 0; j < 6; ++j)
        for (int i = 0; i < 10; ++i) {
            const int x = 200 + 40 * i, y = 200 + 40 * j, side = j == 0 && i < 4 ? 8 : 6;
            v.block(x, y, x + side, y + side, 255, true);
        }
    const auto first = v.show();
    CHECK_MSG(found(first) == 24, "%d records", found(first));
    for (int i = 0; i < 4; ++i)     // the most inked first
        CHECK_MSG(at(first, 203 + 40 * i, 203).group, "the large one at %d is not followed", 200 + 40 * i);
    std::set<std::pair<int, int>> where;
    for (const auto& m : first) where.insert({int(m.x), int(m.y)});
    const auto second = v.show();
    for (const auto& m : second) CHECK(where.count({int(m.x), int(m.y)}) == 1);
    int in_scene = 0;
    for (int j = 0; j < 6; ++j)
        for (int i = 0; i < 10; ++i) in_scene += v.kind(202 + 40 * i, 202 + 40 * j) != 0;
    CHECK_MSG(in_scene == 24, "%d islands carry a kind of their own", in_scene);
}

TEST(markers_leave_the_sight_and_the_sheet_where_they_were) {
    const auto draw = [](View& v) {
        v.block(632, 359, 648, 361, 255, false);    // a white cross around the sight's point
        v.block(639, 352, 641, 368, 255, false);
        v.block(200, 500, 420, 640, 255, false);    // and a panel
        v.icon(600, 330);
        v.depth(0.035f);
    };
    View v, plain;
    plain.settings.markers = false;
    draw(v);
    draw(plain);
    v.rest(3);
    plain.rest(3);
    std::array<float, 2> with{}, without{};
    CHECK(read_buffer(v.hud.chosen(), with) && read_buffer(plain.hud.chosen(), without));
    CHECK_MSG(with == without, "sheet %g vs %g, sight %g vs %g", with[0], without[0], with[1], without[1]);
    CHECK(v.kind(633, 359) == 255 && v.kind(300, 600) == 0 && v.kind(605, 330) == 0);
    CHECK(worst(grab(v.hud.eye(1).tex.Get()), grab(plain.hud.eye(1).tex.Get())) == 0);
    // In the scene, the icon leaves the cross and the panel alone.
    v.settings.at_once = true;
    const auto t = v.show();
    CHECK(found(t) == 1 && at(t, 600, 339).moving == 1);
    CHECK(v.kind(633, 359) == 255 && v.kind(640, 353) == 255 && v.kind(300, 600) == 0 &&
          v.kind(605, 330) != 0 && v.kind(605, 330) != 255);
}

TEST(markers_work_on_a_picture_that_is_not_sixteen_by_nine) {
    View v(1366, 768);      // cells of five pixels, the last ones cut by the border
    v.settings.at_once = true;
    v.icon(500, 300);
    v.icon(1280, 690);
    v.icon(300, 720);       // in the band along the bottom: part of the fixed interface
    v.icon(800, 705);       // only its caption is: the symbol must not go far without it
    const auto t = v.show();
    const Marker middle = at(t, 500, 309), corner = at(t, 1280, 699), cut = at(t, 800, 705);
    CHECK_MSG(found(t) == 3 && middle.group && corner.group && cut.group, "%d records", found(t));
    CHECK_MSG(middle.edge == 1 && corner.edge > 0 && corner.edge < 0.2f && cut.edge < 0.2f,
              "%g, %g and %g", middle.edge, corner.edge, cut.edge);
    CHECK(v.kind(305, 720) == 0 && v.kind(801, 720) == 0 && v.kind(505, 300) != 0);
    CHECK_MSG(std::abs(shift(v, 500, 290, 310) - middle.disparity) < 0.2f, "%g vs %g",
              shift(v, 500, 290, 310), middle.disparity);
}

TEST(markers_take_all_their_ink_with_them) {
    View v;
    v.settings.at_once = true;
    v.settings.curve_x = 0.0093f;   // Cyberpunk bends its interface
    v.settings.curve_y = 0.0825f;
    v.icon(1000, 590);
    // A glow three pixels around every stroke.
    const auto ink = v.frame.layer;
    for (int y = 570; y < 630; ++y)
        for (int x = 970; x < 1030; ++x) {
            if (ink[(size_t(y) * v.w + x) * 4 + 3]) continue;
            bool beside = false;
            for (int j = -3; j <= 3 && !beside; ++j)
                for (int i = -3; i <= 3 && !beside; ++i)
                    beside = ink[(size_t(y + j) * v.w + x + i) * 4 + 3] != 0;
            if (beside) v.paint(x, y, 60);
        }
    v.depth(0.035f);
    const auto t = v.show();
    CHECK(found(t) == 1);
    const Marker m = t[0];
    // Where the game shows it, not where it sits in the layer (its ink is centred on 1000, 603.6
    // there): 1.6 and 6.6 pixels further out.
    CHECK_MSG(std::abs(m.x - 1001.6f) < 2 && std::abs(m.y - 610.2f) < 2.5f, "centre %g, %g", m.x, m.y);
    CHECK(m.disparity > 5);
    const auto layer = grab(v.hud.layer().tex.Get());
    const auto kinds = read_back(gpu().device.Get(), gpu().ctx.Get(), v.hud.sight().tex.Get());
    int carried = 0, left = 0;
    for (int y = 560; y < 650; ++y)
        for (int x = 960; x < 1045; ++x)
            if (layer.at(x, y)[3] > 8) ++(kinds[size_t(y) * v.w + x] ? carried : left);
    CHECK_MSG(carried > 400 && left == 0, "%d pixels carried, %d left on the sheet", carried, left);
    const float seen = shift(v, 1001, 580, 640);
    CHECK_MSG(std::abs(seen - m.disparity) < 0.3f, "%g vs %g", seen, m.disparity);
}

TEST(markers_forget_everything_at_a_restart) {
    View v;
    CHECK(at(v.acquire(403, 300), 403, 309).shown == 1);
    v.hud.restart();
    Marker m = at(v.show(), 403, 309);
    CHECK_MSG(m.group && m.moving == 0 && m.shown == 0, "after a restart: moving %u shown %g", m.moving, m.shown);
    v.clear();
    v.icon(406, 300);
    CHECK(at(v.rest(5), 406, 309).shown == 1);
    // A picture whose interface did not come apart: nothing is followed, nothing is kept.
    v.show(42, false);
    CHECK(!v.hud.markers());
    m = at(v.show(), 406, 309);
    CHECK_MSG(m.group && m.moving == 0 && m.shown == 0, "after a gap: moving %u shown %g", m.moving, m.shown);
    v.settings.follow = false;
    v.show();
    CHECK(!v.hud.markers());
}

TEST(markers_tell_their_counts_without_waiting) {
    View v;
    v.acquire(403, 300);
    v.block(700, 200, 708, 208, 255, true);     // a small island that never moves
    v.rest(3);
    MarkerCounts c{};
    bool got = false;
    for (int i = 0; i < 400 && !got; ++i) {
        v.show();
        while (v.hud.read_markers(gpu().ctx.Get(), c)) got = true;
        if (!got) Sleep(2);
    }
    CHECK(got);
    CHECK_MSG(c.scene == 1 && c.sheet == 1 && c.returned == 0, "%u in the scene, %u on the sheet, %u sent back",
              c.scene, c.sheet, c.returned);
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
            Tracks wait{};
            read_buffer(fence, wait);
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

}  // namespace

// No threshold: the numbers go in the report. An interface as busy as a real one, at the
// author's size.
TEST(markers_cost) {
    if (use_warp()) return;
    View v(2560, 1440);
    v.settings.at_once = true;
    v.block(60, 60, 520, 420, 255, false);              // a map
    v.block(1900, 300, 2500, 700, 200, false);          // a quest panel
    for (int line = 0; line < 12; ++line)               // text
        for (int x = 1920; x < 2400; x += 14) v.block(x, 760 + 24 * line, x + 9, 774 + 24 * line);
    const int places[5][2] = {{700, 500}, {1100, 620}, {1500, 420}, {1700, 900}, {900, 1000}};
    for (const auto& p : places) v.icon(p[0], p[1]);
    const auto t = v.show();
    CHECK_MSG(found(t) >= 5, "%d records", found(t));
    auto* ctx = gpu().ctx.Get();
    v.frame.rgba = v.frame.layer;
    const auto in = upload_frame(gpu().device.Get(), v.frame);
    time_hud([&](bool enabled) {
        auto mode = v.settings;
        mode.markers = enabled;
        auto* scene = v.hud.under(ctx, in.color.srv.Get(), in.layer.srv.Get(), mode);
        v.hud.render(ctx, in.color.srv.Get(), scene, v.relief, mode, 42);
    }, v.hud.markers());
}
