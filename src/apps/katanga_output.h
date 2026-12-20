#pragma once

#include "core/gpu.h"

#include <memory>

namespace sj3d {

struct KatangaError : GpuError { using GpuError::GpuError; };

// One full-resolution pair for external readers on the same adapter. The
// optional suffix isolates the native tests from other desktop applications.
class KatangaOutput {
public:
    KatangaOutput(ID3D11DeviceContext3* ctx, const ShaderLibrary& shaders,
                  const std::wstring& suffix = {});
    ~KatangaOutput();
    KatangaOutput(const KatangaOutput&) = delete;
    KatangaOutput& operator=(const KatangaOutput&) = delete;

    // Both eyes are encoded RGBA8, with their ordinary UNORM views.
    void update(const Texture& left, const Texture& right);
    void disconnect() noexcept;
    ID3D11Texture2D* pair() const { return pair_.tex.Get(); }

private:
    struct Channel;
    std::unique_ptr<Channel> channel_;
    ComPtr<ID3D11DeviceContext3> ctx_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    Texture pair_;
    UINT width_ = 0, height_ = 0;
};

}  // namespace sj3d
