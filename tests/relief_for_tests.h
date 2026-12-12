// Pictures in, eyes out, for the tests.
#pragma once

#include <cstdlib>
#include <cstring>

#include "gpu_for_tests.h"
#include "relief/relief.h"

namespace sj3d::test {

inline ShaderLibrary& shaders() {
    static ShaderLibrary lib;
    return lib;
}

struct Image {
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> px;
    const uint8_t* at(int x, int y) const { return &px[(size_t(y) * w + x) * 4]; }
};

inline Image grab(ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    return {desc.Width, desc.Height,
            read_back(gpu().device.Get(), gpu().ctx.Get(), texture)};
}

inline std::vector<float> grab_floats(ID3D11Texture2D* texture) {
    const auto bytes = read_back(gpu().device.Get(), gpu().ctx.Get(), texture);
    std::vector<float> out(bytes.size() / 4);
    std::memcpy(out.data(), bytes.data(), bytes.size());
    return out;
}

inline int worst(const Image& a, const Image& b) {
    int most = 0;
    for (size_t i = 0; i < a.px.size(); ++i)
        if (i % 4 != 3) most = (std::max)(most, std::abs(a.px[i] - b.px[i]));
    return most;
}

struct Rendered {
    Image left, right;
    std::vector<float> disparity;
    std::vector<uint8_t> info;
};

inline Rendered run(ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* depth,
             const DepthLayout& layout, const ReliefSettings& s) {
    static ReliefRenderer relief(gpu().device.Get(), shaders());
    relief.render(gpu().ctx.Get(), color, depth, layout, s);
    return {grab(relief.eye(0).tex.Get()), grab(relief.eye(1).tex.Get()),
            grab_floats(relief.disparity().tex.Get()),
            read_back(gpu().device.Get(), gpu().ctx.Get(), relief.info().tex.Get())};
}

}  // namespace sj3d::test
