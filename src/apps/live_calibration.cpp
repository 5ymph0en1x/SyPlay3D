#include "apps/live_calibration.h"

#include <chrono>
#include <cstring>

namespace sj3d {

std::string CalibrationProgress::message() const {
    const char* state = "WAIT";
    switch (phase) {
        case CalibrationPhase::Waiting: break;
        case CalibrationPhase::Scenes: state = "SCENES"; break;
        case CalibrationPhase::Hud: state = "HUD"; break;
        case CalibrationPhase::NoDepth: state = "NO_DEPTH"; break;
        case CalibrationPhase::Applied: state = "SAVED"; break;
        case CalibrationPhase::Loaded: state = "LOADED"; break;
        case CalibrationPhase::Inconclusive: state = "INCONCLUSIVE"; break;
        case CalibrationPhase::Error: state = "ERROR"; break;
    }
    return std::string(state) + " " + std::to_string(scenes) + " " + std::to_string(hud) +
           " " + std::to_string(pictures) + " " + std::to_string(goal) + " " + std::to_string(limit);
}

LiveCalibration::LiveCalibration(const Gpu& gpu, std::filesystem::path destination)
    : gpu_(gpu), destination_(std::move(destination)) {}

LiveCalibration::~LiveCalibration() {
    if (job_.valid()) job_.wait();
    release_maps();
}

void LiveCalibration::Copy::submit(const Gpu& gpu, ID3D11ShaderResourceView* view) {
    if (!view) {
        texture.Reset();
        return;
    }
    ComPtr<ID3D11Resource> source;
    view->GetResource(&source);
    ComPtr<ID3D11Texture2D> input;
    check(source.As(&input), "calibration texture");
    D3D11_TEXTURE2D_DESC d;
    input->GetDesc(&d);
    if (d.SampleDesc.Count != 1 || bytes_per_pixel(d.Format) != 4 ||
        uint64_t(d.Width)*d.Height > 4096*2304)
        throw GpuError("Unsupported calibration texture");
    if (!texture || d.Width != desc.Width || d.Height != desc.Height || d.Format != desc.Format) {
        desc = d;
        desc.ArraySize = desc.MipLevels = 1;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(gpu.device->CreateTexture2D(&desc, nullptr, texture.ReleaseAndGetAddressOf()),
              "calibration staging");
    }
    gpu.ctx->CopySubresourceRegion(texture.Get(), 0, 0, 0, 0, input.Get(), 0, nullptr);
}

void LiveCalibration::Copy::read(void* out) const {
    const size_t row = desc.Width * 4;
    for (size_t y = 0; y < desc.Height; ++y)
        std::memcpy(static_cast<uint8_t*>(out) + y*row,
                    static_cast<const uint8_t*>(map.pData) + y*map.RowPitch, row);
}

void LiveCalibration::Copy::colour(std::vector<uint8_t>& out, ColorSpace space) const {
    out.resize(size_t(desc.Width) * desc.Height * 4);
    read(out.data());
    if (desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM)
        for (size_t i = 0; i < out.size(); i += 4) std::swap(out[i],out[i+2]);
    if (desc.Format == DXGI_FORMAT_R10G10B10A2_UNORM && space == ColorSpace::Sdr)
        for (size_t i = 0; i < out.size(); i += 4) {
            uint32_t v;
            std::memcpy(&v, &out[i], 4);
            for (int c = 0; c < 3; ++c) out[i+c] = uint8_t((((v >> (10*c)) & 1023)*255+511)/1023);
            out[i+3] = 255;
        }
}

void LiveCalibration::release_maps() {
    for (auto& copy : copies_) {
        if (copy.map.pData) gpu_.ctx->Unmap(copy.texture.Get(), 0);
        copy.map = {};
    }
}

Calibration LiveCalibration::analyse() {
    FrameData f;
    f.width = copies_[0].desc.Width;
    f.height = copies_[0].desc.Height;
    f.depth_width = copies_[1].desc.Width;
    f.depth_height = copies_[1].desc.Height;
    f.layout = {info_.reversed_depth, info_.own_from, info_.own_to};
    f.color_space = info_.color_space;
    copies_[0].colour(f.rgba, f.color_space);
    f.depth.resize(size_t(f.depth_width)*f.depth_height);
    copies_[1].read(f.depth.data());
    if (copies_[2].texture)
        copies_[2].colour(layer_ ? f.layer : f.clean, layer_ ? ColorSpace::Sdr : f.color_space);
    bench_.observe(f);
    const auto r = bench_.result();
    if (CalibrationProgress::complete(r) && r.usable() && !destination_.empty())
        save_calibration(destination_, r);
    return r;
}

CalibrationPhase LiveCalibration::collecting(double now_ms) const {
    if (flat_since_ >= 0 && now_ms - flat_since_ >= 5000) return CalibrationPhase::NoDepth;
    if (!progress_.pictures) return CalibrationPhase::Waiting;
    return progress_.scenes >= CalibrationProgress::goal ? CalibrationPhase::Hud : CalibrationPhase::Scenes;
}

void LiveCalibration::rest() {
    flat_since_ = -1;
    if (!progress_.done()) progress_.phase = collecting(0);
}

std::optional<Calibration> LiveCalibration::tick(const BridgeFrame* frame, double now_ms) {
    if (progress_.done()) return {};
    if (frame) {
        if (frame->info.flat || !frame->depth) {
            if (flat_since_ < 0) flat_since_ = now_ms;
        } else {
            flat_since_ = -1;
        }
    }
    progress_.phase = collecting(now_ms);
    if (job_.valid()) {
        if (job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return {};
        release_maps();
        const auto result = job_.get();
        progress_.pictures = result.pictures;
        progress_.scenes = result.scenes;
        progress_.hud = result.sight_frames;
        if (CalibrationProgress::complete(result)) {
            progress_.phase = result.usable() ? CalibrationPhase::Applied : CalibrationPhase::Inconclusive;
            return result;
        }
        progress_.phase = collecting(now_ms);
    }
    if (pending_) {
        for (auto& copy : copies_) {
            if (!copy.texture || copy.map.pData) continue;
            D3D11_MAPPED_SUBRESOURCE map{};
            const HRESULT hr = gpu_.ctx->Map(copy.texture.Get(), 0, D3D11_MAP_READ,
                                             D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return {};
            check(hr, "calibration map");
            copy.map = map;
        }
        pending_ = false;
        job_ = std::async(std::launch::async, &LiveCalibration::analyse, this);
    } else if (frame && frame->color && frame->depth && !frame->info.flat && now_ms >= next_) {
        next_ = now_ms + 3000;
        info_ = frame->info;
        layer_ = bool(frame->layer);
        copies_[0].submit(gpu_, frame->color.Get());
        copies_[1].submit(gpu_, frame->depth.Get());
        copies_[2].submit(gpu_, layer_ ? frame->layer.Get() : frame->clean.Get());
        pending_ = true;
    }
    return {};
}

}  // namespace sj3d
