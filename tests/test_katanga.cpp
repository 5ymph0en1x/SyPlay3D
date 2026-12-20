#include "apps/katanga_output.h"
#include "check.h"
#include "child.h"
#include "relief_for_tests.h"

using namespace sj3d;
using namespace sj3d::test;

namespace {

// Model an independent 64-bit consumer. It knows only the public mapping
// name, handle size and stereo packing, and opens its own D3D11 device.
struct Reader {
    HANDLE mapping = nullptr;
    const volatile UINT64* slot = nullptr;

    explicit Reader(const std::wstring& suffix) {
        mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, (L"Local\\KatangaMappedFile" + suffix).c_str());
        if (mapping)
            slot = static_cast<const UINT64*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 8));
    }
    ~Reader() {
        if (slot) UnmapViewOfFile(const_cast<const UINT64*>(slot));
        if (mapping) CloseHandle(mapping);
    }

    bool sees(const Gpu& g, UINT w, UINT h, bool swapped) const {
        const auto value = slot ? *slot : 0;
        if (!value || value >> 32) return false;
        ComPtr<ID3D11Texture2D> texture;
        if (FAILED(g.device->OpenSharedResource(reinterpret_cast<HANDLE>(value),
                                                IID_PPV_ARGS(&texture)))) return false;
        D3D11_TEXTURE2D_DESC d{};
        texture->GetDesc(&d);
        if (d.Width != w * 2 || d.Height != h || d.Format != DXGI_FORMAT_B8G8R8A8_UNORM ||
            d.MiscFlags != D3D11_RESOURCE_MISC_SHARED || d.ArraySize != 1 || d.MipLevels != 1 ||
            d.SampleDesc.Count != 1 || !(d.BindFlags & D3D11_BIND_SHADER_RESOURCE)) return false;
        const auto pixels = read_back(g.device.Get(), g.ctx.Get(), texture.Get());
        for (UINT y = 0; y < h; ++y)
            for (UINT x = 0; x < w * 2; ++x) {
                const bool right = (x >= w) != swapped;
                const auto* p = pixels.data() + (size_t(y) * w * 2 + x) * 4;
                if (p[0] != (right ? 197 : 37) || p[1] != (y & 255) ||
                    p[2] != ((x % w) & 255) || p[3] != 255)
                    return false;
            }
        return true;
    }
};

Texture eye(UINT w, UINT h, bool right) {
    std::vector<uint32_t> pixels(w * h);
    for (UINT y = 0; y < h; ++y)
        for (UINT x = 0; x < w; ++x)
            pixels[y * w + x] = ((right ? 197u : 37u) << 16) | ((y & 255) << 8) | (x & 255);
    ComPtr<ID3D11ShaderResourceView> linear;
    auto texture = make_eye(gpu().device.Get(), w, h, linear);
    gpu().ctx->UpdateSubresource(texture.tex.Get(), 0, nullptr, pixels.data(), w * 4, 0);
    return texture;
}

}  // namespace

int sj3d::test::child_katanga_reader(const std::wstring& suffix) try {
    return Reader(suffix).sees(gpu(), 2560, 1440, false) ? 0 : 1;
} catch (...) {
    return 2;
}

TEST(katanga_cross_process_full_sbs) {
    const auto suffix = L".test." + std::to_wstring(GetCurrentProcessId());
    KatangaOutput output(gpu().ctx.Get(), shaders(), suffix);
    output.update(eye(2560, 1440, false), eye(2560, 1440, true));
    Child consumer(L"katanga_reader", suffix);
    CHECK(consumer.succeeded());
}

TEST(katanga_resize_reuse_disconnect_and_busy_channel) {
    const auto suffix = L".resize." + std::to_wstring(GetCurrentProcessId());
    const auto other = new_gpu();
    auto output = std::make_unique<KatangaOutput>(gpu().ctx.Get(), shaders(), suffix);
    Reader reader(suffix);
    if (!reader.slot) throw GpuError("reader could not map the slot");
    CHECK(*reader.slot == 0);
    const HANDLE ready = OpenEventW(SYNCHRONIZE, FALSE, (L"Local\\KatangaFrameReady" + suffix).c_str());
    CHECK(ready != nullptr);
    const Texture left = eye(120, 45, false), right = eye(120, 45, true);
    output->update(left, right);
    CHECK(WaitForSingleObject(ready, 0) == WAIT_OBJECT_0);
    const auto first = *reader.slot;
    CHECK(reader.sees(other, 120, 45, false));
    try {
        KatangaOutput duplicate(gpu().ctx.Get(), shaders(), suffix);
        CHECK(false);
    } catch (const KatangaError&) {}
    output->update(right, left);
    CHECK(WaitForSingleObject(ready, 2000) == WAIT_OBJECT_0);
    CHECK(*reader.slot == first && reader.sees(other, 120, 45, true));
    if (ready) CloseHandle(ready);
    const Texture smaller = eye(63, 24, false);
    try {
        output->update(smaller, right);
        CHECK(false);
    } catch (const KatangaError&) {}
    CHECK(*reader.slot == first);
    output->update(smaller, eye(63, 24, true));
    CHECK(*reader.slot != first && reader.sees(other, 63, 24, false));
    output->disconnect();
    CHECK(*reader.slot == 0 && !output->pair());
    output->update(left, right);
    CHECK(reader.sees(other, 120, 45, false));
    output.reset();
    CHECK(*reader.slot == 0);
}
