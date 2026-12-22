// The interface taken back from two pictures, with it and without it: against one that is
// known, in the ten bits and the eight bits a game's picture comes in.
#include <algorithm>
#include <cmath>
#include <cstring>

#include "check.h"
#include "gpu_for_tests.h"
#include "relief/interface_lift.h"
#include "relief/side_by_side.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

constexpr int kWide = 640, kHigh = 576;      // columns: the scene; rows: bands of interface
constexpr int kBand = 96;
enum Band { None, White, Black, Half, Gradient, Solid };

ShaderLibrary& shaders() {
    static ShaderLibrary library;
    return library;
}

struct Ink {
    float c[3] = {}, a = 0;
};
Ink ink(int x, int y) {
    switch (y / kBand) {
    case White: return {{1, 1, 1}, 1};
    case Black: return {{0, 0, 0}, 1};
    case Half: return {{0.9f, 0.35f, 0.1f}, 0.5f};
    case Gradient: return {{0.2f, 0.7f, 1.0f}, float(x) / float(kWide - 1)};
    case Solid: return {{0.45f, 0.5f, 0.55f}, 1};
    default: return {};
    }
}
float scene(int x, int y, int channel) {
    return 0.5f + 0.5f * std::sin(0.11f * float(x) + 0.7f * float(y) + 2.1f * float(channel));
}

// Both pictures in whole steps, blended as a card does: on the rounded numbers.
struct Two {
    int most;
    std::vector<int> full, under;
    Texture with, without;
    float at(const std::vector<int>& from, int x, int y, int c) const {
        return float(from[size_t(y * kWide + x) * 3 + size_t(c)]) / float(most);
    }
};
Texture texture_of(const std::vector<int>& v, bool ten) {
    std::vector<uint32_t> packed(size_t(kWide) * kHigh);
    for (size_t i = 0; i < packed.size(); ++i)
        packed[i] = ten ? uint32_t(v[3 * i]) | uint32_t(v[3 * i + 1]) << 10 |
                              uint32_t(v[3 * i + 2]) << 20 | 3u << 30
                        : uint32_t(v[3 * i]) | uint32_t(v[3 * i + 1]) << 8 |
                              uint32_t(v[3 * i + 2]) << 16 | 255u << 24;
    return make_texture(gpu().device.Get(), kWide, kHigh,
                        ten ? DXGI_FORMAT_R10G10B10A2_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM,
                        D3D11_BIND_SHADER_RESOURCE, packed.data(), kWide * 4);
}
Two two_pictures(bool ten, int nudge = 0) {
    Two t{ten ? 1023 : 255};
    for (int y = 0; y < kHigh; ++y) for (int x = 0; x < kWide; ++x) for (int c = 0; c < 3; ++c) {
        const Ink i = ink(x, y);
        const int under = int(std::lround(scene(x, y, c) * float(t.most)));
        float v = i.c[c] * i.a * float(t.most) + float(under) * (1 - i.a);
        if (y / kBand == None && nudge) v = float(under + ((x + y) & 1 ? nudge : -nudge));
        t.under.push_back(under);
        t.full.push_back(std::clamp(int(std::lround(v)), 0, t.most));
    }
    t.with = texture_of(t.full, ten);
    t.without = texture_of(t.under, ten);
    return t;
}

std::vector<uint8_t> bytes_in(ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "a texture");
    return read_back(gpu().device.Get(), gpu().ctx.Get(), texture.Get());
}
// Red, green, blue, opacity.
std::vector<float> layer_of(InterfaceLift& lift, const Two& t) {
    ID3D11ShaderResourceView* const view =
        lift.layer(gpu().ctx.Get(), t.with.srv.Get(), t.without.srv.Get());
    CHECK(view);
    const auto bytes = bytes_in(view);
    std::vector<float> out(bytes.size() / 2);
    for (size_t i = 0; i < out.size(); ++i) {
        uint16_t v;
        std::memcpy(&v, &bytes[2 * i], 2);
        out[i] = float(v) / 65535.0f;
    }
    return out;
}

}  // namespace

TEST(interface_lift_gives_the_picture_back) {
    InterfaceLift lift(gpu().device.Get(), shaders());
    for (const bool ten : {true, false}) {
        const Two t = two_pictures(ten);
        const auto layer = layer_of(lift, t);
        const float step = 1.0f / float(t.most);
        float worst = 0;
        int stained = 0, impossible = 0;
        for (int y = 0; y < kHigh; ++y) for (int x = 0; x < kWide; ++x) {
            const float* p = &layer[size_t(y * kWide + x) * 4];
            for (int c = 0; c < 3; ++c) {
                const float under = t.at(t.under, x, y, c), full = t.at(t.full, x, y, c);
                worst = (std::max)(worst, std::abs(under * (1 - p[3]) + p[c] - full));
                impossible += p[c] > p[3] + 1e-4f;      // a colour brighter than white
                // Never thinner than what the pixel asks for.
                const float change = full - under;
                if (std::abs(change) >= 1.6f * step)
                    impossible += p[3] + 1e-4f <
                                  std::abs(change) / (change > 0 ? 1 - under : under);
            }
            if (y / kBand == None) stained += p[0] || p[1] || p[2] || p[3];
        }
        std::printf("    %s bits: at worst %.2f steps off\n", ten ? "ten" : "eight", worst / step);
        CHECK(worst <= 1.51f * step);
        CHECK_MSG(!stained && !impossible, "%d stained, %d impossible", stained, impossible);
    }
}

// White and black text, over a scene that is neither: solid, in their own colour. Half a
// panel: half.
TEST(interface_lift_ink_is_solid) {
    InterfaceLift lift(gpu().device.Get(), shaders());
    for (const bool ten : {true, false}) {
        const Two t = two_pictures(ten);
        const auto layer = layer_of(lift, t);
        int off = 0, seen = 0, thick = 0, halves = 0;
        double half = 0;
        for (int y = kBand; y < 4 * kBand; ++y) for (int x = 0; x < kWide; ++x) {
            const float* p = &layer[size_t(y * kWide + x) * 4];
            bool grey = true;               // room on both sides, in every channel
            for (int c = 0; c < 3; ++c) {
                const float under = t.at(t.under, x, y, c);
                grey = grey && under > 0.05f && under < 0.95f;
            }
            if (!grey) continue;
            ++seen;
            const int band = y / kBand;
            if (band == White) off += p[3] < 0.9999f || p[0] < 0.9999f || p[1] < 0.9999f || p[2] < 0.9999f;
            if (band == Black) off += p[3] < 0.9999f || p[0] > 1e-4f || p[1] > 1e-4f || p[2] > 1e-4f;
            if (band == Half) {
                const float d = std::fabs(p[3] - 0.5f);
                thick += d > 0.1f, half += d, ++halves;
            }
        }
        CHECK_MSG(seen > 1000 && !off, "%d looked at, %d not solid", seen, off);
        // Near a band's end, the next one is in the measure.
        CHECK_MSG(half / halves < 0.035 && thick < halves / 15, "half: off by %.3f, %d of %d by more than 0.1",
                  half / halves, thick, halves);
    }
}

// One step is rounding, and next to white it would be a solid spot; two steps are not.
TEST(interface_lift_ignores_rounding) {
    InterfaceLift lift(gpu().device.Get(), shaders());
    for (const bool ten : {true, false}) for (const int nudge : {1, 2}) {
        const Two t = two_pictures(ten, nudge);
        const auto layer = layer_of(lift, t);
        int stained = 0;
        for (int y = 0; y < kBand; ++y) for (int x = 0; x < kWide; ++x)
            stained += layer[size_t(y * kWide + x) * 4 + 3] != 0;
        CHECK_MSG((stained == 0) == (nudge == 1), "%d steps: %d pixels", nudge, stained);
    }
}

// By the class that lays it: the game's own picture again, to a step of the eight bits
// it is laid in.
TEST(interface_lift_is_what_the_eyes_are_given) {
    InterfaceLift lift(gpu().device.Get(), shaders());
    SideBySide halves(gpu().device.Get(), shaders());
    for (const bool ten : {true, false}) {
        const Two t = two_pictures(ten);
        InterfaceOver over;
        over.layer = lift.layer(gpu().ctx.Get(), t.with.srv.Get(), t.without.srv.Get());
        const auto bytes = bytes_in(halves.laid(gpu().ctx.Get(), t.without.srv.Get(), over));
        float worst = 0;
        for (int y = 0; y < kHigh; ++y) for (int x = 0; x < kWide; ++x) for (int c = 0; c < 3; ++c)
            worst = (std::max)(worst, std::abs(float(bytes[size_t(y * kWide + x) * 4 + size_t(c)]) -
                                               255.0f * t.at(t.full, x, y, c)));
        CHECK_MSG(worst <= 1.51f, "%.2f of 255", worst);
    }
}

// What it costs at the size of a real session. Told, and held to a loose bound: a picture
// at 120 a second has 8.3 ms in all.
TEST(interface_lift_costs_little) {
    constexpr uint32_t w = 5120, h = 2880;
    std::vector<uint32_t> pixels(size_t(w) * h, 0x2FF7FDFFu);
    const auto picture = [&] {
        return make_texture(gpu().device.Get(), w, h, DXGI_FORMAT_R10G10B10A2_UNORM,
                            D3D11_BIND_SHADER_RESOURCE, pixels.data(), w * 4);
    };
    const Texture under = picture();
    for (size_t i = 0; i < pixels.size(); i += 3) pixels[i] = 0xC0000000u;
    const Texture full = picture();
    InterfaceLift lift(gpu().device.Get(), shaders());
    D3D11_QUERY_DESC ask = {D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> done;
    CHECK(SUCCEEDED(gpu().device->CreateQuery(&ask, &done)));
    const auto finish = [&] {
        gpu().ctx->End(done.Get());
        BOOL over = FALSE;
        while (gpu().ctx->GetData(done.Get(), &over, sizeof over, 0) != S_OK || !over) Sleep(0);
    };
    lift.layer(gpu().ctx.Get(), full.srv.Get(), under.srv.Get());
    finish();
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    const int times = use_warp() ? 2 : 40;
    for (int i = 0; i < times; ++i) lift.layer(gpu().ctx.Get(), full.srv.Get(), under.srv.Get());
    finish();
    QueryPerformanceCounter(&b);
    const double each = 1000.0 * double(b.QuadPart - a.QuadPart) / double(f.QuadPart) / times;
    std::printf("    the interface of 5120x2880 takes %.2f ms\n", each);
    CHECK(use_warp() || each < 3.0);
}

TEST(interface_lift_follows_the_pictures_it_is_given) {
    InterfaceLift lift(gpu().device.Get(), shaders());
    const Two t = two_pictures(true);
    CHECK(!lift.layer(gpu().ctx.Get(), nullptr, t.without.srv.Get()));
    CHECK(!lift.layer(gpu().ctx.Get(), t.with.srv.Get(), nullptr));
    const auto other = make_texture(gpu().device.Get(), 64, 32, DXGI_FORMAT_R10G10B10A2_UNORM,
                                    D3D11_BIND_SHADER_RESOURCE);
    CHECK(!lift.layer(gpu().ctx.Get(), t.with.srv.Get(), other.srv.Get()));
    ID3D11ShaderResourceView* const smaller =
        lift.layer(gpu().ctx.Get(), other.srv.Get(), other.srv.Get());
    CHECK(smaller && bytes_in(smaller).size() == size_t(64) * 32 * 8);
    CHECK(layer_of(lift, t).size() == size_t(kWide) * kHigh * 4);
}

// The one that counts: the layer is laid over another place of the scene than the one it
// was taken from, in each eye. Against the truth, for what games really draw; and against
// the least opacity of each pixel alone, which showed the scene through a solid menu.
namespace {

struct Menu {
    static constexpr int W = 1280, H = 720, kBoxW = 400, kBoxH = 210;
    enum Kind { Bare, GreyPanel, DarkPanel, Film, HalfPanel, FaintPanel, WhiteText, GreyText, Kinds };
    static constexpr const char* kNames[Kinds] = {
        "bare scene", "solid grey menu", "solid dark menu", "film", "panel of half",
        "panel of a third", "white text", "grey text"};

    static float hash(int x, int y, int seed) {
        uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + uint32_t(seed) * 2246822519u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return float((h ^ (h >> 16)) & 0xFFFF) / 65535.0f;
    }
    // Large shapes and small ones, as in a scene: each octave half as strong.
    static float scene(int x, int y, int seed) {
        float sum = 0, weight = 0;
        for (int size = 160, i = 0; size >= 5; size /= 2, ++i) {
            const float w = std::pow(0.7f, float(i)), fx = float(x) / float(size), fy = float(y) / float(size);
            const int ix = int(fx), iy = int(fy);
            const float tx = fx - float(ix), ty = fy - float(iy);
            const auto at = [&](int a, int b) { return hash(ix + a, iy + b, seed + 31 * i); };
            sum += w * ((at(0, 0) * (1 - tx) + at(1, 0) * tx) * (1 - ty) +
                        (at(0, 1) * (1 - tx) + at(1, 1) * tx) * ty);
            weight += w;
        }
        return std::clamp((sum / weight - 0.5f) * 2.2f + 0.45f, 0.02f, 0.98f);
    }
    // Strokes three wide, in lines: what a page of text covers.
    static bool letter(int x, int y) {
        return y % 24 < 14 && hash(x / 3, y / 5, 99) > 0.62f && hash(x / 40, y / 24, 7) > 0.2f;
    }
    static Kind kind(int x, int y) {
        const int col = x / (W / 3), row = y / (H / 3), in_x = x % (W / 3), in_y = y % (H / 3);
        if (in_x < 13 || in_x >= 13 + kBoxW || in_y < 15 || in_y >= 15 + kBoxH) return Bare;
        const int k = 1 + row * 3 + col;
        return k < Kinds ? Kind(k) : Bare;
    }
    static Ink ink(int x, int y) {
        const bool text = letter(x, y);
        switch (kind(x, y)) {
        case GreyPanel: return text ? Ink{{0.9f, 0.9f, 0.85f}, 1} : Ink{{0.45f, 0.47f, 0.5f}, 1};
        case DarkPanel: return text ? Ink{{0.8f, 0.8f, 0.8f}, 1} : Ink{{0.12f, 0.13f, 0.15f}, 1};
        case Film: { const float v = scene(x + 3000, y, 5); return {{v, v * 0.9f, v * 0.8f}, 1}; }
        case HalfPanel: return text ? Ink{{0.9f, 0.9f, 0.9f}, 1} : Ink{{0.1f, 0.1f, 0.14f}, 0.5f};
        case FaintPanel: return {{0.05f, 0.05f, 0.05f}, 0.33f};
        case WhiteText: return text ? Ink{{1, 1, 1}, 1} : Ink{};
        case GreyText: return text ? Ink{{0.62f, 0.6f, 0.55f}, 1} : Ink{};
        default: return {};
        }
    }
};

}  // namespace

TEST(interface_lift_holds_over_another_place_of_the_scene) {
    using M = Menu;
    const auto pack = [](const float c[3]) {
        const auto v = [](float f) { return uint32_t(std::lround(std::clamp(f, 0.0f, 1.0f) * 255.0f)); };
        return v(c[0]) | v(c[1]) << 8 | v(c[2]) << 16 | 255u << 24;
    };
    std::vector<uint32_t> under(size_t(M::W) * M::H), full(under.size());
    const float tint[3] = {1.0f, 0.95f, 0.85f};
    for (int y = 0; y < M::H; ++y) for (int x = 0; x < M::W; ++x) {
        const Ink i = M::ink(x, y);
        const float s = M::scene(x, y, 1);
        float a[3], b[3];
        for (int c = 0; c < 3; ++c) {
            a[c] = float(std::lround(s * tint[c] * 255.0f)) / 255.0f;
            b[c] = i.c[c] * i.a + a[c] * (1 - i.a);
        }
        under[size_t(y) * M::W + x] = pack(a), full[size_t(y) * M::W + x] = pack(b);
    }
    const auto texture = [&](const std::vector<uint32_t>& p) {
        return make_texture(gpu().device.Get(), M::W, M::H, DXGI_FORMAT_R8G8B8A8_UNORM,
                            D3D11_BIND_SHADER_RESOURCE, p.data(), M::W * 4);
    };
    const Texture with = texture(full), without = texture(under);
    InterfaceLift lift(gpu().device.Get(), shaders());
    const auto bytes = bytes_in(lift.layer(gpu().ctx.Get(), with.srv.Get(), without.srv.Get()));
    double wrong[M::Kinds] = {}, alone[M::Kinds] = {}, worst[M::Kinds] = {};
    int count[M::Kinds] = {}, seen_through = 0;
    for (int y = 0; y < M::H; ++y) for (int x = 0; x < M::W; ++x) {
        uint16_t p[4];
        std::memcpy(p, &bytes[(size_t(y) * M::W + x) * 8], 8);
        const uint32_t f = full[size_t(y) * M::W + x], u = under[size_t(y) * M::W + x];
        float least = 0, fv[3], uv[3];
        for (int c = 0; c < 3; ++c) {
            fv[c] = float(f >> (8 * c) & 255) / 255.0f, uv[c] = float(u >> (8 * c) & 255) / 255.0f;
            const float change = fv[c] - uv[c];
            if (std::fabs(change) >= 1.5f / 255.0f)
                least = (std::max)(least, std::fabs(change) / (std::max)(change > 0 ? 1 - uv[c] : uv[c], 1e-6f));
        }
        const Ink i = M::ink(x, y);
        const float elsewhere = M::scene(x + 700, y + 300, 2);
        double e = 0, e0 = 0;
        for (int c = 0; c < 3; ++c) {
            const float there = elsewhere * tint[c], truth = i.c[c] * i.a + there * (1 - i.a);
            const float a = float(p[3]) / 65535.0f, a0 = (std::min)(least, 1.0f);
            const float c0 = a0 > 0 ? std::clamp(uv[c] + (fv[c] - uv[c]) / a0, 0.0f, 1.0f) * a0 : 0;
            e += std::fabs(there * (1 - a) + float(p[c]) / 65535.0f - truth) / 3;
            e0 += std::fabs(there * (1 - a0) + c0 - truth) / 3;
        }
        const auto k = M::kind(x, y);
        wrong[k] += e, alone[k] += e0, worst[k] = (std::max)(worst[k], e), ++count[k];
        seen_through += k == M::Bare && p[3];
    }
    for (int k = 0; k < M::Kinds; ++k)
        std::printf("    %-16s off by %.3f (%.3f by the least of each pixel), at worst %.2f\n",
                    M::kNames[k], wrong[k] / count[k], alone[k] / count[k], worst[k]);
    // Between two panels of the scene's very colour, nothing tells it from a hole.
    CHECK_MSG(seen_through < count[M::Bare] / 200, "%d pixels of the bare scene are stained, of %d",
              seen_through, count[M::Bare]);
    for (const int k : {M::GreyPanel, M::DarkPanel, M::Film, M::HalfPanel, M::FaintPanel})
        CHECK_MSG(wrong[k] / count[k] < 0.01, "%s", M::kNames[k]);
    for (const int k : {M::WhiteText, M::GreyText}) CHECK(wrong[k] <= alone[k] * 1.05 + 1e-3 * count[k]);
}
