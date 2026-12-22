#include "addon/step_trace.h"

#include <DirectXPackedVector.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace sj3d {
namespace {

using Microsoft::WRL::ComPtr;

struct Colour {
    float r, g, b;
};

Colour colour_of(const uint8_t* at, DXGI_FORMAT format) {
    using namespace DirectX::PackedVector;
    switch (format) {
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT: {
            HALF h[3];
            std::memcpy(h, at, sizeof h);
            return {XMConvertHalfToFloat(h[0]), XMConvertHalfToFloat(h[1]), XMConvertHalfToFloat(h[2])};
        }
        case DXGI_FORMAT_R11G11B10_FLOAT: {
            XMFLOAT3PK packed;
            std::memcpy(&packed.v, at, sizeof packed.v);
            DirectX::XMFLOAT3 c;
            DirectX::XMStoreFloat3(&c, XMLoadFloat3PK(&packed));
            return {c.x, c.y, c.z};
        }
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM: {
            uint32_t v;
            std::memcpy(&v, at, sizeof v);
            return {float(v & 1023) / 1023, float(v >> 10 & 1023) / 1023, float(v >> 20 & 1023) / 1023};
        }
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
            return {float(at[2]) / 255, float(at[1]) / 255, float(at[0]) / 255};
        default: return {float(at[0]) / 255, float(at[1]) / 255, float(at[2]) / 255};
    }
}

bool finite(const Colour& c) { return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b); }
float largest(const Colour& c) { return (std::max)({c.r, c.g, c.b}); }

}  // namespace

UINT StepTrace::pixel_bytes(DXGI_FORMAT format) {
    switch (format) {
        case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return 8;
        case DXGI_FORMAT_R11G11B10_FLOAT:
        case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return 4;
        default: return 0;
    }
}

double StepTrace::brightness(const uint8_t* row, DXGI_FORMAT format, UINT width) {
    const UINT bytes = pixel_bytes(format);
    double sum = 0;
    for (UINT x = 0; bytes && x < width; ++x)
        if (const Colour c = colour_of(row + size_t(x) * bytes, format); finite(c))
            sum += (std::max)(largest(c), 0.0f);
    return width ? sum / width : 0;
}

void StepTrace::count(const uint8_t* row, DXGI_FORMAT format, UINT width, float floor,
                      EyeCount& left, EyeCount& right) {
    const UINT bytes = pixel_bytes(format);
    for (UINT x = 0; bytes && x < width; ++x) {
        const Colour c = colour_of(row + size_t(x) * bytes, format);
        EyeCount& eye = x < width / 2 ? left : right;
        ++eye.pixels;
        if (!finite(c)) {
            ++eye.not_numbers;
            continue;
        }
        if ((std::min)({c.r, c.g, c.b}) < 0) ++eye.below_zero;
        const float top = (std::max)(c.r, c.b);
        if (top > floor && c.g < 0.1f * top) ++eye.no_green;
        eye.most = (std::max)(eye.most, largest(c));
    }
}

bool StepTrace::fits(const D3D12_RESOURCE_DESC& d) {
    // Square textures are maps and atlases.
    return pixel_bytes(d.Format) && d.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
           d.SampleDesc.Count == 1 && d.DepthOrArraySize == 1 && d.MipLevels == 1 && d.Width >= 640 &&
           d.Height >= 180 && d.Width * 10 >= UINT64(d.Height) * 16;
}

bool StepTrace::begin(ID3D12Device* device) {
    end();
    const D3D12_HEAP_PROPERTIES heap = {D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN,
                                        D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
    D3D12_RESOURCE_DESC d = {};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = kBytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ComPtr<ID3D12Resource> buffer;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d,
                                               D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               IID_PPV_ARGS(&buffer))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_))))
        return false;
    const std::lock_guard lock(mutex_);
    buffer_ = buffer;
    open_ = true;
    return true;
}

int StepTrace::take(ID3D12GraphicsCommandList* list, ID3D12Resource* target, D3D12_RESOURCE_STATES state,
                    ComPtr<ID3D12Resource>& kept) {
    if (!list || !target || list->GetType() != D3D12_COMMAND_LIST_TYPE_DIRECT) return -1;
    const D3D12_RESOURCE_DESC d = target->GetDesc();
    const UINT bytes = pixel_bytes(d.Format);
    if (!fits(d)) return -1;
    Step step;
    step.width = UINT(d.Width);
    step.height = d.Height;
    step.format = d.Format;
    // Each row is a copy of its own, which begins where such a copy may.
    constexpr UINT kPlace = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
    step.pitch = (step.width * bytes + kPlace - 1) / kPlace * kPlace;
    ComPtr<ID3D12Resource> buffer;
    int number;
    {
        const std::lock_guard lock(mutex_);
        const UINT64 size = UINT64(step.pitch) * kRows;
        if (!open_ || steps_.size() >= kMost || used_ + size > kBytes) return -1;
        step.at = used_;
        used_ += size;
        number = int(steps_.size());
        steps_.push_back(step);
        buffer = buffer_;
    }
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = target;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = state;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
    const bool readable = (state & D3D12_RESOURCE_STATE_COPY_SOURCE) != 0;
    if (!readable) list->ResourceBarrier(1, &b);
    for (UINT i = 0; i < kRows; ++i) {
        D3D12_TEXTURE_COPY_LOCATION from = {}, to = {};
        from.pResource = target;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        to.pResource = buffer.Get();
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Offset = step.at + UINT64(step.pitch) * i;
        to.PlacedFootprint.Footprint = {step.format, step.width, 1, 1, step.pitch};
        const UINT y = UINT((UINT64(step.height) * (2 * i + 1)) / (2 * kRows));
        const D3D12_BOX row = {0, y, 0, step.width, y + 1, 1};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &row);
    }
    std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
    if (!readable) list->ResourceBarrier(1, &b);
    kept = buffer;
    return number;
}

void StepTrace::close(ID3D12CommandQueue* queue, std::vector<int> order) {
    {
        const std::lock_guard lock(mutex_);
        if (!open_) return;
        open_ = false;
    }
    order_ = std::move(order);
    closed_ = queue && SUCCEEDED(queue->Signal(fence_.Get(), 1));
    if (!closed_) end();
}

void StepTrace::end() {
    const std::lock_guard lock(mutex_);
    if (buffer_) {
        late_.push_back(std::move(buffer_));
        pictures_ = 32;
    }
    fence_.Reset();
    steps_.clear();
    order_.clear();
    used_ = 0;
    open_ = closed_ = false;
}

void StepTrace::presented() {
    if (pictures_ && !--pictures_) late_.clear();
}

bool StepTrace::read(std::string& text) {
    if (!closed_ || fence_->GetCompletedValue() < 1) return false;
    const uint8_t* bytes = nullptr;
    const D3D12_RANGE all = {0, SIZE_T(used_)}, none = {};
    if (SUCCEEDED(buffer_->Map(0, &all, reinterpret_cast<void**>(const_cast<uint8_t**>(&bytes))))) {
        text += "steps, in the queue's order: pixels without green, not numbers, below zero, largest value\n";
        for (const int number : order_) {
            if (number < 0 || size_t(number) >= steps_.size()) continue;
            const Step& s = steps_[size_t(number)];
            const auto row = [&](UINT i) { return bytes + s.at + UINT64(s.pitch) * i; };
            double mean = 0;
            for (UINT i = 0; i < kRows; ++i) mean += brightness(row(i), s.format, s.width) / kRows;
            EyeCount left, right;
            for (UINT i = 0; i < kRows; ++i)
                count(row(i), s.format, s.width, (std::max)(float(mean) * 0.25f, 1e-5f), left, right);
            char line[240];
            std::snprintf(line, sizeof line,
                          "  step %d, %ux%u format %d: left %.2f %% %llu %llu %.4g | right %.2f %% %llu %llu %.4g%s\n",
                          number, s.width, s.height, int(s.format), left.share(),
                          static_cast<unsigned long long>(left.not_numbers),
                          static_cast<unsigned long long>(left.below_zero), left.most, right.share(),
                          static_cast<unsigned long long>(right.not_numbers),
                          static_cast<unsigned long long>(right.below_zero), right.most,
                          apart(right, left) ? "  <- right" : apart(left, right) ? "  <- left" : "");
            text += line;
        }
        buffer_->Unmap(0, &none);
    } else {
        text += "steps: they could not be read\n";
    }
    end();
    return true;
}

}  // namespace sj3d
