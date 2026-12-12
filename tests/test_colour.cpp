#include <cmath>
#include <random>

#include "check.h"
#include "core/capture.h"
#include "relief/colour.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

// The same arithmetic in double precision, written from the standards.
double pq_to_nits(double e) {
    const double p = std::pow(e, 1 / 78.84375);
    return 10000 * std::pow((std::max)(p - 0.8359375, 0.0) / (18.8515625 - 18.6875 * p),
                            1 / 0.1593017578125);
}
double nits_to_pq(double n) {
    const double y = std::pow(n / 10000, 0.1593017578125);
    return std::pow((0.8359375 + 18.8515625 * y) / (1 + 18.6875 * y), 78.84375);
}
double bt2390(double nits, double from, double to) {
    const double src = nits_to_pq(from), top = nits_to_pq(to) / src, ks = 1.5 * top - 0.5;
    double e = (std::min)(nits_to_pq(nits) / src, 1.0);
    if (ks < 1 && e > ks) {
        const double t = (e - ks) / (1 - ks);
        e = (2 * t * t * t - 3 * t * t + 1) * ks + (t * t * t - 2 * t * t + t) * (1 - ks) +
            (-2 * t * t * t + 3 * t * t) * top;
    }
    return pq_to_nits(e * src);
}
double encode(double l) {
    return 255 * (l <= 0.0031308 ? 12.92 * l : 1.055 * std::pow(l, 1 / 2.4) - 0.055);
}

struct Rgb10 {
    int r, g, b;
};
Image convert(const std::vector<Rgb10>& codes, uint32_t w, const HdrSettings& s) {
    std::vector<uint32_t> px;
    for (const Rgb10& c : codes) px.push_back(uint32_t(c.r | c.g << 10 | c.b << 20 | 3u << 30));
    const Texture t = make_texture(gpu().device.Get(), w, uint32_t(codes.size() / w),
                                   DXGI_FORMAT_R10G10B10A2_UNORM, D3D11_BIND_SHADER_RESOURCE,
                                   px.data(), w * 4);
    static ColourConverter converter(gpu().device.Get(), shaders());
    ID3D11ShaderResourceView* out =
        converter.to_sdr(gpu().ctx.Get(), t.srv.Get(), ColorSpace::Pq, s, 0);
    ComPtr<ID3D11Resource> r;
    ComPtr<ID3D11Texture2D> tex;
    out->GetResource(&r);
    check(r.As(&tex), "texture");
    return grab(tex.Get());
}

}  // namespace

TEST(colour_hdr10_follows_the_standards) {
    std::mt19937 dice(3);
    std::vector<Rgb10> codes;
    for (int i = 0; i < 64 * 64; ++i)
        codes.push_back({int(dice() % 700), int(dice() % 700), int(dice() % 700)});
    const HdrSettings s{300.0f, 400.0f};
    const Image got = convert(codes, 64, s);
    double worst = 0;
    for (int i = 0; i < int(codes.size()); ++i) {
        const double r = pq_to_nits(codes[i].r / 1023.0), g = pq_to_nits(codes[i].g / 1023.0),
                     b = pq_to_nits(codes[i].b / 1023.0);
        double l[3] = {1.6605 * r - 0.5876 * g - 0.0728 * b, -0.1246 * r + 1.1329 * g - 0.0083 * b,
                       -0.0182 * r - 0.1006 * g + 1.1187 * b};
        for (double& v : l) v = (std::max)(v, 0.0);
        const double most = (std::max)({l[0], l[1], l[2]});
        const double ratio = most > 0 ? bt2390(most, 400, 300) / most : 0;
        for (int c = 0; c < 3; ++c) {
            const double wanted = encode((std::min)(l[c] * ratio / 300, 1.0));
            worst = (std::max)(worst, std::abs(got.at(i % 64, i / 64)[c] - wanted));
        }
    }
    // Half a step of rounding, half a step of spreading.
    CHECK_MSG(worst < 1.15, "%g", worst);
}

TEST(colour_hdr10_greys_stay_grey_and_never_go_back) {
    std::vector<Rgb10> codes;
    for (int i = 0; i < 1024; ++i)
        for (int k = 0; k < 8; ++k) codes.push_back({i, i, i});
    const Image got = convert(codes, 8, {300.0f, 400.0f});
    double before = -1;
    for (int y = 0; y < 1024; ++y) {
        double mean = 0;
        for (int x = 0; x < 8; ++x) {
            const uint8_t* p = got.at(x, y);
            CHECK(std::abs(p[0] - p[1]) <= 1 && std::abs(p[1] - p[2]) <= 1);
            mean += p[1] / 8.0;
        }
        CHECK_MSG(mean >= before - 1.0, "%g after %g at %d", mean, before, y);
        before = mean;
    }
    const auto at = [&](double nits) { return got.at(0, int(std::lround(1023 * nits_to_pq(nits))))[1]; };
    CHECK(at(0) == 0 && at(400) >= 254 && at(10000) >= 254);
    CHECK_MSG(at(300) > 235 && at(300) < 252, "%d", at(300));    // white, with room above
    CHECK_MSG(std::abs(at(60) - encode(0.2)) <= 1.5, "%d", at(60));   // untouched below
}

TEST(colour_ordinary_pictures_are_left_alone) {
    const uint32_t px[4] = {1, 2, 3, 4};
    const Texture t = make_texture(gpu().device.Get(), 2, 2, DXGI_FORMAT_R8G8B8A8_UNORM,
                                   D3D11_BIND_SHADER_RESOURCE, px, 8);
    ColourConverter converter(gpu().device.Get(), shaders());
    CHECK(converter.to_sdr(gpu().ctx.Get(), t.srv.Get(), ColorSpace::Sdr, {}, 0) == t.srv.Get());
}

TEST(colour_hdr_capture_keeps_its_ten_bits) {
    FrameData f;
    f.width = f.depth_width = 4;
    f.height = f.depth_height = 2;
    f.color_space = ColorSpace::Pq;
    for (int i = 0; i < 32; ++i) f.rgba.push_back(uint8_t(i * 41));
    f.clean = f.rgba;
    f.clean[3] ^= 0x15;
    f.depth.assign(8, 0.25f);
    f.layer = f.rgba;
    f.layer[7] ^= 0x2A;
    const FrameTextures t = upload_frame(gpu().device.Get(), f);
    FrameData g;
    std::string err;
    CHECK_MSG(capture_frame(gpu().device.Get(), gpu().ctx.Get(), t.color.srv.Get(),
                            t.depth.srv.Get(), t.clean.srv.Get(), t.layer.srv.Get(), {true}, ColorSpace::Pq, g, err),
              "%s", err.c_str());
    CHECK(g.rgba == f.rgba && g.clean == f.clean && g.color_space == ColorSpace::Pq);
    const auto path = std::filesystem::temp_directory_path() / "sj3d_test_hdr.sj3d";
    FrameData back;
    CHECK(save_frame(path, g, err) && load_frame(path, back, err));
    CHECK(back.layer == f.layer);
    CHECK(back.rgba == f.rgba && back.clean == f.clean && back.color_space == ColorSpace::Pq);
    std::filesystem::remove(path);
}
