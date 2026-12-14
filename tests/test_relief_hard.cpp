// The relief where it can go wrong: contours, openings, the picture's sides, and
// a depth smaller than the picture.
#include <algorithm>
#include <cmath>
#include <functional>

#include "check.h"
#include "core/layout.h"
#include "relief/packer.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

struct Rgb {
    int r, g, b;
};

// A picture that is the same on every row, given column by column. The depth has
// its own width, sampled at its own pixels' centres.
struct Strip {
    static constexpr int kW = 640, kH = 8;
    Texture color, depth;

    Strip(const std::function<Rgb(int)>& paint, const std::function<float(float)>& q,
          int depth_w = kW) {
        std::vector<uint8_t> px(size_t(kW) * kH * 4, 255);
        const int depth_h = kH * depth_w / kW > 0 ? kH * depth_w / kW : 1;
        std::vector<float> z(size_t(depth_w) * depth_h);
        for (int i = 0; i < kW * kH; ++i) {
            const Rgb c = paint(i % kW);
            px[4 * i] = uint8_t(c.r);
            px[4 * i + 1] = uint8_t(c.g);
            px[4 * i + 2] = uint8_t(c.b);
        }
        for (int i = 0; i < depth_w * depth_h; ++i)
            z[i] = q((float(i % depth_w) + 0.5f) * kW / float(depth_w) - 0.5f);
        color = make_texture(gpu().device.Get(), kW, kH, DXGI_FORMAT_R8G8B8A8_UNORM,
                             D3D11_BIND_SHADER_RESOURCE, px.data(), kW * 4);
        depth = make_texture(gpu().device.Get(), depth_w, depth_h, DXGI_FORMAT_R32_FLOAT,
                             D3D11_BIND_SHADER_RESOURCE, z.data(), depth_w * 4);
    }
    Rendered eyes(const ReliefSettings& s) const {
        return run(color.srv.Get(), depth.srv.Get(), true, s);
    }
};

// Nearness of a disparity in pixels, with the settings below: a depth buffer is
// easier to write down that way.
constexpr float kReliefPx = 20.0f, kQ0 = 0.1f;
float q_for(float d) { return kQ0 * (d / kReliefPx + 1.0f); }

ReliefSettings plain() {
    ReliefSettings s;
    s.relief = kReliefPx / Strip::kW;
    s.convergence_q = kQ0;
    s.soft = s.hard = 0.06f;
    return s;
}

bool is(const uint8_t* p, const Rgb& c, int within = 2) {
    return std::abs(p[0] - c.r) <= within && std::abs(p[1] - c.g) <= within &&
           std::abs(p[2] - c.b) <= within;
}

constexpr Rgb kRedWall{200, 40, 30}, kBlueWall{30, 60, 210}, kPost{240, 235, 90};

}  // namespace

TEST(relief_a_post_far_in_front_is_found) {
    // Much more in front (34 px) than the sky is behind (2 px): the search must
    // reach as far as the largest of the two.
    const auto post = [](float x) { return x >= 300 && x < 340; };
    const Strip strip([&](int x) { return post(float(x)) ? kPost : kRedWall; },
                      [&](float x) { return 0.01f * ((post(x) ? 34.0f : 0.0f) / 2.0f + 1.0f); });
    ReliefSettings s = plain();
    s.relief = 2.0f / Strip::kW;
    s.convergence_q = 0.01f;
    const Rendered r = strip.eyes(s);
    for (const int x : {305, 320, 335}) {
        CHECK_MSG(is(r.left.at(x + 17, 3), kPost), "left, %d", x);
        CHECK_MSG(is(r.right.at(x - 17, 3), kPost), "right, %d", x);
    }
    CHECK(is(r.left.at(310, 3), kRedWall) && is(r.right.at(330, 3), kRedWall));
}

TEST(relief_weapon_drawn_in_its_own_range) {
    // The same post at 24 px, once where it belongs, once squeezed into the near end
    // of the depths as games do with a weapon: the same eyes, either way round.
    const auto post = [](float x) { return x >= 300 && x < 340; };
    const auto paint = [&](int x) { return post(float(x)) ? kPost : kRedWall; };
    const auto q = [&](float x) { return q_for(post(x) ? 24.0f : 0.0f); };
    const Strip plain_depth(paint, q);
    const Strip near_at_one(paint, [&](float x) { return post(x) ? 0.88f + 0.12f * q(x) : q(x); });
    const Strip near_at_zero(paint,
                             [&](float x) { return post(x) ? 0.1f * (1 - q(x)) : 1 - q(x); });
    const Rendered expected = plain_depth.eyes(plain());
    const auto with = [&](const Strip& s, const DepthLayout& layout) {
        return run(s.color.srv.Get(), s.depth.srv.Get(), layout, plain());
    };
    for (const Rendered& r : {with(near_at_one, {true, 0.88f, 1.0f}),
                              with(near_at_zero, {false, 0.0f, 0.1f})}) {
        for (const int x : {100, 310, 330}) {
            const float gap = std::fabs(r.disparity[size_t(3) * Strip::kW + x] -
                                        expected.disparity[size_t(3) * Strip::kW + x]);
            CHECK_MSG(gap < 0.01f, "%g px at %d", gap, x);
        }
        CHECK(worst(r.left, expected.left) <= 1 && worst(r.right, expected.right) <= 1);
    }
}

TEST(relief_a_slit_in_a_near_surface_is_not_spread) {
    // Prey's pistol: here and there the depth looks between two of its parts, over
    // a pixel or two where the colour is still the pistol's.
    for (const int wide : {1, 2}) {
        const auto post = [](float x) { return x >= 300 && x < 340; };
        const Strip strip([&](int x) { return post(float(x)) ? kPost : kRedWall; },
                          [&](float x) {
                              const bool slit = x >= 304 && x < 304 + wide;
                              return q_for(post(x) && !slit ? 24.0f : 0.0f);
                          });
        const Rendered r = strip.eyes(plain());
        int strange = 0;
        for (int x = 300; x < 310; ++x) strange += !is(r.left.at(x, 3), kRedWall, 8);
        CHECK_MSG(strange == 0, "%d pixels, slit of %d", strange, wide);
        for (int x = 316; x < 348; ++x) CHECK_MSG(is(r.left.at(x, 3), kPost, 8), "at %d", x);
    }
}

TEST(relief_fine_marks_do_not_stain_the_opening) {
    // A three-pixel stroke with soft sides inside a transparent outline.
    // The outline wrote depth too. The background moves by 8 px and the
    // stroke by 12 px in the opposite direction in each eye.
    const auto paint = [](int x) {
        int r = std::abs(x - 320);
        int c = r <= 1 ? 240 : r == 2 ? 132 : 72;
        return Rgb{72, c, c};
    };
    const auto depth = [](float x) {
        float r = std::abs(x - 320);
        return q_for(r <= 1 || (r >= 7 && r <= 8) ? 24.0f : -16.0f);
    };
    const Rendered r = Strip(paint, depth).eyes(plain());
    for (int sign : {1, -1}) {
        const auto& eye = sign > 0 ? r.left : r.right;
        CHECK(eye.at(320 + sign * 12, 4)[1] > 220);
        int peak = 0;
        for (int x = -8; x <= 8; ++x)
            peak = std::max(peak, int(eye.at(320 - sign * 8 + x, 4)[1]));
        CHECK_MSG(peak < 105, "eye %d, background peak %d", sign, peak);
    }
}

TEST(relief_diagonal_background_continues_behind_a_wide_post) {
    constexpr int w = Strip::kW, h = 128;
    std::vector<uint8_t> px(w * h * 4, 255);
    std::vector<float> z(w * h);
    // A single oblique stripe with a soft transition every two columns.
    const auto stripe = [](int x, int y) {
        return std::clamp(210 - 25 * std::abs(2 * (y - 64) - (x - 320)), 32, 210);
    };
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool post = x >= 280 && x < 360;
            const auto i = y * w + x;
            z[i] = q_for(post ? 24.0f : -16.0f);
            px[4 * i] = px[4 * i + 1] = px[4 * i + 2] =
                post ? 140 : uint8_t(stripe(x, y));
        }
    const auto color = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE, px.data(), w * 4);
    const auto depth = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R32_FLOAT,
                                    D3D11_BIND_SHADER_RESOURCE, z.data(), w * 4);
    const auto r = run(color.srv.Get(), depth.srv.Get(), true, plain());
    for (int sign : {1, -1}) {
        const auto& eye = sign > 0 ? r.left : r.right;
        const int edge = sign > 0 ? 279 : 360;
        const int y = 64 + (edge - 320) / 2;
        // Just inside the opening the line must cross at the expected y.
        const int x = edge + 6 * sign;
        const int at = x - 8 * sign;
        CHECK(eye.at(at, y + 3 * sign)[3] == 0);
        CHECK(eye.at(at, y + 3 * sign)[0] >= 175);
        CHECK(eye.at(at, y - 3 * sign)[0] < 65);
    }
}

TEST(relief_an_opening_shows_the_surface_next_to_it) {
    // A post in front of two walls at two distances, its edge hiding theirs. The
    // left eye sees further behind it on the left: there the red wall goes on. The
    // post is narrow enough for the other wall to be a candidate too.
    const auto paint = [](int x) {
        return x < 300 ? kRedWall : x < 324 ? kPost : kBlueWall;
    };
    const auto depth = [](float x) {
        return q_for(x < 299.5f ? -12.0f : x < 323.5f ? 14.0f : -4.0f);
    };
    const Rendered r = Strip(paint, depth).eyes(plain());
    // Left eye: the red wall ends at 293, the post starts at 307.
    for (int x = 295; x <= 304; ++x) {
        CHECK_MSG(is(r.left.at(x, 3), kRedWall), "left %d: %d %d %d", x,
                  r.left.at(x, 3)[0], r.left.at(x, 3)[1], r.left.at(x, 3)[2]);
        CHECK(r.left.at(x, 3)[3] < 255);
    }
    // Right eye: the post ends at 316, the blue wall starts at 326.
    for (int x = 319; x <= 324; ++x) {
        CHECK_MSG(is(r.right.at(x, 3), kBlueWall), "right %d: %d %d %d", x,
                  r.right.at(x, 3)[0], r.right.at(x, 3)[1], r.right.at(x, 3)[2]);
        CHECK(r.right.at(x, 3)[3] < 255);
    }
}

TEST(relief_one_wall_behind_a_post_is_joined_smoothly) {
    // The same wall on both sides, brighter towards the right: what appears
    // behind the post is close to what the post hid, though nobody saw it.
    const auto shade = [](int x) { return std::clamp(40 + (x - 280) * 2, 40, 200); };
    const auto paint = [&](int x) {
        return x >= 310 && x < 330 ? kPost : Rgb{shade(x), shade(x), shade(x)};
    };
    const auto depth = [](float x) {
        return q_for(x >= 309.5f && x < 329.5f ? 10.0f : -10.0f);
    };
    const Rendered r = Strip(paint, depth).eyes(plain());
    int off = 0;
    for (int x = 306; x <= 312; ++x)   // left eye: opening from 304 to 314
        off = (std::max)(off, std::abs(r.left.at(x, 3)[0] - shade(x + 5)));
    CHECK_MSG(off <= 12, "%d codes from the hidden wall", off);
}

TEST(relief_the_pictures_sides_keep_their_order) {
    // Both signs of disparity, both sides and both eyes. A reflected strip
    // would reverse the gradient, a repeated column would leave a plateau.
    const auto paint = [](int x) {
        const int from_side = (std::min)(x, 639 - x);
        return Rgb{(std::min)(from_side * 12, 255), 80, x < 320 ? 30 : 220};
    };
    for (float d : {-20.f, 20.f, -5.f, 36.f}) {
        const auto r = Strip(paint, [=](float) { return q_for(d); }).eyes(plain());
        CHECK(std::abs(r.disparity[320] - d) < .001f);
        for (const Image* eye : {&r.left, &r.right}) for (int step : {-1,1}) {
            const int start = step < 0 ? 639 : 0;
            CHECK(is(eye->at(start,3),paint(start)));
            CHECK(r.disparity[start]==0);
            for (int k = 0; k < 60; ++k) {
                const int x = start + step*k;
                CHECK(eye->at(x,3)[3]==255);
                if (k < 9) CHECK(eye->at(x,3)[0] < eye->at(x+step,3)[0]);
            }
        }
    }
}

TEST(relief_a_small_step_is_a_step) {
    // Two pixels of disparity: small, and a contour all the same.
    const Strip strip([](int x) { return x < 320 ? kRedWall : kBlueWall; },
                      [](float x) { return q_for(x < 319.5f ? 0.0f : 2.0f); });
    const Rendered r = strip.eyes(plain());
    CHECK((r.info[3 * Strip::kW + 319] & 1) == 1);
    int steps = 0;
    for (int x = 0; x < Strip::kW; ++x) steps += r.info[3 * Strip::kW + x] & 1;
    CHECK_MSG(steps == 1, "%d steps", steps);
}

TEST(relief_a_wall_is_never_cut_whatever_the_depths_size) {
    for (const int depth_w : {640, 320, 214}) {
        for (const float slope : {0.1f, 0.4f, 0.7f, 1.2f}) {
            const Strip strip([](int x) { return Rgb{x / 4, 90, 255 - x / 4}; },
                              [&](float x) {
                                  return q_for(slope * (std::clamp(x, 300.0f, 340.0f) -
                                                        320.0f) * 0.8f);
                              },
                              depth_w);
            const Rendered r = strip.eyes(plain());
            int steps = 0, holes = 0;
            for (int x = 40; x < Strip::kW - 40; ++x) {
                steps += r.info[3 * Strip::kW + x] & 1;
                holes += r.left.at(x, 3)[3] < 255 || r.right.at(x, 3)[3] < 255;
            }
            CHECK_MSG(steps == 0 && holes == 0,
                      "depth %d wide, slope %.1f: %d steps, %d holes", depth_w,
                      slope * 0.8f, steps, holes);
        }
    }
}

TEST(relief_a_smaller_depth_keeps_contours_in_place) {
    const auto post = [](float x) { return x >= 300 && x < 340; };
    for (const int depth_w : {320, 160}) {
        const Strip strip([&](int x) { return post(float(x)) ? kPost : kRedWall; },
                          [&](float x) { return q_for(post(x) ? 16.0f : -16.0f); }, depth_w);
        const Rendered r = strip.eyes(plain());
        int first = -1, last = -1;
        for (int x = 0; x < Strip::kW; ++x)
            if (r.disparity[3 * Strip::kW + x] > 0.0f) {
                if (first < 0) first = x;
                last = x;
            }
        CHECK_MSG(first == 300 && last == 339,
                  "depth %d wide: %d..%d", depth_w, first, last);
        CHECK(is(r.left.at(328, 3), kPost) && is(r.right.at(312, 3), kPost));
    }
}

TEST(pack_fine_detail_does_not_flicker_at_any_size) {
    // Columns one pixel wide, from pictures that are reduced one way and enlarged
    // the other. A signal may soften them; it may not beat against them.
    struct Case {
        uint32_t w, h;
        Signal signal;
        int range;       // 0 but for ratios that are not whole
    };
    static Packer packer(gpu().device.Get(), shaders());
    for (const Case c : {Case{1920, 1080, Signal::Sbs1080, 2},
                         Case{2560, 1440, Signal::Fp720, 2},
                         Case{3840, 2160, Signal::Tab1080, 2},
                         Case{1600, 900, Signal::Sbs1080, 40}}) {
        std::vector<uint32_t> px(size_t(c.w) * c.h);
        for (size_t i = 0; i < px.size(); ++i)
            px[i] = ((i % c.w) & 1) ? 0xFFFFFFFFu : 0xFF000000u;
        const Texture lines =
            make_texture(gpu().device.Get(), c.w, c.h, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                         D3D11_BIND_SHADER_RESOURCE, px.data(), c.w * 4);
        const SignalLayout& l = layout_of(c.signal);
        const Texture target =
            make_texture(gpu().device.Get(), l.width, l.height,
                         DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, D3D11_BIND_RENDER_TARGET);
        packer.render(gpu().ctx.Get(), target.rtv.Get(), c.signal, lines.srv.Get(),
                      lines.srv.Get());
        const Image image = grab(target.tex.Get());
        const Rect where = fit_content(l.eye[0], double(c.w) / c.h);
        int lo = 255, hi = 0;
        for (int x = where.x + 2; x < where.x + where.w - 2; ++x) {
            const int v = image.at(x, where.y + where.h / 2)[0];
            lo = (std::min)(lo, v);
            hi = (std::max)(hi, v);
        }
        CHECK_MSG(hi - lo <= c.range, "%ux%u into %s: %d..%d", c.w, c.h, l.name, lo, hi);
    }
}
