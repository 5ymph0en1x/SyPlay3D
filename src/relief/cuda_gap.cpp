#include "relief/cuda_gap.h"

#include <algorithm>
#include <cmath>
#include <cuda_runtime_api.h>
#include <cuda_d3d11_interop.h>

namespace sj3d {
cudaError_t refine_gaps(void* data, int width, int height, int reach, cudaStream_t stream);

namespace {
void require_cuda(cudaError_t code, const char* action) {
    if (code != cudaSuccess)
        throw GpuError(std::string(action) + ": " + cudaGetErrorString(code));
}

// The engine may follow the game to another adapter. Do not select GPU 0
// implicitly, or leave this thread on a different device for another client.
struct DeviceScope {
    int previous = 0;
    bool changed = false;
    explicit DeviceScope(int id) {
        require_cuda(cudaGetDevice(&previous), "current CUDA device");
        changed = id != previous;
        if (changed) require_cuda(cudaSetDevice(id), "CUDA adapter");
    }
    ~DeviceScope() { if (changed) cudaSetDevice(previous); }
};
}  // namespace

struct CudaGap::Impl {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11ComputeShader> gather, composite;
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11UnorderedAccessView> uav;
    ComPtr<ID3D11ShaderResourceView> srv;
    int ordinal = -1;
    cudaStream_t stream = nullptr;
    cudaGraphicsResource_t resource = nullptr;
    unsigned capacity = 0;

    Impl(ID3D11Device* d, const ShaderLibrary& shaders) : device(d) {
        unsigned count = 0;
        require_cuda(cudaD3D11GetDevices(&count, &ordinal, 1, d, cudaD3D11DeviceListAll),
                     "D3D11/CUDA adapter");
        if (count != 1) throw GpuError("CUDA requires one matching adapter");
        DeviceScope scope(ordinal);
        gather = shaders.compute(d, "cuda_gap.hlsl", "Gather");
        composite = shaders.compute(d, "cuda_gap.hlsl", "Composite");
        require_cuda(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking), "CUDA stream");
    }
    ~Impl() {
        int previous = -1;
        if (cudaGetDevice(&previous) != cudaSuccess) return;
        if (previous != ordinal && cudaSetDevice(ordinal) != cudaSuccess) return;
        if (resource) cudaGraphicsUnregisterResource(resource);
        if (stream) cudaStreamDestroy(stream);
        if (previous != ordinal) cudaSetDevice(previous);
    }

    void reserve(unsigned pixels) {
        if (pixels <= capacity) return;
        if (resource) {
            require_cuda(cudaGraphicsUnregisterResource(resource), "unregister CUDA workspace");
            resource = nullptr;
        }
        capacity = 0;
        uav.Reset();
        srv.Reset();
        buffer.Reset();
        constexpr UINT bind = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        D3D11_BUFFER_DESC desc{pixels * 16u, D3D11_USAGE_DEFAULT, bind, 0,
                               D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, 8};
        check(device->CreateBuffer(&desc, nullptr, &buffer), "CUDA stereo workspace");
        check(device->CreateShaderResourceView(buffer.Get(), nullptr, &srv), "CUDA stereo SRV");
        check(device->CreateUnorderedAccessView(buffer.Get(), nullptr, &uav), "CUDA stereo UAV");
        require_cuda(cudaGraphicsD3D11RegisterResource(&resource, buffer.Get(),
                                                       cudaGraphicsRegisterFlagsNone),
                     "register CUDA workspace");
        capacity = pixels;
    }
};

CudaGap::CudaGap(ID3D11Device* d, const ShaderLibrary& shaders)
    : impl_(std::make_unique<Impl>(d, shaders)) {}
CudaGap::~CudaGap() = default;

void CudaGap::process(ID3D11DeviceContext* ctx, const ReliefRenderer& eyes,
                      const ReliefSettings& settings, ID3D11ShaderResourceView* mask) {
    if (!settings.two_layers || settings.fixed_point || settings.economy ||
        !(settings.relief > 0) || !eyes.disparity().tex) return;
    auto& p = *impl_;
    D3D11_TEXTURE2D_DESC desc{};
    eyes.disparity().tex->GetDesc(&desc);
    const unsigned w = desc.Width, h = desc.Height;
    if (uint64_t(w) * h > UINT_MAX / 16u)
        throw GpuError("CUDA stereo workspace too large");
    if (mask) {
        ComPtr<ID3D11Resource> r;
        ComPtr<ID3D11Texture2D> t;
        mask->GetResource(&r);
        if (FAILED(r.As(&t))) return;
        D3D11_TEXTURE2D_DESC m{};
        t->GetDesc(&m);
        if (m.Width != w || m.Height != h) return;
    }
    DeviceScope device(p.ordinal);
    p.reserve(w * h);
    const UINT gx = (w + 15) / 16, gy = (h + 7) / 8;
    ID3D11ShaderResourceView* in[] = {eyes.own_layer().srv.Get(), eyes.disparity().srv.Get(),
        eyes.info().srv.Get(), eyes.held().srv.Get(), eyes.eye(0).srv.Get(), eyes.eye(1).srv.Get(), mask};
    ctx->ClearState();
    ctx->CSSetShader(p.gather.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 7, in);
    ctx->CSSetUnorderedAccessViews(0, 1, p.uav.GetAddressOf(), nullptr);
    ctx->Dispatch(gx, gy, 1);
    ctx->ClearState();

    require_cuda(cudaGraphicsMapResources(1, &p.resource, p.stream), "map CUDA workspace");
    void* data = nullptr;
    size_t bytes = 0;
    auto result = cudaGraphicsResourceGetMappedPointer(&data, &bytes, p.resource);
    if (result == cudaSuccess && bytes < size_t(w) * h * 16) result = cudaErrorInvalidValue;
    if (result == cudaSuccess) {
        const float strength = std::min(.06f, std::max(settings.relief, settings.hard));
        result = refine_gaps(data, int(w), int(h), int(std::ceil(.5f * strength * w)) + 2, p.stream);
    }
    const auto release = cudaGraphicsUnmapResources(1, &p.resource, p.stream);
    require_cuda(result, "CUDA stereo refinement");
    require_cuda(release, "return stereo workspace to D3D11");

    ID3D11UnorderedAccessView* out[] = {eyes.eye(0).uav.Get(), eyes.eye(1).uav.Get()};
    ctx->CSSetShader(p.composite.Get(), nullptr, 0);
    ctx->CSSetShaderResources(0, 1, p.srv.GetAddressOf());
    ctx->CSSetUnorderedAccessViews(0, 2, out, nullptr);
    ctx->Dispatch(gx, gy, 1);
    ctx->ClearState();
}
}  // namespace sj3d
