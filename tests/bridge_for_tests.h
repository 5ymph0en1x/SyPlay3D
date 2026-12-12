// A game's end and an engine's end of the bridge, for the tests.
#pragma once

#include <algorithm>
#include <cstring>

#include "bridge/consumer.h"
#include "bridge/producer.h"
#include "check.h"
#include "gpu_for_tests.h"

namespace sj3d::test {

struct Picture {
    Texture color, depth;
    std::vector<uint8_t> rgba;
    std::vector<float> z;
};

inline Picture picture(Gpu& gpu, uint32_t w, uint32_t h, uint8_t seed) {
    Picture p;
    p.rgba.resize(size_t(w) * h * 4);
    p.z.resize(size_t(w) * h);
    for (size_t i = 0; i < p.rgba.size(); ++i) p.rgba[i] = uint8_t(i * 7 + seed);
    for (size_t i = 0; i < p.z.size(); ++i)
        p.z[i] = float((i * 31 + seed) % 9973) / 9973.0f;
    p.color = make_texture(gpu.device.Get(), w, h, DXGI_FORMAT_R8G8B8A8_UNORM,
                           D3D11_BIND_SHADER_RESOURCE, p.rgba.data(), w * 4);
    p.depth = make_texture(gpu.device.Get(), w, h, DXGI_FORMAT_R32_FLOAT,
                           D3D11_BIND_SHADER_RESOURCE, p.z.data(), w * 4);
    return p;
}

inline std::vector<uint8_t> bytes_of(Gpu& gpu, ID3D11ShaderResourceView* view) {
    ComPtr<ID3D11Resource> resource;
    view->GetResource(&resource);
    ComPtr<ID3D11Texture2D> texture;
    check(resource.As(&texture), "texture");
    return read_back(gpu.device.Get(), gpu.ctx.Get(), texture.Get());
}

// Whatever way a frame holds its views.
inline ID3D11ShaderResourceView* raw(ID3D11ShaderResourceView* v) { return v; }
inline ID3D11ShaderResourceView* raw(const ComPtr<ID3D11ShaderResourceView>& v) {
    return v.Get();
}

inline bool same(Gpu& gpu, const BridgeFrame& f, const Picture& p) {
    const auto color = bytes_of(gpu, raw(f.color));
    const auto depth = bytes_of(gpu, raw(f.depth));
    return color == p.rgba && depth.size() == p.z.size() * 4 &&
           std::memcmp(depth.data(), p.z.data(), depth.size()) == 0;
}

struct Pair {
    Gpu game = new_gpu(), engine = new_gpu();
    BridgeProducer producer;
    BridgeConsumer consumer;
    std::string err;

    explicit Pair(const wchar_t* name) {
        if (!producer.open(game.device.Get(), name, err)) throw GpuError(err);
        if (!consumer.connect(engine.device.Get(), name, err)) throw GpuError(err);
    }
    Publish send(const Picture& p, uint64_t id) {
        return producer.publish(game.ctx.Get(), p.color.tex.Get(), p.depth.srv.Get(),
                                {id, int64_t(id) * 10, (id & 1) != 0});
    }
};

// Publishes until the bridge takes it: a size that has just changed is not
// followed at once.
inline Publish send_settled(Pair& b, const Picture& p, uint64_t id) {
    Publish result = Publish::Busy;
    for (int i = 0; i < 200 && result != Publish::Done; ++i) {
        result = b.send(p, id);
        if (result != Publish::Done) Sleep(10);
    }
    return result;
}

constexpr uint32_t kWait = 2000;

// Until the card has done everything it was asked so far: from here on, the
// newest picture is a finished one.
// (A fence, not an event query: a query was seen done before the fence signalled
// ahead of it.)
inline void finish(Gpu& gpu) {
    ComPtr<ID3D11Fence> fence;
    check(gpu.device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)),
          "fence");
    gpu.ctx->Signal(fence.Get(), 1);
    gpu.ctx->Flush();
    while (fence->GetCompletedValue() < 1) Sleep(0);
}

// Holds the game's card back: picture `id` is made only once `reach(id)` was
// called, whatever the game's processor published meanwhile.
struct LateCard {
    ComPtr<ID3D11Fence> gate, opener, done;
    explicit LateCard(Pair& b) {
        HANDLE shared = nullptr;
        check(b.game.device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&done)),
              "fence");
        check(b.game.device->CreateFence(0, D3D11_FENCE_FLAG_SHARED, IID_PPV_ARGS(&gate)),
              "gate");
        check(gate->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &shared), "gate");
        check(b.engine.device->OpenSharedFence(shared, IID_PPV_ARGS(&opener)), "gate");
        CloseHandle(shared);
    }
    Publish send(Pair& b, const Picture& p, uint64_t id) {
        b.game.ctx->Wait(gate.Get(), id);
        const Publish result = b.send(p, id);
        CHECK(result != Publish::Failed);
        b.game.ctx->Signal(done.Get(), id);
        b.game.ctx->Flush();
        return result;
    }
    void reach(Pair& b, uint64_t id) {
        b.engine.ctx->Signal(opener.Get(), id);
        b.engine.ctx->Flush();
    }
    void wait(uint64_t id) {
        while (done->GetCompletedValue() < id) Sleep(0);
    }
};

}  // namespace sj3d::test
