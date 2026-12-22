#include "bridge/producer.h"
#include "bridge/depth_copy.h"

#include <d3dcompiler.h>
#include <dxgi1_2.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace sj3d {

BridgeProducer::~BridgeProducer() { close(); }

bool BridgeProducer::open(ID3D11Device* device, const std::wstring& name,
                          std::string& err) {
    close();
    const auto give_up = [&](const char* what, HRESULT hr) {
        fail(what, hr);
        err = error_;
        close();
        return false;
    };
    HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&device_));
    if (FAILED(hr)) return give_up("ID3D11Device5", hr);

    const auto make = [&](const char* source, const char* entry, ComPtr<ID3D11ComputeShader>& shader) {
        ComPtr<ID3DBlob> code;
        HRESULT made = D3DCompile(source, std::strlen(source), "copy_depth", nullptr,
                                  nullptr, entry, "cs_5_0", 0, 0, &code, nullptr);
        if (FAILED(made)) return made;
        return device_->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(),
                                            nullptr, &shader);
    };
    if (FAILED(hr = make(kCopyDepth, "main", copy_depth_)) ||
        FAILED(hr = make(kResolveDepth, "normalZ", normal_ms_)) ||
        FAILED(hr = make(kResolveDepth, "reversedZ", reversed_ms_)))
        return give_up("the depth copy shader", hr);

    const D3D_FEATURE_LEVEL level = device_->GetFeatureLevel();
    const UINT flags =
        (device_->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
            ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED
            : 0;
    hr = device_->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION,
                                           __uuidof(ID3D11Device1), nullptr,
                                           &own_state_);
    if (FAILED(hr)) return give_up("CreateDeviceContextState", hr);

    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    DXGI_ADAPTER_DESC adapter_desc = {};
    if (FAILED(hr = device_.As(&dxgi)) || FAILED(hr = dxgi->GetAdapter(&adapter)) ||
        FAILED(hr = adapter->GetDesc(&adapter_desc)))
        return give_up("the adapter", hr);

    if (!open_memory(adapter_desc.AdapterLuid, name, err)) {
        close();
        return false;
    }
    return true;
}

void BridgeProducer::close() {
    drop_textures();
    close_memory();
    own_state_.Reset();
    copy_depth_.Reset();
    normal_ms_.Reset();
    reversed_ms_.Reset();
    device_.Reset();
}

void BridgeProducer::drop_textures() {
    handles_.close();
    for (int i = 0; i < kSlots; ++i) {
        depth_uav_[i].Reset();
        color_[i].Reset();
        clean_[i].Reset();
        depth_[i].Reset();
    }
    written_fence_.Reset();
    read_fence_.Reset();
    shape_ = {};
}

bool BridgeProducer::rebuild(const Shape& shape) {
    drop_textures();
    const auto share = [&](ID3D11Texture2D* texture, HANDLE& out) {
        ComPtr<IDXGIResource1> resource;
        HRESULT hr = texture->QueryInterface(IID_PPV_ARGS(&resource));
        if (SUCCEEDED(hr))
            hr = resource->CreateSharedHandle(
                nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE,
                nullptr, &out);
        return hr;
    };
    HRESULT hr = S_OK;
    for (int i = 0; i < kSlots; ++i) {
        D3D11_TEXTURE2D_DESC desc = {};
        desc.MipLevels = desc.ArraySize = 1;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED_NTHANDLE |
                         D3D11_RESOURCE_MISC_SHARED;
        desc.Width = shape.width;
        desc.Height = shape.height;
        desc.Format = shape.format;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(hr = device_->CreateTexture2D(&desc, nullptr, &color_[i])))
            return fail("the shared colour texture", hr);
        desc.Format = shape.extra;
        if (shape.extra != DXGI_FORMAT_UNKNOWN &&
            FAILED(hr = device_->CreateTexture2D(&desc, nullptr, &clean_[i])))
            return fail("the shared clean texture", hr);
        desc.Width = shape.depth_width;
        desc.Height = shape.depth_height;
        desc.Format = DXGI_FORMAT_R32_FLOAT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
        if (FAILED(hr = device_->CreateTexture2D(&desc, nullptr, &depth_[i])))
            return fail("the shared depth texture", hr);
        if (FAILED(hr = device_->CreateUnorderedAccessView(depth_[i].Get(), nullptr,
                                                           &depth_uav_[i])))
            return fail("the shared depth view", hr);
        if (FAILED(hr = share(color_[i].Get(), handles_.color[i])) ||
            FAILED(hr = share(depth_[i].Get(), handles_.depth[i])) ||
            (shape.extra != DXGI_FORMAT_UNKNOWN &&
             FAILED(hr = share(clean_[i].Get(), handles_.extra[i]))))
            return fail("CreateSharedHandle", hr);
    }
    if (FAILED(hr = device_->CreateFence(0, D3D11_FENCE_FLAG_SHARED,
                                         IID_PPV_ARGS(&written_fence_))) ||
        FAILED(hr = device_->CreateFence(0, D3D11_FENCE_FLAG_SHARED,
                                         IID_PPV_ARGS(&read_fence_))) ||
        FAILED(hr = written_fence_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr,
                                                       &handles_.written)) ||
        FAILED(hr = read_fence_->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr,
                                                    &handles_.read)))
        return fail("the shared fences", hr);

    describe(shape, handles_);
    shape_ = shape;
    return true;
}

Publish BridgeProducer::publish(ID3D11DeviceContext* ctx, ID3D11Texture2D* color,
                                ID3D11ShaderResourceView* depth, const FrameInfo& info,
                                ID3D11Texture2D* clean, Extra kind) {
    if (!is_open() || !ctx || !color) {
        error_ = "publish: not open, or no picture";
        return Publish::Failed;
    }
    if (!engine_present()) return Publish::Idle;

    D3D11_TEXTURE2D_DESC color_desc, depth_desc = {};
    color->GetDesc(&color_desc);
    if (depth) {
        ComPtr<ID3D11Resource> depth_resource;
        depth->GetResource(&depth_resource);
        ComPtr<ID3D11Texture2D> depth_texture;
        if (FAILED(depth_resource.As(&depth_texture))) {
            error_ = "publish: the depth is not a 2D texture";
            return Publish::Failed;
        }
        depth_texture->GetDesc(&depth_desc);
    } else {
        // Whatever the last scene had: a menu must not cost new textures.
        depth_desc.SampleDesc.Count = 1;
        depth_desc.Width = shape_.depth_width ? shape_.depth_width : color_desc.Width;
        depth_desc.Height = shape_.depth_height ? shape_.depth_height : color_desc.Height;
    }
    if (clean) {
        D3D11_TEXTURE2D_DESC clean_desc;
        clean->GetDesc(&clean_desc);
        if (clean_desc.Width != color_desc.Width || clean_desc.Height != color_desc.Height ||
            clean_desc.SampleDesc.Count != 1 ||
            shareable(clean_desc.Format) != shareable(color_desc.Format))
            clean = nullptr;
    }
    const Shape shape{color_desc.Width,  color_desc.Height,
                      depth_desc.Width,  depth_desc.Height,
                      shareable(color_desc.Format),
                      clean ? shareable(color_desc.Format) : shape_.extra};
    if (shape.format == DXGI_FORMAT_UNKNOWN || color_desc.SampleDesc.Count != 1 ||
        !depth_samples(depth_desc.SampleDesc.Count)) {
        char text[128];
        std::snprintf(text, sizeof text,
                      "publish: colour format %d / %u samples, depth %u samples "
                      "not handled",
                      int(color_desc.Format), color_desc.SampleDesc.Count,
                      depth_desc.SampleDesc.Count);
        error_ = text;
        return Publish::Failed;
    }
    ComPtr<ID3D11DeviceContext4> ctx4;
    if (FAILED(ctx->QueryInterface(IID_PPV_ARGS(&ctx4)))) {
        error_ = "publish: ID3D11DeviceContext4 is not available";
        return Publish::Failed;
    }
    if (shape != shape_) {
        if (!may_rebuild()) return Publish::Settling;
        if (!rebuild(shape)) {
            drop_textures();
            return Publish::Failed;
        }
    }

    const int index =
        take_slot(read_fence_->GetCompletedValue(), written_fence_->GetCompletedValue());
    if (index < 0) return Publish::Busy;

    // Our own pipeline state: the game finds its own untouched.
    ComPtr<ID3DDeviceContextState> game_state;
    ctx4->SwapDeviceContextState(own_state_.Get(), &game_state);
    ctx4->CopySubresourceRegion(color_[index].Get(), 0, 0, 0, 0, color, 0,
                                nullptr);
    if (clean)
        ctx4->CopySubresourceRegion(clean_[index].Get(), 0, 0, 0, 0, clean, 0, nullptr);
    if (depth) {
        auto* shader = depth_desc.SampleDesc.Count == 1 ? copy_depth_.Get()
                       : info.reversed_depth ? reversed_ms_.Get() : normal_ms_.Get();
        ctx4->CSSetShader(shader, nullptr, 0);
        ctx4->CSSetShaderResources(0, 1, &depth);
        ctx4->CSSetUnorderedAccessViews(0, 1, depth_uav_[index].GetAddressOf(),
                                        nullptr);
        ctx4->Dispatch((shape.depth_width + 7) / 8, (shape.depth_height + 7) / 8, 1);
    }
    ctx4->ClearState();
    ctx4->SwapDeviceContextState(game_state.Get(), nullptr);
    const uint64_t value = next_value();
    ctx4->Signal(written_fence_.Get(), value);
    hand_over(index, value, info, depth == nullptr, clean ? kind : Extra::None);
    return Publish::Done;
}

}  // namespace sj3d
