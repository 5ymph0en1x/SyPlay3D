#include "apps/katanga_output.h"

namespace sj3d {
namespace {

struct Close {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
struct Unmap {
    void operator()(LONG64* address) const { UnmapViewOfFile(address); }
};
using Handle = std::unique_ptr<void, Close>;

// Katanga's mutex protects setup only. Readers such as VRScreenCap poll
// the mapping directly, so the handle must also change in one atomic store.
struct SetupLock {
    HANDLE mutex;
    explicit SetupLock(HANDLE h) : mutex(h) {
        const DWORD status = WaitForSingleObject(h, 250);
        if (status != WAIT_OBJECT_0 && status != WAIT_ABANDONED)
            throw KatangaError("Katanga setup busy");
    }
    ~SetupLock() { ReleaseMutex(mutex); }
};

Texture make_pair_target(ID3D11Device* device, UINT width, UINT height) {
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width;
    d.Height = height;
    d.ArraySize = d.MipLevels = d.SampleDesc.Count = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED;
    Texture out;
    check(device->CreateTexture2D(&d, nullptr, &out.tex), "Katanga shared BGRA8 texture");
    check(device->CreateRenderTargetView(out.tex.Get(), nullptr, &out.rtv), "Katanga target");
    return out;
}

}  // namespace

struct KatangaOutput::Channel {
    Handle mutex, mapping, ready;
    std::unique_ptr<LONG64, Unmap> slot;
    LONG64 published = 0;

    explicit Channel(const std::wstring& suffix) {
        mutex.reset(CreateMutexW(nullptr, FALSE, (L"KatangaSetupMutex" + suffix).c_str()));
        if (!mutex) throw KatangaError("Katanga setup mutex unavailable");
        SetupLock lock(mutex.get());
        mapping.reset(CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
            sizeof(LONG64), (L"Local\\KatangaMappedFile" + suffix).c_str()));
        if (!mapping) throw KatangaError("Katanga mapping unavailable");
        slot.reset(static_cast<LONG64*>(MapViewOfFile(mapping.get(), FILE_MAP_READ | FILE_MAP_WRITE,
                                                       0, 0, sizeof(LONG64))));
        if (!slot) throw KatangaError("Katanga mapping cannot hold a 64-bit handle");
        if (InterlockedCompareExchange64(slot.get(), 0, 0) != 0)
            throw KatangaError("Katanga already in use");
        // Optional notification. The legacy reader works without this event.
        ready.reset(CreateEventW(nullptr, FALSE, FALSE, (L"Local\\KatangaFrameReady" + suffix).c_str()));
    }

    void publish(ID3D11Texture2D* texture) {
        ComPtr<IDXGIResource> resource;
        check(texture->QueryInterface(IID_PPV_ARGS(&resource)), "Katanga resource");
        HANDLE shared = nullptr;
        check(resource->GetSharedHandle(&shared), "Katanga KMT handle");
        // Legacy KMT value, owned by the texture. Never call CloseHandle on it.
        const LONG64 next = static_cast<UINT>(reinterpret_cast<UINT_PTR>(shared));
        if (!next) throw KatangaError("Katanga returned an empty handle");
        SetupLock lock(mutex.get());
        if (InterlockedCompareExchange64(slot.get(), next, published) != published)
            throw KatangaError("Katanga publisher changed");
        published = next;
    }

    void clear() noexcept {
        if (!published) return;
        const DWORD status = WaitForSingleObject(mutex.get(), 250);
        InterlockedCompareExchange64(slot.get(), 0, published);
        published = 0;
        if (status == WAIT_OBJECT_0 || status == WAIT_ABANDONED) ReleaseMutex(mutex.get());
    }
};

KatangaOutput::KatangaOutput(ID3D11DeviceContext3* ctx, const ShaderLibrary& shaders,
                             const std::wstring& suffix)
    : channel_(std::make_unique<Channel>(suffix)), ctx_(ctx) {
    ctx_->GetDevice(&device_);
    vs_ = shaders.vertex(device_.Get(), "pack.hlsl", "VS");
    ps_ = shaders.pixel(device_.Get(), "pack.hlsl", "PS_Katanga");
}

KatangaOutput::~KatangaOutput() { disconnect(); }

void KatangaOutput::disconnect() noexcept {
    channel_->clear();
    pair_ = {};
    width_ = height_ = 0;
}

void KatangaOutput::update(const Texture& left, const Texture& right) try {
    D3D11_TEXTURE2D_DESC a{}, b{};
    left.tex->GetDesc(&a);
    right.tex->GetDesc(&b);
    if (a.Width != b.Width || a.Height != b.Height ||
        a.Width > D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION / 2)
        throw KatangaError("Katanga needs two equal eyes up to 8192 pixels wide");
    const UINT width = 2 * a.Width, height = a.Height;
    if (channel_->published && InterlockedCompareExchange64(channel_->slot.get(), 0, 0) != channel_->published)
        throw KatangaError("Katanga publisher changed");
    // Keep the previous pair alive until the first draw into the replacement
    // has completed. No empty slot or reused KMT value during a resize.
    Texture next;
    if (width != width_ || height != height_)
        next = make_pair_target(device_.Get(), width, height);
    auto& target = next.tex ? next : pair_;
    const D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    ID3D11ShaderResourceView* eyes[] = {left.srv.Get(), right.srv.Get()};
    ctx_->ClearState();
    ctx_->OMSetRenderTargets(1, target.rtv.GetAddressOf(), nullptr);
    ctx_->RSSetViewports(1, &viewport);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_.Get(), nullptr, 0);
    ctx_->PSSetShader(ps_.Get(), nullptr, 0);
    ctx_->PSSetShaderResources(0, 2, eyes);
    ctx_->Draw(3, 0);
    ctx_->ClearState();
    if (next.tex) {
        // A polling reader can open the slot immediately, even before it
        // listens for notifications. Wait once per new texture, never per frame.
        Handle first(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        if (!first) throw KatangaError("Katanga completion event unavailable");
        ctx_->Flush1(D3D11_CONTEXT_TYPE_ALL, first.get());
        if (WaitForSingleObject(first.get(), 2000) != WAIT_OBJECT_0)
            throw KatangaError("Katanga first pair timed out");
        channel_->publish(next.tex.Get());
        pair_ = std::move(next);
        width_ = width;
        height_ = height;
        if (channel_->ready) SetEvent(channel_->ready.get());
    } else {
        // The driver signals the optional event when the draw completes.
        ctx_->Flush1(D3D11_CONTEXT_TYPE_ALL, channel_->ready.get());
    }
} catch (const GpuError& e) {
    throw KatangaError(e.what());
}

}  // namespace sj3d
