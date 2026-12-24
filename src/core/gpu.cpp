#include "core/gpu.h"

#include <d3dcompiler.h>
#include <wincodec.h>

#include <cstdio>
#include <cstring>
#include <fstream>

namespace sj3d {
namespace hud_programs {
struct HudProgram { const char* entry; const unsigned char* bytes; size_t length; };
#include "hud_programs.inc"

template<size_t N>
bool same(const std::filesystem::path& file,const unsigned char (&bytes)[N]) {
    std::ifstream in(file,std::ios::binary|std::ios::ate);
    if (!in || in.tellg()!=std::streamoff(N)) return false;
    std::string data(N,'\0');
    return in.seekg(0).read(data.data(),N) && !std::memcmp(data.data(),bytes,N);
}
} // namespace hud_programs

void check(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return;
    char text[256];
    std::snprintf(text, sizeof text, "%s failed (0x%08lX)", what,
                  static_cast<unsigned long>(hr));
    throw GpuError(text);
}

Gpu make_gpu(bool warp, const LUID* adapter) {
    ComPtr<IDXGIAdapter> picked;
    if (!warp && adapter) {
        ComPtr<IDXGIFactory4> factory;
        check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        check(factory->EnumAdapterByLuid(*adapter, IID_PPV_ARGS(&picked)),
              "EnumAdapterByLuid");
    }
    const D3D_DRIVER_TYPE type = warp    ? D3D_DRIVER_TYPE_WARP
                                 : picked ? D3D_DRIVER_TYPE_UNKNOWN
                                          : D3D_DRIVER_TYPE_HARDWARE;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1,
                                        D3D_FEATURE_LEVEL_11_0};
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(picked.Get(), type, nullptr,
                            D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2,
                            D3D11_SDK_VERSION, &device, nullptr, &ctx),
          "D3D11CreateDevice");
    Gpu gpu;
    gpu.warp = warp;
    check(device.As(&gpu.device), "ID3D11Device5");
    check(ctx.As(&gpu.ctx), "ID3D11DeviceContext4");
    return gpu;
}

int go_before_the_game(ID3D11Device* device) {
    constexpr INT kAbsolute = 0x40000000;   // the number is the priority itself, not -7 to 7 around the program's
    constexpr UINT kIntel = 0x8086;         // not tried there; OBS Studio leaves these cards alone too
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&dxgi)))) return 0;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC card = {};
    const bool known = SUCCEEDED(dxgi->GetAdapter(&adapter)) && SUCCEEDED(adapter->GetDesc(&card));
    if (known && card.VendorId != kIntel && SUCCEEDED(dxgi->SetGPUThreadPriority(kAbsolute | kBeforeTheGame)))
        return kBeforeTheGame;
    for (int priority = 7; priority > 0; --priority)
        if (SUCCEEDED(dxgi->SetGPUThreadPriority(priority))) return priority;
    return 0;
}

ShaderLibrary::ShaderLibrary(std::filesystem::path dir) : dir_(std::move(dir)) {}

ComPtr<ID3DBlob> ShaderLibrary::compile(const char* file, const char* entry,
                                        const char* target) const {
    ComPtr<ID3DBlob> code, messages;
    const std::filesystem::path path = dir_ / file;
    const HRESULT hr = D3DCompileFromFile(
        path.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry, target,
        D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3 |
            D3DCOMPILE_WARNINGS_ARE_ERRORS,
        0, &code, &messages);
    if (FAILED(hr)) {
        std::string text = std::string(file) + ":" + entry + ": ";
        text += messages ? static_cast<const char*>(messages->GetBufferPointer())
                         : "cannot be read";
        throw GpuError(text);
    }
    return code;
}

ComPtr<ID3D11ComputeShader> ShaderLibrary::compute(ID3D11Device* device,
                                                   const char* file,
                                                   const char* entry) const {
    ComPtr<ID3D11ComputeShader> shader;
    if (!std::strcmp(file,"embedded_hud.hlsl") &&
        hud_programs::same(dir_/file,hud_programs::embedded_hud) &&
        hud_programs::same(dir_/"guide.hlsl",hud_programs::guide)) {
        for (const auto& p:hud_programs::programs) if (!std::strcmp(p.entry,entry)) {
            check(device->CreateComputeShader(p.bytes,p.length,nullptr,&shader),entry);
            return shader;
        }
    }
    const auto code = compile(file, entry, "cs_5_0");
    check(device->CreateComputeShader(code->GetBufferPointer(),
                                      code->GetBufferSize(), nullptr, &shader),
          entry);
    return shader;
}

ComPtr<ID3D11VertexShader> ShaderLibrary::vertex(ID3D11Device* device,
                                                 const char* file,
                                                 const char* entry) const {
    const auto code = compile(file, entry, "vs_5_0");
    ComPtr<ID3D11VertexShader> shader;
    check(device->CreateVertexShader(code->GetBufferPointer(),
                                     code->GetBufferSize(), nullptr, &shader),
          entry);
    return shader;
}

ComPtr<ID3D11PixelShader> ShaderLibrary::pixel(ID3D11Device* device,
                                               const char* file,
                                               const char* entry) const {
    const auto code = compile(file, entry, "ps_5_0");
    ComPtr<ID3D11PixelShader> shader;
    check(device->CreatePixelShader(code->GetBufferPointer(),
                                    code->GetBufferSize(), nullptr, &shader),
          entry);
    return shader;
}

std::filesystem::file_time_type ShaderLibrary::stamp() const {
    std::filesystem::file_time_type latest{};
    std::error_code ignored;
    for (const auto& entry : std::filesystem::directory_iterator(dir_, ignored)) {
        if (entry.path().extension() != L".hlsl") continue;
        const auto written = entry.last_write_time(ignored);
        if (!ignored && written > latest) latest = written;
    }
    return latest;
}

Texture make_texture(ID3D11Device* device, uint32_t width, uint32_t height,
                     DXGI_FORMAT format, UINT bind, const void* pixels,
                     uint32_t row_bytes) {
    D3D11_TEXTURE2D_DESC desc = {};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_DEFAULT;
    desc.BindFlags = bind;
    D3D11_SUBRESOURCE_DATA data = {pixels, row_bytes, 0};
    Texture t;
    check(device->CreateTexture2D(&desc, pixels ? &data : nullptr, &t.tex),
          "CreateTexture2D");
    if (bind & D3D11_BIND_SHADER_RESOURCE)
        check(device->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv),
              "CreateShaderResourceView");
    if (bind & D3D11_BIND_UNORDERED_ACCESS)
        check(device->CreateUnorderedAccessView(t.tex.Get(), nullptr, &t.uav),
              "CreateUnorderedAccessView");
    if (bind & D3D11_BIND_RENDER_TARGET)
        check(device->CreateRenderTargetView(t.tex.Get(), nullptr, &t.rtv),
              "CreateRenderTargetView");
    return t;
}

uint32_t bytes_per_pixel(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
        case DXGI_FORMAT_R16G16B16A16_UNORM:
        case DXGI_FORMAT_R32G32_FLOAT:
            return 8;
        case DXGI_FORMAT_R8_UINT:
        case DXGI_FORMAT_R8_UNORM:
            return 1;
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R16G16_SINT:
        case DXGI_FORMAT_R32_FLOAT:
            return 4;
        default:
            throw GpuError("bytes_per_pixel: format not handled");
    }
}

std::vector<uint8_t> read_back(ID3D11Device* device, ID3D11DeviceContext* ctx,
                               ID3D11Texture2D* texture) {
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    check(device->CreateTexture2D(&desc, nullptr, &staging), "staging texture");
    ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture, 0, nullptr);
    D3D11_MAPPED_SUBRESOURCE map;
    check(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "Map");
    const size_t row = size_t(desc.Width) * bytes_per_pixel(desc.Format);
    std::vector<uint8_t> out(row * desc.Height);
    for (uint32_t y = 0; y < desc.Height; ++y)
        std::memcpy(out.data() + y * row,
                    static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch,
                    row);
    ctx->Unmap(staging.Get(), 0);
    return out;
}

void save_png(const std::filesystem::path& path, uint32_t width,
              uint32_t height, const uint8_t* rgba) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    struct Leave {
        bool on;
        ~Leave() { if (on) CoUninitialize(); }
    } leave{SUCCEEDED(init)};
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                           IID_PPV_ARGS(&factory)),
          "WIC factory");
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    check(factory->CreateStream(&stream), "WIC stream");
    check(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "PNG file");
    check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder),
          "PNG encoder");
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "PNG encoder");
    check(encoder->CreateNewFrame(&frame, nullptr), "PNG frame");
    check(frame->Initialize(nullptr), "PNG frame");
    check(frame->SetSize(width, height), "PNG size");
    // Opaque on purpose: the engine keeps a provenance mask in alpha.
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    check(frame->SetPixelFormat(&format), "PNG format");
    std::vector<uint8_t> bgr(size_t(width) * height * 3);
    for (size_t i = 0; i < size_t(width) * height; ++i) {
        bgr[3 * i + 0] = rgba[4 * i + 2];
        bgr[3 * i + 1] = rgba[4 * i + 1];
        bgr[3 * i + 2] = rgba[4 * i + 0];
    }
    check(frame->WritePixels(height, width * 3, static_cast<UINT>(bgr.size()),
                             bgr.data()),
          "PNG pixels");
    check(frame->Commit(), "PNG frame");
    check(encoder->Commit(), "PNG file");
}

}  // namespace sj3d
