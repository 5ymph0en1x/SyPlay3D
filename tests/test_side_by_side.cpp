#include <cmath>
#include <limits>
#include <cstring>

#include <DirectXPackedVector.h>
#include "check.h"
#include "relief/side_by_side.h"
#include "relief/views_watch.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

constexpr int kSide = 64, kW = 2 * kSide;

// The left view: red is the column, green 10. The right view: green 200. Blue is the row.
std::vector<uint8_t> two_ramps() {
    std::vector<uint8_t> rgba(size_t(kW) * kSide * 4, 255);
    for (int y = 0; y < kSide; ++y) for (int x = 0; x < kW; ++x) {
        uint8_t* p = &rgba[(size_t(y) * kW + x) * 4];
        p[0] = uint8_t(x % kSide);
        p[1] = x < kSide ? 10 : 200;
        p[2] = uint8_t(y);
    }
    return rgba;
}

// Two cameras that look straight ahead, each with a square field: every eye may
// keep the whole of its view.
SideBySideSettings square_views() {
    SideBySideSettings s;
    s.difference = 0;
    s.top = .5f;
    s.horizon = 0;
    s.fill = false;
    return s;
}

bool close_to(float a, float b, float by = 2e-4f) { return std::abs(a - b) < by; }

}  // namespace

TEST(side_by_side_window_follows_the_engines_framing) {
    // Unreal's stereo emulation as it ships: 90 degrees, 54 of them on the outer
    // side and 36 on the inner, 42.3 up and 47.7 down. Their tangents:
    const float outer = 1.376382f, inner = .726543f, up = .909930f, down = 1.098989f;
    SideBySideSettings s;
    s.horizon = 0;
    s.fill = false;
    // What both see, around straight ahead: the inner side's reach on both sides.
    auto w = side_by_side_window(s, 16.f / 9);
    CHECK_MSG(close_to(w.u0[0], (outer - inner) / (outer + inner)) && close_to(w.u1[0], 1) &&
              close_to(w.u0[1], 0) && close_to(w.u1[1], 2 * inner / (outer + inner)) && w.v0 == 0 &&
              w.v1 == 1 && close_to(w.aspect, 2 * inner / (up + down)),
              "left %.4f..%.4f right %.4f..%.4f rows %.4f..%.4f aspect %.4f", w.u0[0], w.u1[0],
              w.u0[1], w.u1[1], w.v0, w.v1, w.aspect);
    // Straight ahead is at 65 % of the left view and at 35 % of the right one: as
    // measured in the game. Both eyes then show it at their middle.
    const float ahead = outer / (outer + inner);
    CHECK(close_to(ahead, .6545f) && close_to((ahead - w.u0[0]) / (w.u1[0] - w.u0[0]), .5f) &&
          close_to((1 - ahead - w.u0[1]) / (w.u1[1] - w.u0[1]), .5f));
    // To fill a 16:9 screen: as many rows above straight ahead as below.
    s.fill = true;
    w = side_by_side_window(s, 16.f / 9);
    const float tall = 2 * inner * 9 / 16;
    CHECK_MSG(close_to(w.v0, (up - tall / 2) / (up + down)) && close_to(w.v1, (up + tall / 2) / (up + down)) &&
              close_to(w.aspect, 16.f / 9) && close_to(w.u0[0], (outer - inner) / (outer + inner)),
              "rows %.4f..%.4f aspect %.4f", w.v0, w.v1, w.aspect);
    // The horizon two hundredths of the picture behind the screen: straight ahead is
    // that far apart in the two eyes, the right eye's further right.
    s.horizon = .02f;
    w = side_by_side_window(s, 16.f / 9);
    const float in_left = (ahead - w.u0[0]) / (w.u1[0] - w.u0[0]);
    const float in_right = (1 - ahead - w.u0[1]) / (w.u1[1] - w.u0[1]);
    CHECK_MSG(close_to(in_right - in_left, .02f) && close_to(w.u1[0], 1) && close_to(w.u0[1], 0) &&
              close_to(w.u1[0] - w.u0[0], w.u1[1] - w.u0[1]),
              "ahead at %.4f / %.4f", in_left, in_right);
    // Cameras set straight in the project: the whole view, less what the horizon takes.
    s.difference = 0;
    s.top = .5f;
    w = side_by_side_window(s, 16.f / 9);
    CHECK_MSG(close_to(w.u0[0], .02f / 1.02f) && close_to(w.u1[0], 1) && close_to(w.u0[1], 0) &&
              close_to(w.u1[1], 1 - .02f / 1.02f) && close_to(w.v1 - w.v0, 9 / 16.f / 1.02f) &&
              close_to(w.v0 + w.v1, 1),
              "left %.4f..%.4f right %.4f..%.4f rows %.4f..%.4f", w.u0[0], w.u1[0], w.u0[1],
              w.u1[1], w.v0, w.v1);
    // A screen taller than the view allows: the whole height, and bars at its sides.
    w = side_by_side_window(s, .5f);
    CHECK(w.v0 == 0 && w.v1 == 1 && close_to(w.aspect, 1 / 1.02f));
}

TEST(side_by_side_cut_places_the_picture_in_the_eye) {
    SideBySideSettings s = square_views();
    // A square view in a wide eye: as tall as it, in its middle, black at the sides.
    auto cut = side_by_side_cut(kW, kSide, kW, kSide, s);
    CHECK(cut.x0[0] == 0 && cut.x0[1] == kSide && cut.width == kSide && cut.y0 == 0 &&
          cut.height == kSide);
    CHECK(cut.first[0] == 0 && cut.last[0] == kSide - 1 && cut.first[1] == kSide &&
          cut.last[1] == kW - 1);
    CHECK(cut.box[0] == 32 && cut.box[1] == 0 && cut.box[2] == 96 && cut.box[3] == kSide);
    // In a tall eye: as wide as it, black above and below.
    cut = side_by_side_cut(kW, kSide, 100, 300, s);
    CHECK(cut.box[0] == 0 && cut.box[2] == 100 && cut.box[1] == 100 && cut.box[3] == 200);
    // The game drew the right view first.
    s.swapped = true;
    cut = side_by_side_cut(kW, kSide, kW, kSide, s);
    CHECK(cut.x0[0] == kSide && cut.x0[1] == 0 && cut.first[0] == kSide && cut.last[1] == kSide - 1);
    // The plain picture: the left camera's, twice.
    s.flat = true;
    cut = side_by_side_cut(kW, kSide, kW, kSide, s);
    CHECK(cut.x0[0] == kSide && cut.x0[1] == kSide && cut.last[1] == kW - 1);
    // Unreal's framing in a 2560 x 1440 window, for a screen of that size: 867 columns
    // by 574 rows of each view fill it.
    cut = side_by_side_cut(2560, 1440, 2560, 1440, {});
    CHECK_MSG(cut.box[0] == 0 && cut.box[1] == 0 && cut.box[2] == 2560 && cut.box[3] == 1440 &&
              std::abs(cut.width - 867.2f) < 1 && std::abs(cut.height - 574.7f) < 1 &&
              std::abs(cut.x0[0] - 412.8f) < 1 && cut.x0[1] == 1280,
              "x0 %.1f %.1f, %.1f columns, rows from %.1f, %.1f of them", cut.x0[0], cut.x0[1],
              cut.width, cut.y0, cut.height);
}

TEST(side_by_side_gives_each_eye_its_own_view) {
    const auto rgba = two_ramps();
    const auto whole = make_texture(gpu().device.Get(), kW, kSide, DXGI_FORMAT_R8G8B8A8_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE, rgba.data(), kW * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    SideBySideSettings s = square_views();
    // An eye of the picture's size: the view as it is, in its middle.
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s);
    Image left = grab(halves.eye(0).tex.Get()), right = grab(halves.eye(1).tex.Get());
    CHECK(left.w == kW && left.h == kSide && right.w == kW && right.h == kSide);
    int changed = 0, lit_outside = 0, holes = 0;
    for (int y = 0; y < kSide; ++y) for (int x = 0; x < kW; ++x) {
        const uint8_t* l = left.at(x, y);
        const uint8_t* r = right.at(x, y);
        holes += l[3] != 255 || r[3] != 255;
        if (x < 32 || x >= 96) {
            lit_outside += l[0] || l[1] || l[2] || r[0] || r[1] || r[2];
            continue;
        }
        changed += l[0] != x - 32 || l[1] != 10 || l[2] != y;
        changed += r[0] != x - 32 || r[1] != 200 || r[2] != y;
    }
    std::printf("    a pixel for a pixel: %d changed, %d lit outside the picture, %d not whole\n",
                changed, lit_outside, holes);
    CHECK(changed == 0 && lit_outside == 0 && holes == 0);

    // An eye twice as large each way: the same view, enlarged, and never a column of
    // the other view at the edge between them.
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s, 2 * kW, 2 * kSide);
    left = grab(halves.eye(0).tex.Get());
    right = grab(halves.eye(1).tex.Get());
    CHECK(left.w == 2 * kW && left.h == 2 * kSide);
    int worst_column = 0, worst_row = 0, foreign = 0;
    for (int y = 0; y < 2 * kSide; ++y) for (int x = 64; x < 192; ++x) {
        // Where the middle of this pixel falls in its view. The view's last column
        // and row are repeated past its edge.
        const float at = std::clamp((x - 64 + .5f) / 2 - .5f, 0.f, kSide - 1.f);
        const float row = std::clamp((y + .5f) / 2 - .5f, 0.f, kSide - 1.f);
        worst_column = (std::max)(worst_column, int(std::lround(std::abs(left.at(x, y)[0] - at))));
        worst_column = (std::max)(worst_column, int(std::lround(std::abs(right.at(x, y)[0] - at))));
        worst_row = (std::max)(worst_row, int(std::lround(std::abs(left.at(x, y)[2] - row))));
        worst_row = (std::max)(worst_row, int(std::lround(std::abs(right.at(x, y)[2] - row))));
        foreign += left.at(x, y)[1] != 10 || right.at(x, y)[1] != 200;
    }
    std::printf("    enlarged twice: columns off by %d at most, rows by %d, %d pixels of the "
                "other view\n", worst_column, worst_row, foreign);
    CHECK(worst_column <= 1 && worst_row <= 1 && foreign == 0);

    s.swapped = true;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s);
    CHECK(grab(halves.eye(0).tex.Get()).at(64, 30)[1] == 200 &&
          grab(halves.eye(1).tex.Get()).at(64, 30)[1] == 10);
    s.swapped = false;
    s.flat = true;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s);
    CHECK(worst(grab(halves.eye(0).tex.Get()), grab(halves.eye(1).tex.Get())) == 0);
    CHECK(grab(halves.eye(1).tex.Get()).at(64, 30)[1] == 10);
}

TEST(side_by_side_fills_the_screen_around_the_horizon) {
    // A game's two views as Unreal's stereo emulation frames them: a light straight
    // ahead is at 65.45 % of the left view's width and at 34.55 % of the right one's,
    // and at 45.3 % of their height.
    constexpr int w = 2000, h = 500, half = w / 2, ahead_row = 226;
    std::vector<uint8_t> rgba(size_t(w) * h * 4, 0);
    for (int y = 0; y < h; ++y)
        for (const int x : {654, half + 345})
            for (int k = -2; k <= 2; ++k) std::memset(&rgba[(size_t(y) * w + x + k) * 4], 255, 4);
    for (int x = 0; x < w; ++x)
        for (int k = -2; k <= 2; ++k) rgba[(size_t(ahead_row + k) * w + x) * 4 + 2] = 255;
    const auto whole = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE, rgba.data(), w * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    constexpr int ew = 1280, eh = 720;
    const auto light = [&](int eye, bool across) {
        const Image seen = grab(halves.eye(eye).tex.Get());
        double sum = 0, weight = 0;
        for (int i = 0; i < (across ? ew : eh); ++i) {
            const int v = across ? seen.at(i, 20)[0] : seen.at(20, i)[2];
            sum += (i + .5) * v;
            weight += v;
        }
        return weight > 0 ? sum / weight : -1.0;
    };
    SideBySideSettings s;
    s.horizon = 0;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s, ew, eh);
    const double on_left = light(0, true), on_right = light(1, true), row = light(0, false);
    // No black bar: the first and the last columns and rows are lit by the line.
    const Image filled = grab(halves.eye(0).tex.Get());
    CHECK(filled.at(0, int(row))[2] > 200 && filled.at(ew - 1, int(row))[2] > 200 &&
          filled.at(int(on_left), 0)[0] > 200 && filled.at(int(on_left), eh - 1)[0] > 200);
    s.horizon = .02f;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s, ew, eh);
    const double behind_left = light(0, true), behind_right = light(1, true);
    std::printf("    straight ahead at %.1f / %.1f across and %.1f down; then %.1f / %.1f\n",
                on_left, on_right, row, behind_left, behind_right);
    // On the screen, in the middle of it both ways.
    CHECK(std::abs(on_left - ew / 2) < 1.5 && std::abs(on_right - ew / 2) < 1.5 &&
          std::abs(row - eh / 2) < 1.5);
    // Behind it: two hundredths of the picture's width apart, the right eye's further right.
    CHECK(std::abs((behind_right - behind_left) - .02 * ew) < 1.0);
}

TEST(side_by_side_reduces_without_dropping_pixels) {
    // Columns one pixel wide, black and white in turn: read one pixel in two, an eye
    // half as large would be all black or all white. Every pixel counts: it is grey.
    constexpr int side = 128, w = 2 * side;
    std::vector<uint8_t> rgba(size_t(w) * side * 4, 255);
    for (int y = 0; y < side; ++y) for (int x = 0; x < w; ++x)
        std::memset(&rgba[(size_t(y) * w + x) * 4], x % 2 ? 255 : 0, 3);
    const auto whole = make_texture(gpu().device.Get(), w, side, DXGI_FORMAT_R8G8B8A8_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE, rgba.data(), w * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    halves.render(gpu().ctx.Get(), whole.srv.Get(), square_views(), side / 2, side / 2);
    const Image seen = grab(halves.eye(0).tex.Get());
    int darkest = 255, lightest = 0;
    for (int y = 4; y < side / 2 - 4; ++y) for (int x = 4; x < side / 2 - 4; ++x) {
        darkest = (std::min)(darkest, int(seen.at(x, y)[0]));
        lightest = (std::max)(lightest, int(seen.at(x, y)[0]));
    }
    std::printf("    fine columns, halved: %d to %d\n", darkest, lightest);
    CHECK(darkest >= 120 && lightest <= 136);
}

TEST(side_by_side_keeps_the_light_of_an_hdr_picture) {
    constexpr int w = 64, h = 8;
    std::vector<uint16_t> half_floats(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
        uint16_t* p = &half_floats[(size_t(y) * w + x) * 4];
        p[0] = p[1] = p[2] = DirectX::PackedVector::XMConvertFloatToHalf(x < w / 2 ? 4.f : .02f);
        p[3] = DirectX::PackedVector::XMConvertFloatToHalf(1.f);
    }
    const auto whole = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                    D3D11_BIND_SHADER_RESOURCE, half_floats.data(), w * 8);
    SideBySide halves(gpu().device.Get(), shaders());
    halves.render(gpu().ctx.Get(), whole.srv.Get(), {});
    const auto value = [&](int eye) {
        D3D11_TEXTURE2D_DESC desc;
        halves.eye(eye).tex->GetDesc(&desc);
        CHECK(desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT);
        const auto bytes = read_back(gpu().device.Get(), gpu().ctx.Get(), halves.eye(eye).tex.Get());
        uint16_t v;
        std::memcpy(&v, &bytes[(size_t(4) * w + w / 2) * 8], 2);
        return DirectX::PackedVector::XMConvertHalfToFloat(v);
    };
    CHECK(std::abs(value(0) - 4.f) < 1e-3f && std::abs(value(1) - .02f) < 1e-4f);
    CHECK(halves.eye_linear(0) && halves.eye_linear(1));
}

namespace {
// A scene of random upright bars, seen by two cameras whose pictures are `offset` of a
// view's width apart; 256 x 48 as the measure reads it.
std::vector<float> two_views(float offset, bool swapped = false, bool plain = false) {
    const int w = 128, h = 48;
    std::vector<float> scene(1024);
    uint32_t seed = 7;
    for (float& v : scene) {
        seed = seed * 1664525u + 1013904223u;
        v = plain ? 0.5f : float(seed >> 8) / float(1 << 24);
    }
    auto at = [&](float x, int y) {
        // Four bands of other bars, each a few cells wide as things in a picture are.
        const float f = x * 0.3f + 300.0f + float(y / 12) * 37.0f;
        const int i = int(std::floor(f));
        const float t = f - float(i);
        return scene[size_t(i) & 1023] * (1 - t) + scene[size_t(i + 1) & 1023] * t;
    };
    std::vector<float> light(size_t(2 * w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // The left view shows the scene `offset` further right: its column x holds
            // what the right view holds at x - offset * w.
            const float right = at(float(x), y), left = at(float(x) - offset * float(w), y);
            light[size_t(y) * 2 * w + (swapped ? w : 0) + x] = left;
            light[size_t(y) * 2 * w + (swapped ? 0 : w) + x] = right;
        }
    return light;
}
}  // namespace

TEST(side_by_side_measures_how_far_apart_the_views_are) {
    // The engine's own framing: 90 degrees and 0.2 between the eyes put the views 31 %
    // of their width apart; cameras that look straight ahead, not at all.
    CHECK(close_to(side_by_side_offset(90, 0.2f), 0.309f, 0.001f));
    CHECK(close_to(side_by_side_offset(90, 0), 0, 1e-5f));
    CHECK(close_to(side_by_side_difference(90, side_by_side_offset(90, 0.2f)), 0.2f, 1e-3f));
    CHECK(close_to(side_by_side_difference(70, side_by_side_offset(70, 0.35f)), 0.35f, 1e-3f));
    for (float offset : {0.0f, 0.02f, 0.309f, 0.45f, -0.05f}) {
        const auto light = two_views(offset);
        const SideBySideMeasure m = side_by_side_measure(light.data(), 256, 48);
        std::printf("    %+.3f apart: measured %+.4f, alike %.2f\n", offset, m.offset, m.score);
        if (offset == 0.309f) {
            LARGE_INTEGER a, b, f;
            QueryPerformanceFrequency(&f);
            QueryPerformanceCounter(&a);
            for (int i = 0; i < 20; ++i) side_by_side_measure(light.data(), 256, 48);
            QueryPerformanceCounter(&b);
            std::printf("    one measure takes %.2f ms\n",
                        double(b.QuadPart - a.QuadPart) * 1000.0 / double(f.QuadPart) / 20.0);
        }
        CHECK(m.score > 0.9f && close_to(m.offset, offset, 0.004f));
    }
    // The halves the other way round, said so.
    const auto swapped = two_views(0.309f, true);
    CHECK(close_to(side_by_side_measure(swapped.data(), 256, 48, true).offset, 0.309f, 0.004f));
    // A plain picture tells nothing, and says so.
    const auto plain = two_views(0.2f, false, true);
    CHECK(side_by_side_measure(plain.data(), 256, 48).score == 0);
    // Two pictures that have nothing in common: no trust.
    auto apart = two_views(0);
    uint32_t seed = 99;
    for (int y = 0; y < 48; ++y)
        for (int x = 128; x < 256; ++x) {
            seed = seed * 1664525u + 1013904223u;
            apart[size_t(y) * 256 + x] = float(seed >> 8) / float(1 << 24);
        }
    CHECK(side_by_side_measure(apart.data(), 256, 48).score < 0.5f);
}

TEST(side_by_side_witness_needs_looks_that_agree) {
    {   // A measure that is no number is no measure.
        SideBySideWitness none;
        SideBySideMeasure nan;
        nan.score = nan.offset = std::numeric_limits<float>::quiet_NaN();
        const float known[1] = {0};
        for (int k = 0; k < 20; ++k) CHECK(!none.see(nan, known, 1) && !a_pair(nan, known, 1));
        CHECK(none.verdict() == SideBySideWitness::kNone);
    }
    const float own = side_by_side_offset(90, 0.2f);
    // The game's file says straight cameras; the game's own framing is the other one known.
    const float known[] = {0.0f, own};
    SideBySideWitness witness;
    for (int i = 0; i < 5; ++i) CHECK(!witness.see({own + 0.004f * float(i % 2), 0.6f}, known, 2));
    CHECK(witness.verdict() == SideBySideWitness::kNone);
    // The picture shows the game's own framing: the second one known.
    CHECK(witness.see({own, 0.6f}, known, 2) && witness.verdict() == 1);
    // It stands: a menu, a look or two elsewhere change nothing.
    CHECK(!witness.see({0.1f, 0.2f}, known, 2));
    for (int i = 0; i < 3; ++i) CHECK(!witness.see({0.01f, 0.9f}, known, 2));
    CHECK(!witness.see({0.4f, 0.3f}, known, 2));
    CHECK(witness.verdict() == 1);
    // Six in a row that say straight, near things and all: the file is followed now.
    bool changed = false;
    for (int i = 0; i < 6; ++i) changed = witness.see({0.012f, 0.9f}, known, 2) || changed;
    CHECK(changed && witness.verdict() == 0);
    // Looks that do not agree with one another settle nothing.
    for (int i = 0; i < 12; ++i) CHECK(!witness.see({i % 2 ? 0.15f : 0.25f, 0.9f}, known, 2));
    CHECK(witness.verdict() == 0);
    // A framing nobody told of: taken as seen, and held still while it holds.
    changed = false;
    for (int i = 0; i < 6; ++i) changed = witness.see({0.155f, 0.8f}, known, 2) || changed;
    CHECK(changed && witness.verdict() == SideBySideWitness::kAsSeen &&
          close_to(witness.offset(), 0.155f, 1e-4f));
    for (int i = 0; i < 6; ++i) CHECK(!witness.see({0.165f, 0.8f}, known, 2));
    CHECK(close_to(witness.offset(), 0.155f, 1e-4f));
    witness.restart();
    CHECK(witness.verdict() == SideBySideWitness::kNone);
    // Whole views drawn for the capture, the horizon 2 % behind: the first known, though
    // straight cameras would look the same from here.
    const float three[] = {-0.02f, 0.0f, own};
    for (int i = 0; i < 6; ++i) witness.see({-0.012f, 0.9f}, three, 3);
    CHECK(witness.verdict() == 0);
}

TEST(side_by_side_takes_whole_views_whole) {
    SideBySideSettings s;
    s.whole = true;
    s.shape = 16.0f / 9.0f;
    const SideBySideWindow w = side_by_side_window(s, 16.0f / 9.0f);
    CHECK(w.u0[0] == 0 && w.u1[0] == 1 && w.u0[1] == 0 && w.u1[1] == 1 && w.v0 == 0 && w.v1 == 1 &&
          close_to(w.aspect, 16.0f / 9.0f, 1e-5f));
    // 5120 x 2880 from the game, a screen of 2560 x 1440: each view whole, the screen full.
    const SideBySideCut cut = side_by_side_cut(5120, 2880, 2560, 1440, s);
    CHECK(cut.x0[0] == 0 && cut.x0[1] == 2560 && cut.width == 2560 && cut.y0 == 0 &&
          cut.height == 2880);
    CHECK(close_to(cut.box[0], 0, 0.01f) && close_to(cut.box[1], 0, 0.01f) &&
          close_to(cut.box[2], 2560, 0.01f) && close_to(cut.box[3], 1440, 0.01f));
    // The same on a 16:10 screen: the whole picture, black above and below.
    const SideBySideCut bars = side_by_side_cut(5120, 2880, 2560, 1600, s);
    CHECK(bars.width == 2560 && bars.height == 2880 && close_to(bars.box[1], 80, 0.6f) &&
          close_to(bars.box[3], 1520, 0.6f) && close_to(bars.box[0], 0, 0.01f));
}

TEST(side_by_side_watches_the_picture_it_is_given) {
    // 512 x 96 on the card, the left view 0.25 of its width further right.
    const int w = 512, h = 96;
    const auto bars = two_views(0.25f);
    std::vector<float> pixels(size_t(w) * h * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const float v = bars[size_t(y / 2) * 256 + size_t(x / 2)];
            float* p = &pixels[(size_t(y) * w + x) * 4];
            p[0] = p[1] = p[2] = v;
            p[3] = 1;
        }
    Texture whole = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 D3D11_BIND_SHADER_RESOURCE, pixels.data(), w * 16);
    SideBySide halves(gpu().device.Get(), shaders());
    std::optional<SideBySideMeasure> seen;
    // In time, not in tries: the card may have other work.
    for (const auto until = GetTickCount64() + 10000; !seen && GetTickCount64() < until;) {
        seen = halves.watch(gpu().ctx.Get(), whole.srv.Get(), false);
        if (!seen) gpu().ctx->Flush(), Sleep(1);
    }
    CHECK(seen && seen->score > 0.9f && close_to(seen->offset, 0.25f, 0.006f));
}

namespace {
// Two whole views, 256 x 144 each: the left one of plain grey 51, the right one 102.
// And the game's interface, drawn once across both: an opaque red block on its left
// (columns 32 to 95), a half-transparent white one on its right (400 to 463), rows 16
// to 47 for both. Colour weighed by opacity, as the game leaves it.
constexpr int kOverW = 512, kOverH = 144;
std::vector<uint8_t> two_greys() {
    std::vector<uint8_t> rgba(size_t(kOverW) * kOverH * 4, 255);
    for (int y = 0; y < kOverH; ++y) for (int x = 0; x < kOverW; ++x) {
        uint8_t* p = &rgba[(size_t(y) * kOverW + x) * 4];
        p[0] = p[1] = p[2] = x < kOverW / 2 ? 51 : 102;
    }
    return rgba;
}
std::vector<uint8_t> an_interface() {
    std::vector<uint8_t> rgba(size_t(kOverW) * kOverH * 4, 0);
    for (int y = 16; y < 48; ++y) {
        for (int x = 32; x < 96; ++x) {
            uint8_t* p = &rgba[(size_t(y) * kOverW + x) * 4];
            p[0] = p[3] = 255;
        }
        for (int x = 400; x < 464; ++x) {
            uint8_t* p = &rgba[(size_t(y) * kOverW + x) * 4];
            p[0] = p[1] = p[2] = p[3] = 128;
        }
    }
    return rgba;
}
SideBySideSettings whole_views() {
    SideBySideSettings s;
    s.whole = true;
    s.shape = float(kOverW / 2) / kOverH;
    return s;
}
}  // namespace

// Half of the interface in each eye is what the game draws. Apart, the whole of it is
// laid over each eye, across the picture: where it is on an ordinary screen.
TEST(side_by_side_lays_the_whole_interface_over_each_eye) {
    const auto picture = two_greys(), layer = an_interface();
    const auto whole = make_texture(gpu().device.Get(), kOverW, kOverH, DXGI_FORMAT_R8G8B8A8_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE, picture.data(), kOverW * 4);
    const auto over = make_texture(gpu().device.Get(), kOverW, kOverH, DXGI_FORMAT_R8G8B8A8_UNORM,
                                   D3D11_BIND_SHADER_RESOURCE, layer.data(), kOverW * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    const int ew = kOverW / 2, eh = kOverH;
    // Without it: each eye its own grey, everywhere.
    halves.render(gpu().ctx.Get(), whole.srv.Get(), whole_views(), ew, eh);
    Image left = grab(halves.eye(0).tex.Get()), right = grab(halves.eye(1).tex.Get());
    CHECK(left.w == uint32_t(ew) && left.h == uint32_t(eh));
    CHECK(left.at(32, 32)[0] == 51 && right.at(32, 32)[0] == 102 && left.at(216, 32)[0] == 51);

    halves.render(gpu().ctx.Get(), whole.srv.Get(), whole_views(), ew, eh, {over.srv.Get()});
    left = grab(halves.eye(0).tex.Get());
    right = grab(halves.eye(1).tex.Get());
    int wrong = 0;
    for (int y = 0; y < eh; ++y) for (int x = 0; x < ew; ++x) {
        const bool rows = y >= 16 && y < 48;
        // Half as wide in an eye: the red block on columns 16 to 47, the white one on
        // 200 to 231. Their very edges are left out: a pixel there is part of each.
        const bool red = rows && x >= 18 && x < 46 && y >= 18 && y < 46;
        const bool white = rows && x >= 202 && x < 230 && y >= 18 && y < 46;
        const bool clear = !rows || y < 14 || y >= 50 || x < 14 || (x >= 50 && x < 198) ||
                           x >= 234;
        for (int eye = 0; eye < 2; ++eye) {
            const uint8_t* p = (eye ? right : left).at(x, y);
            const int grey = eye ? 102 : 51;
            if (red) wrong += p[0] != 255 || p[1] != 0 || p[2] != 0;
            // Half of what is behind, and half of white: 153 for the left eye, 179 for
            // the right one.
            else if (white) wrong += std::abs(int(p[0]) - (grey + 255) / 2) > 2 || p[0] != p[2];
            else if (clear || (y < 14 || y >= 50)) wrong += p[0] != grey || p[1] != grey;
            wrong += p[3] != 255;
        }
    }
    CHECK_MSG(wrong == 0, "%d pixels are not what they should be", wrong);
    // The same interface in both eyes at the same place: on the screen itself.
    CHECK(left.at(32, 32)[0] == 255 && right.at(32, 32)[0] == 255);
    CHECK(left.at(216, 32)[0] == 153 && std::abs(int(right.at(216, 32)[0]) - 179) <= 1);

    // In front of the screen by 4 % of the width: 2 % further right for the left eye,
    // 2 % further left for the right one. 5.12 pixels each, of 256.
    InterfaceOver near_one{over.srv.Get()};
    near_one.depth = 0.04f;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), whole_views(), ew, eh, near_one);
    left = grab(halves.eye(0).tex.Get());
    right = grab(halves.eye(1).tex.Get());
    CHECK(left.at(18, 32)[0] == 51 && left.at(24, 32)[0] == 255 && left.at(50, 32)[0] == 255);
    CHECK(right.at(13, 32)[0] == 255 && right.at(18, 32)[0] == 255 && right.at(45, 32)[0] == 102);

    // The plain picture asked for, to compare: nothing in front of the screen any more, the
    // interface no more than the scene. The two eyes are one and the same picture.
    SideBySideSettings plain = whole_views();
    plain.flat = true;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), plain, ew, eh, near_one);
    const Image flat_left = grab(halves.eye(0).tex.Get()), flat_right = grab(halves.eye(1).tex.Get());
    halves.render(gpu().ctx.Get(), whole.srv.Get(), plain, ew, eh, {over.srv.Get()});
    const Image on_screen = grab(halves.eye(0).tex.Get());
    int apart = 0, moved = 0;
    for (int y = 0; y < eh; ++y) for (int x = 0; x < ew; ++x) for (int c = 0; c < 3; ++c) {
        apart += flat_left.at(x, y)[c] != flat_right.at(x, y)[c];
        moved += flat_left.at(x, y)[c] != on_screen.at(x, y)[c];
    }
    CHECK_MSG(apart == 0 && moved == 0, "%d between the eyes, %d from the screen", apart, moved);
}

// On an HDR screen the eyes hold light: the interface's white is as bright as asked,
// and what shows through it keeps its own light.
TEST(side_by_side_lays_the_interface_in_light) {
    using DirectX::PackedVector::XMConvertFloatToHalf;
    using DirectX::PackedVector::XMConvertHalfToFloat;
    std::vector<uint16_t> half_floats(size_t(kOverW) * kOverH * 4);
    for (size_t i = 0; i < half_floats.size(); i += 4) {
        half_floats[i] = half_floats[i + 1] = half_floats[i + 2] = XMConvertFloatToHalf(10.f);
        half_floats[i + 3] = XMConvertFloatToHalf(1.f);
    }
    auto layer = an_interface();
    // The red block made white, for this one.
    for (int y = 16; y < 48; ++y) for (int x = 32; x < 96; ++x) {
        uint8_t* p = &layer[(size_t(y) * kOverW + x) * 4];
        p[1] = p[2] = 255;
    }
    const auto whole = make_texture(gpu().device.Get(), kOverW, kOverH,
                                    DXGI_FORMAT_R16G16B16A16_FLOAT, D3D11_BIND_SHADER_RESOURCE,
                                    half_floats.data(), kOverW * 8);
    const auto over = make_texture(gpu().device.Get(), kOverW, kOverH, DXGI_FORMAT_R8G8B8A8_UNORM,
                                   D3D11_BIND_SHADER_RESOURCE, layer.data(), kOverW * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    const int ew = kOverW / 2, eh = kOverH;
    InterfaceOver how{over.srv.Get()};
    how.nits = 400.0f;
    halves.render(gpu().ctx.Get(), whole.srv.Get(), whole_views(), ew, eh, how);
    const auto light = [&](int eye, int x, int y) {
        const auto bytes = read_back(gpu().device.Get(), gpu().ctx.Get(), halves.eye(eye).tex.Get());
        uint16_t v;
        std::memcpy(&v, &bytes[(size_t(y) * ew + x) * 8], 2);
        return XMConvertHalfToFloat(v);
    };
    // White at 400 nits: 5 where 1 is 80 nits. The lamp behind it, 800 nits, is hidden.
    CHECK(close_to(light(0, 32, 32), 5.0f, 0.01f) && close_to(light(1, 32, 32), 5.0f, 0.01f));
    // Half-transparent white (128 of 255, colour weighed alike): half of the lamp, and
    // the light of a grey of 128: as Unreal lays its interface on an HDR screen.
    const float a = 128.0f / 255.0f;
    const float grey = std::pow((a + 0.055f) / 1.055f, 2.4f);
    CHECK(close_to(light(0, 216, 32), 10.0f * (1 - a) + 5.0f * grey, 0.03f));
    // And nothing else has changed.
    CHECK(close_to(light(0, 128, 100), 10.0f, 0.01f) && close_to(light(1, 100, 8), 10.0f, 0.01f));
}

// For whoever shows the picture as it is: the interface back where the game had it.
TEST(side_by_side_lays_the_interface_back_on_the_whole_picture) {
    const auto picture = two_greys(), layer = an_interface();
    const auto whole = make_texture(gpu().device.Get(), kOverW, kOverH, DXGI_FORMAT_R8G8B8A8_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE, picture.data(), kOverW * 4);
    const auto over = make_texture(gpu().device.Get(), kOverW, kOverH, DXGI_FORMAT_R8G8B8A8_UNORM,
                                   D3D11_BIND_SHADER_RESOURCE, layer.data(), kOverW * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    CHECK(halves.laid(gpu().ctx.Get(), whole.srv.Get(), {}) == whole.srv.Get());
    ID3D11ShaderResourceView* const with = halves.laid(gpu().ctx.Get(), whole.srv.Get(),
                                                       {over.srv.Get()});
    CHECK(with && with != whole.srv.Get());
    ComPtr<ID3D11Resource> resource;
    with->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    CHECK(SUCCEEDED(resource.As(&texture)));
    const Image seen = grab(texture.Get());
    CHECK(seen.w == uint32_t(kOverW) && seen.h == uint32_t(kOverH));
    int wrong = 0;
    for (int y = 0; y < kOverH; ++y) for (int x = 0; x < kOverW; ++x) {
        const uint8_t* p = seen.at(x, y);
        const bool rows = y >= 16 && y < 48;
        const int grey = x < kOverW / 2 ? 51 : 102;
        if (rows && x >= 32 && x < 96) wrong += p[0] != 255 || p[1] != 0;
        else if (rows && x >= 400 && x < 464) wrong += std::abs(int(p[0]) - (102 * 127 / 255 + 128)) > 1;
        else wrong += p[0] != grey;
    }
    CHECK_MSG(wrong == 0, "%d pixels are not what they should be", wrong);
}

// What it costs on the card at the sizes of a real session: 5120 x 2880 from the game,
// in light, two eyes of 2560 x 1440. Told, and held to a loose bound: a picture at 120
// a second has 8.3 ms in all.
TEST(side_by_side_interface_costs_little) {
    constexpr int w = 5120, h = 2880;
    std::vector<uint16_t> light(size_t(w) * h * 4, DirectX::PackedVector::XMConvertFloatToHalf(1.f));
    std::vector<uint8_t> layer(size_t(w) * h * 4, 0);
    for (int y = 2000; y < 2700; ++y) for (int x = 200; x < 1800; ++x)
        std::memset(&layer[(size_t(y) * w + x) * 4], 200, 4);
    const auto whole = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R16G16B16A16_FLOAT,
                                    D3D11_BIND_SHADER_RESOURCE, light.data(), w * 8);
    const auto over = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                                   D3D11_BIND_SHADER_RESOURCE, layer.data(), w * 4);
    SideBySide halves(gpu().device.Get(), shaders());
    SideBySideSettings s;
    s.whole = true;
    D3D11_QUERY_DESC ask = {D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> done;
    CHECK(SUCCEEDED(gpu().device->CreateQuery(&ask, &done)));
    const auto each = [&](const InterfaceOver& with) {
        const auto finish = [&] {
            gpu().ctx->End(done.Get());
            BOOL over_now = FALSE;
            while (gpu().ctx->GetData(done.Get(), &over_now, sizeof over_now, 0) != S_OK || !over_now)
                Sleep(0);
        };
        halves.render(gpu().ctx.Get(), whole.srv.Get(), s, 2560, 1440, with);
        finish();
        LARGE_INTEGER f, a, b;
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&a);
        for (int i = 0; i < 40; ++i)
            halves.render(gpu().ctx.Get(), whole.srv.Get(), s, 2560, 1440, with);
        finish();
        QueryPerformanceCounter(&b);
        return 1000.0 * double(b.QuadPart - a.QuadPart) / double(f.QuadPart) / 40;
    };
    InterfaceOver on_screen{over.srv.Get()}, in_front{over.srv.Get()};
    in_front.depth = 0.01f;
    const double plain = each({}), with = each(on_screen), shifted = each(in_front);
    std::printf("    two eyes take %.2f ms; with the interface %.2f ms; in front of the screen "
                "%.2f ms\n", plain, with, shifted);
    CHECK(with - plain < 3.0 && shifted - plain < 4.0);
}

// ---- what is concluded of the views, picture after picture -----------------------

namespace {
SideBySideMeasure a_look(float score, float left, float right) {
    SideBySideMeasure m;
    m.score = score;
    m.detail[0] = left, m.detail[1] = right;
    return m;
}
// Straight cameras, the horizon 2 % behind.
bool pair_of(const SideBySideMeasure& look) {
    const float known = -0.02f;
    return a_pair(look, &known, 1);
}
template <class Watch>
bool see(Watch& watch, const SideBySideMeasure& look) { return watch.see(look, pair_of(look)); }
}  // namespace

// The numbers are those of the player's own picture of Hellraiser, its right view lost
// to an upscaler: mist, dots and half the interface were left in it.
TEST(views_a_lost_eye_is_told_from_a_dark_one) {
    const SideBySideMeasure lost = a_look(0.2f, 0.372f, 0.063f), well = a_look(0.8f, 0.37f, 0.36f);
    BlindEye eye;
    for (int i = 0; i < 5; ++i) CHECK(!see(eye, lost) && eye.lost() < 0 && eye.odd());
    CHECK(see(eye, lost) && eye.lost() == 1 && eye.good() == 0);
    CHECK(!see(eye, lost) && eye.lost() == 1);
    CHECK(see(eye, well) && eye.lost() < 0);          // back at the first pair alike
    // Not in a row: never concluded.
    for (int i = 0; i < 20; ++i) CHECK(!see(eye, i % 5 ? lost : well) && eye.lost() < 0);
    eye.restart();
    // Alike, but where no framing puts two views: not a pair, and the eye still lost.
    SideBySideMeasure elsewhere = lost;
    elsewhere.score = 0.6f, elsewhere.offset = 0.625f;
    for (int i = 0; i < 6; ++i) see(eye, elsewhere);
    CHECK(eye.lost() == 1);
    eye.restart();
    // Dark everywhere, as detailed on both sides, alike in spite of it: not lost.
    for (int i = 0; i < 20; ++i) {
        CHECK(!see(eye, a_look(0.1f, 0.04f, 0.0f)));
        CHECK(!see(eye, a_look(0.1f, 0.30f, 0.12f)));
        CHECK(!see(eye, a_look(0.7f, 0.40f, 0.05f)));
    }
    // The left one lost, then a dark place: well again only after several looks.
    for (int i = 0; i < 6; ++i) see(eye, a_look(0.1f, 0.01f, 0.3f));
    CHECK(eye.lost() == 0 && eye.good() == 1);
    for (int i = 0; i < 5; ++i) CHECK(!see(eye, a_look(0.1f, 0.02f, 0.03f)) && eye.lost() == 0);
    CHECK(see(eye, a_look(0.1f, 0.02f, 0.03f)) && eye.lost() < 0);
}

TEST(views_a_title_screen_is_told_from_two_views) {
    const SideBySideMeasure unlike = a_look(0.1f, 0.3f, 0.2f), alike = a_look(0.8f, 0.3f, 0.3f);
    NoViews none;
    double now = 1000;
    const auto pictures = [&](int n, bool framed, int32_t calls) {
        for (int i = 0; i < n; ++i) none.picture(framed, calls, now += 16);
    };
    // The capture knows nothing of this game's framing: never concluded.
    pictures(500, false, 0);
    for (int i = 0; i < 9; ++i) none.see(pair_of(unlike));
    CHECK(!none.plain() && !none.never() && !none.drawn());
    // It counts, nothing is asked, and the halves have nothing alike: a title screen.
    pictures(40, true, 0);
    CHECK(!none.plain());                    // one proof is not two
    none.see(pair_of(unlike));
    CHECK(!none.plain());
    none.see(pair_of(unlike));
    CHECK(none.plain() && !none.drawn());
    // The first view: relief at once.
    pictures(1, true, 2);
    CHECK(!none.plain() && none.drawn());
    int32_t calls = 2;
    for (int i = 0; i < 100; ++i) {
        pictures(1, true, calls += 2);
        none.see(pair_of(unlike));                    // a wall before one eye
        CHECK(!none.plain());
    }
    // The count stands still but two views are seen: relief stays, and it is told.
    pictures(100, true, calls);
    for (int i = 0; i < 6; ++i) none.see(pair_of(alike));
    CHECK(!none.plain() && none.torn() && !none.never());
    // Three minutes of pictures without a single framing: it does not draw two views.
    // A pause between two pictures counts for a quarter of a second at most.
    NoViews other;
    now = 1000;
    other.picture(true, 0, now);
    for (int i = 0; i < 700; ++i) other.picture(true, 0, now += 10000);
    CHECK(!other.never());                   // 700 quarters
    for (int i = 0; i < 21; ++i) other.picture(true, 0, now += 250);
    CHECK(other.never());
    other.picture(true, 1, now += 16);
    CHECK(!other.never());
}

TEST(views_smaller_eyes_are_asked_looked_at_and_kept_or_given_back) {
    using Step = ExactEyes::Step;
    ExactEyes::Picture p;
    p.can = p.apart = p.drawn = true;
    p.eye = {2560, 1440}, p.room = p.given = {2560, 2880};
    p.now_ms = 1000;
    ExactEyes exact;
    const auto pass = [&](int n) { for (int i = 0; i < n; ++i) { p.now_ms += 16; exact.picture(p); } };
    SideBySideMeasure followed = a_look(0.8f, 0.3f, 0.3f), ignored = followed, still = followed;
    followed.compared = ignored.compared = still.compared = true;
    followed.change = ignored.change = 0.08f;
    see(exact, followed);                                            // no step of its own: nothing
    followed.used[1] = ignored.used[1] = still.used[1] = 0.5f;
    ignored.rest_change = 0.07f, ignored.rest_detail = still.rest_detail = 0.3f;

    pass(200);
    CHECK(exact.step() == Step::waiting && !exact.ask().width);      // 3.2 s
    pass(60);
    CHECK(exact.step() == Step::asked && exact.ask().width == 2560 && exact.ask().height == 1440 &&
          exact.hold() && exact.used_x() == 1.0f && exact.used_y() == 0.5f);
    p.given = {2560, 1440};
    pass(7);
    CHECK(exact.step() == Step::asked);
    pass(1);
    CHECK(exact.step() == Step::proving && exact.hold());
    SideBySideMeasure early = followed;
    early.used[1] = 1;                      // asked before the views were smaller
    for (int i = 0; i < 5; ++i) CHECK(!see(exact, early));
    CHECK(!see(exact, followed) && see(exact, followed) && exact.step() == Step::kept && !exact.hold());
    // The interface goes for a few seconds: nothing changes. For long: all the room again.
    p.apart = false;
    pass(900);
    CHECK(exact.step() == Step::kept);
    pass(60);
    CHECK(exact.step() == Step::back && !exact.ask().width && exact.hold() && exact.used_y() == 0.5f);
    p.given = p.room;
    pass(8);
    CHECK(exact.step() == Step::waiting && exact.used_y() == 1.0f && !exact.hold());
    // Apart again: asked again, and not proved twice.
    p.apart = true;
    pass(260);
    CHECK(exact.step() == Step::asked);
    p.given = {2560, 1440};
    pass(8);
    CHECK(exact.step() == Step::kept);
    // No scene for a while, a menu: the interface is not missed there.
    p.drawn = p.apart = false;
    pass(2000);
    CHECK(exact.step() == Step::kept);

    // A game that draws its views as large as before all the same: seen, given back, and
    // never asked again.
    exact.restart();
    p.drawn = p.apart = true, p.given = p.room;
    pass(260);
    p.given = {2560, 1440};
    pass(8);
    CHECK(exact.step() == Step::proving);
    see(exact, ignored), see(exact, ignored);
    CHECK(see(exact, ignored) && exact.step() == Step::back && *exact.why());
    p.given = p.room;
    pass(8);
    CHECK(exact.step() == Step::refused && !exact.hold() && exact.used_y() == 1.0f);
    pass(1000);
    CHECK(exact.step() == Step::refused && !exact.ask().width);

    // Kept, then the game stops following: three looks in a row against it, and for good.
    // A look that is for it in between, and it stays.
    const auto until_kept = [&] {
        exact.restart();
        p.can = p.drawn = p.apart = true, p.room = p.given = {2560, 2880};
        pass(260);
        p.given = {2560, 1440};
        pass(8);
        see(exact, followed), see(exact, followed);
        CHECK(exact.step() == Step::kept && !exact.doubtful());
    };
    until_kept();
    see(exact, ignored), see(exact, ignored);
    CHECK(exact.doubtful());
    see(exact, followed);
    CHECK(!exact.doubtful());
    see(exact, still), see(exact, ignored), see(exact, ignored);
    CHECK(exact.step() == Step::kept);
    CHECK(see(exact, ignored) && exact.step() == Step::back && !exact.ask().width);
    // Once is not for good: it is asked again, and has to be proven again.
    const auto asked_again = [&] {
        p.given = p.room;
        pass(8);
        CHECK(exact.step() == Step::waiting && exact.used_y() == 1.0f);
        pass(260);
        CHECK(exact.step() == Step::asked);
        p.given = exact.ask();
        pass(8);
        CHECK(exact.step() == Step::proving);
    };
    asked_again();
    see(exact, ignored), see(exact, ignored);
    CHECK(see(exact, ignored) && exact.step() == Step::back);
    p.given = p.room;
    pass(8);
    CHECK(exact.step() == Step::refused);            // it no longer follows, then
    // One that follows, stops, follows: the third time within minutes is the last.
    until_kept();
    for (int fall = 1; fall <= ExactEyes::kFalls; ++fall) {
        see(exact, ignored), see(exact, ignored);
        CHECK(see(exact, ignored) && exact.step() == Step::back);
        if (fall == ExactEyes::kFalls) break;
        asked_again();
        see(exact, followed), see(exact, followed);
        CHECK(exact.step() == Step::kept);
    }
    p.given = p.room;
    pass(8);
    CHECK(exact.step() == Step::refused);
    // Minutes apart, they are not counted together.
    until_kept();
    for (int fall = 0; fall < 2 * ExactEyes::kFalls; ++fall) {
        pass(int(ExactEyes::kLongStayMs / 16) + 1);
        see(exact, ignored), see(exact, ignored);
        CHECK(see(exact, ignored) && exact.step() == Step::back);
        asked_again();
        see(exact, followed), see(exact, followed);
        CHECK(exact.step() == Step::kept);
    }

    // A menu, a loading picture, a film over the whole window: what moves under the views
    // is not them, for no two views are seen above. It says nothing of the game.
    SideBySideMeasure covered = ignored;
    covered.score = 0.1f;
    for (int i = 0; i < 50; ++i) CHECK(!see(exact, covered));
    CHECK(exact.step() == Step::kept && !exact.doubtful());
    exact.restart();
    p.given = p.room;
    pass(260);
    p.given = {2560, 1440};
    pass(8);
    for (int i = 0; i < 5; ++i) CHECK(!see(exact, covered));
    CHECK(exact.step() == Step::proving);
    CHECK(!see(exact, followed) && see(exact, followed) && exact.step() == Step::kept);

    // Asked for and taken back over and over: left there. Long stays do not count.
    int stays = 0;
    for (const int length : {10, 700}) {
        until_kept();
        for (stays = 0; stays < 12 && exact.step() != Step::refused; ++stays) {
            pass(length);
            p.can = false;
            pass(1);
            CHECK(exact.step() == Step::back);
            p.given = p.room;
            pass(8);
            p.can = true;
            if (exact.step() == Step::refused) break;
            pass(260);
            p.given = exact.ask();
            pass(8);
            CHECK(exact.step() == Step::kept);       // proven already
        }
        CHECK_MSG(stays == (length == 10 ? ExactEyes::kShortStays - 1 : 12), "%d stays", stays);
    }

    // The window takes another size and the eye keeps its own: what the views fill of
    // their halves is no longer the same, and is not cut as before.
    until_kept();
    CHECK(exact.used_x() == 1.0f && exact.used_y() == 0.5f);
    p.room = {3200, 1800};                           // from 5120x2880 to 6400x1800
    pass(1);
    CHECK_MSG(exact.hold() && exact.ask().width == 2560 && exact.ask().height == 1440 &&
              exact.used_x() == 0.8f && exact.used_y() == 0.8f, "step %d, %.3f x %.3f of a half",
              int(exact.step()), exact.used_x(), exact.used_y());
    pass(8);
    CHECK(exact.step() == Step::kept && !exact.hold());      // proven already
    // The same while it is still being asked for, or looked at.
    for (const Step at : {Step::asked, Step::proving}) {
        exact.restart();
        p.room = p.given = {2560, 2880};
        pass(260);
        CHECK(exact.step() == Step::asked);
        p.given = {2560, 1440};
        if (at == Step::proving) pass(8);
        CHECK(exact.step() == at && exact.used_y() == 0.5f);
        p.room = {3200, 1800};
        pass(1);
        CHECK(exact.step() == Step::asked && exact.used_x() == 0.8f && exact.used_y() == 0.8f);
    }

    // Nothing moves on the picture, or it is dark: nothing is told. It holds the picture
    // each time: not tried again before there is something to see. Then, three times.
    SideBySideMeasure whole = a_look(0.8f, 0.3f, 0.3f), dark = a_look(0.8f, 0.03f, 0.03f);
    whole.compared = dark.compared = true, whole.change = dark.change = 0.08f;
    for (const bool light : {false, true}) {
        p.room = p.given = {2560, 2880};
        exact.restart();
        int asked = 0;
        for (int i = 0; i < 4000 && exact.step() != Step::refused; ++i) {
            const Step before = exact.step();
            p.given = exact.ask().width ? exact.ask() : p.room;
            pass(1);
            if (exact.step() == Step::proving) see(exact, still);
            else if (exact.step() == Step::waiting && i % 20 == 0) see(exact, light ? whole : dark);
            asked += before != Step::asked && exact.step() == Step::asked;
        }
        CHECK_MSG(asked == (light ? ExactEyes::kTries : 1) && (exact.step() == Step::refused) == light,
                  "%d times, step %d", asked, int(exact.step()));
    }

    // Without HDR the interface is taken back from the picture. The capture copies each
    // view into the rest of its half for that, and says so: that is the proof.
    const auto fills = [&] { p.given = p.filled = {2560, 1440}; };
    exact.restart();
    p.can = p.drawn = p.apart = p.lifted = true, p.room = p.given = {2560, 2880}, p.filled = {};
    pass(260);
    CHECK(exact.step() == Step::asked);
    fills();
    pass(8);
    CHECK(exact.step() == Step::proving && exact.hold());
    CHECK(!see(exact, ignored) && !see(exact, ignored) && !see(exact, ignored));  // of the copies
    pass(8);
    CHECK(exact.step() == Step::kept && exact.used_y() == 0.5f);
    for (int i = 0; i < 9; ++i) CHECK(!see(exact, ignored) && !exact.doubtful());
    // A film with no interface to take apart: the halves are full, and all is well.
    p.apart = p.lifted = false;
    pass(2000);
    CHECK(exact.step() == Step::kept);
    // They no longer are: nothing keeps the interface apart then.
    p.filled = {};
    pass(1000);
    CHECK(exact.step() == Step::back);
    // The game follows, by all signs, and the capture finds no view to copy: smaller ones
    // are worth nothing. Tried again, and not for ever.
    exact.restart();
    p.apart = p.lifted = true, p.room = p.given = {2560, 2880}, p.filled = {};
    int tried = 0;
    for (int i = 0; i < 4000 && exact.step() != Step::refused; ++i) {
        const Step before = exact.step();
        p.given = exact.ask().width ? exact.ask() : p.room;
        pass(1);
        if (exact.step() == Step::proving) see(exact, followed);
        CHECK(exact.step() != Step::kept);
        tried += before != Step::asked && exact.step() == Step::asked;
    }
    CHECK(tried == ExactEyes::kTries && exact.step() == Step::refused);
    // And one that does not follow at all is seen as soon as with HDR.
    exact.restart();
    p.given = p.room;
    pass(260);
    p.given = {2560, 1440};
    pass(8);
    see(exact, ignored), see(exact, ignored);
    CHECK(see(exact, ignored) && exact.step() == Step::back);
    p.lifted = false;

    // S.T.A.L.K.E.R. 2, 23 December 2026: at night nothing on the picture tells, and old
    // pictures under the views are taken for the views. But the game copies each view into
    // its picture itself: their size is there, whatever they show.
    exact.restart();
    p.can = p.drawn = p.apart = true, p.filled = {}, p.room = p.given = p.copied = {2560, 2880};
    const auto obeys = [&] { p.given = p.copied = {2560, 1440}; };
    pass(260);
    obeys();
    pass(8);
    CHECK(exact.step() == Step::kept && exact.used_y() == 0.5f);         // nothing was held longer
    for (int i = 0; i < 9; ++i) CHECK(!see(exact, ignored) && !exact.doubtful());
    CHECK(exact.step() == Step::kept);
    // Its word comes some pictures after the size: waited for.
    exact.restart();
    p.given = p.copied = p.room;
    pass(260);
    p.given = {2560, 1440};
    pass(8);
    CHECK(exact.step() == Step::proving);
    obeys();
    pass(8);
    CHECK(exact.step() == Step::kept);
    // A loading picture: no view is copied for seconds, and nothing is concluded of it.
    p.copied = {};
    pass(400);
    for (int i = 0; i < 9; ++i) CHECK(!see(exact, ignored));
    CHECK(exact.step() == Step::kept);
    // Once in a while a view of another size: nothing either. For good: it no longer follows.
    p.copied = p.room;
    pass(7);
    obeys();
    pass(1);
    CHECK(exact.step() == Step::kept);
    p.copied = p.room;
    pass(8);
    CHECK(exact.step() == Step::back && !std::strcmp(exact.why(), "the views fill their halves again"));
    p.given = p.room;
    pass(270);
    CHECK(exact.step() == Step::asked);                                  // and asked again
    obeys();
    pass(8);
    CHECK(exact.step() == Step::kept);
    // One that never does, seen at once, and not asked again.
    exact.restart();
    p.given = p.copied = p.room;
    pass(260);
    p.given = {2560, 1440};
    pass(8);
    CHECK(exact.step() == Step::proving);
    pass(8);
    CHECK(exact.step() == Step::back);
    p.given = p.room;
    pass(8);
    CHECK(exact.step() == Step::refused);
    // An interface taken back from the picture needs the capture's copies all the same.
    exact.restart();
    p.lifted = true, p.given = p.copied = p.room;
    pass(260);
    obeys();
    pass(30);
    CHECK(exact.step() == Step::proving);
    p.filled = {2560, 1440};
    pass(8);
    CHECK(exact.step() == Step::kept);
    p.lifted = false, p.filled = p.copied = {};

    // A window no larger than the eyes, a capture that cannot, an interface painted in:
    // never asked.
    for (int why = 0; why < 3; ++why) {
        exact.restart();
        p.can = why != 0, p.apart = why != 1;
        p.room = p.given = why == 2 ? ViewSize{1280, 1440} : ViewSize{2560, 2880};
        pass(1000);
        CHECK(exact.step() == Step::waiting && !exact.ask().width);
    }
}

// The card's side: views smaller than their halves are measured, and cut, by themselves.
TEST(side_by_side_takes_views_smaller_than_their_halves) {
    const int w = 512, h = 192;          // each view 256 x 96, in a half of 256 x 192
    const auto bars = two_views(0.25f);
    std::vector<float> pixels(size_t(w) * h * 4);
    const auto paint = [&](float under) {
        uint32_t seed = 7;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                seed = seed * 1664525u + 1013904223u;
                const float v = y < h / 2 ? bars[size_t(y / 2) * 256 + size_t(x / 2)]
                                          : under * float(seed >> 8) / float(1 << 24);
                float* p = &pixels[(size_t(y) * w + x) * 4];
                p[0] = p[1] = p[2] = v;
                p[3] = 1;
            }
    };
    for (const float under : {0.0f, 1.0f}) {
        paint(under);
        Texture whole = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                     D3D11_BIND_SHADER_RESOURCE, pixels.data(), w * 16);
        SideBySide halves(gpu().device.Get(), shaders());
        std::optional<SideBySideMeasure> seen;
        int looks = 0;
        for (const auto until = GetTickCount64() + 10000; looks < 2 && GetTickCount64() < until;) {
            const auto one = halves.watch(gpu().ctx.Get(), whole.srv.Get(), false, 1, 1.0f, 0.5f);
            if (one) seen = one, ++looks;
            else gpu().ctx->Flush(), Sleep(1);
        }
        CHECK(looks == 2 && seen->score > 0.9f && close_to(seen->offset, 0.25f, 0.006f) &&
              seen->detail[0] > 0.1f && seen->detail[1] > 0.1f);
        CHECK(seen->compared && seen->change == 0 && seen->rest_change == 0);
        CHECK(under > 0 ? seen->rest_detail > 0.1f : seen->rest_detail == 0);
    }
    SideBySideSettings s;
    s.whole = true, s.shape = 256.0f / 96.0f, s.used_y = 0.5f;
    const SideBySideCut cut = side_by_side_cut(w, h, 256, 96, s);
    CHECK(cut.width == 256 && cut.height == 96 && cut.y0 == 0 && cut.last_row == 95 &&
          cut.x0[0] == 0 && cut.x0[1] == 256 && cut.last[1] == 511 && cut.box[2] == 256 && cut.box[3] == 96);
    // Each eye is its view to the pixel, and takes no row from under it.
    paint(1.0f);
    Texture whole = make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R32G32B32A32_FLOAT,
                                 D3D11_BIND_SHADER_RESOURCE, pixels.data(), w * 16);
    SideBySide halves(gpu().device.Get(), shaders());
    halves.render(gpu().ctx.Get(), whole.srv.Get(), s, 256, 96);
    int wrong = 0;
    for (int eye = 0; eye < 2; ++eye) {
        const auto shown = read_back(gpu().device.Get(), gpu().ctx.Get(), halves.eye(eye).tex.Get());
        for (int y = 0; y < 96; ++y)
            for (int x = 0; x < 256; ++x) {
                const float v = pixels[(size_t(y) * w + eye * 256 + x) * 4];
                wrong += std::abs(int(shown[(size_t(y) * 256 + x) * 4]) - int(std::lround(v * 255))) > 1;
            }
    }
    CHECK_MSG(wrong == 0, "%d pixels", wrong);
    // One good eye for both; and a picture that holds no views, whole in each.
    s.only = 1;
    CHECK(side_by_side_cut(w, h, 256, 96, s).first[0] == 256 && side_by_side_cut(w, h, 256, 96, s).first[1] == 256);
    SideBySideSettings plain;
    plain.plain = true;
    const SideBySideCut all = side_by_side_cut(512, 288, 1280, 720, plain);
    CHECK(all.width == 512 && all.height == 288 && all.last[0] == 511 && all.last_row == 287 &&
          all.x0[1] == 0 && all.box[2] == 1280 && all.box[3] == 720);
}
