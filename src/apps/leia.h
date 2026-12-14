// Only the bundled SyPlayLeiaSR.dll knows the vendor's C++ types. Both
// sides are built together. No CRT allocations or exceptions cross this ABI.
#pragma once

#include <d3d11.h>
#include <memory>

namespace sj3d {

struct LeiaDevice {
    virtual bool display(RECT& desktop) noexcept = 0;
    virtual bool start(ID3D11DeviceContext* ctx, HWND window) noexcept = 0;
    // The pair is twice as wide as one view (SDK directx11_weaving example).
    virtual bool stereo(ID3D11ShaderResourceView* pair, int eye_width, int eye_height) noexcept = 0;
    virtual bool lens(bool active) noexcept = 0;
    virtual bool weave() noexcept = 0;
    virtual void release() noexcept = 0;
protected:
    ~LeiaDevice() = default;
};

struct ReleaseLeia {
    void operator()(LeiaDevice* device) const { device->release(); }
};
using LeiaPtr = std::unique_ptr<LeiaDevice, ReleaseLeia>;
using OpenLeia = LeiaDevice* (*)() noexcept;

// Probe without opening a window, creating a weaver or switching the lens.
LeiaPtr open_leia(const char*& reason);

}  // namespace sj3d
