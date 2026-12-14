#pragma once

#include "core/gpu.h"
#include <memory>

namespace sj3d {

// NVIDIA Optical Flow API 5.0. All buffers stay on the renderer's D3D11
// device. The device driver supplies the runtime, never the game directory.
class NvidiaFlow {
public:
    static void check_adapter(ID3D11Device* device);
    NvidiaFlow(ID3D11Device* device, ID3D11DeviceContext* ctx, UINT width, UINT height);
    ~NvidiaFlow();
    ID3D11UnorderedAccessView* input(unsigned i) const;
    ID3D11ShaderResourceView* vectors(unsigned i) const;
    void execute();
private:
    struct Session;
    std::unique_ptr<Session> session_;
};

}  // namespace sj3d
