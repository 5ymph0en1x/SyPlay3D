#pragma once

#include "core/gpu.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace sj3d {

struct ShutterDisplay {
    bool hdr = false;
    float white = 0, peak = 0; // nits, zero if Windows cannot tell
    bool operator==(const ShutterDisplay&) const = default;

    float gain(bool boost_sdr, double refreshes, double lit) const {
        if (!boost_sdr || !hdr || !(white > 0 && peak > white && lit > 0 && refreshes > 0)
            || !std::isfinite(peak)) return 1;
        return std::clamp(float(refreshes / lit), 1.0f, peak / white);
    }
};

inline float desktop_white(const wchar_t* name) {
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes)) return 0;
    std::vector<DISPLAYCONFIG_PATH_INFO> p(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> m(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, p.data(), &modes, m.data(), nullptr)) return 0;
    for (UINT32 i = 0; i < paths; ++i) {
        const auto& path = p[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof source,
                         path.sourceInfo.adapterId, path.sourceInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) || _wcsicmp(name, source.viewGdiDeviceName)) continue;
        DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
        white.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof white,
                        path.targetInfo.adapterId, path.targetInfo.id};
        if (!DisplayConfigGetDeviceInfo(&white.header)) return 80.0f * float(white.SDRWhiteLevel) / 1000;
    }
    return 0;
}

// Use a fresh factory after a Windows HDR change. A factory snapshots its outputs.
inline ShutterDisplay shutter_display(const wchar_t* name) {
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return {};
    for (UINT a = 0; ; ++a) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(a, &adapter))) return {};
        for (UINT i = 0; ; ++i) {
            ComPtr<IDXGIOutput> out;
            if (FAILED(adapter->EnumOutputs(i, &out))) break;
            ComPtr<IDXGIOutput6> output;
            DXGI_OUTPUT_DESC1 desc{};
            if (FAILED(out.As(&output)) || FAILED(output->GetDesc1(&desc)) ||
                _wcsicmp(desc.DeviceName, name)) continue;
            if (desc.ColorSpace != DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020) return {};
            return {true, desktop_white(name), desc.MaxLuminance};
        }
    }
}

}  // namespace sj3d
