// The game's end of the bridge, Direct3D 11. It runs inside a game, on the game's
// own device: it never waits, never throws, and leaves the device's state as it
// found it.
#pragma once

#include <d3d11_4.h>
#include <wrl/client.h>

#include "bridge/producer_base.h"

namespace sj3d {

class BridgeProducer : public ProducerBase {
public:
    BridgeProducer() = default;
    ~BridgeProducer();

    bool open(ID3D11Device* device, const std::wstring& name, std::string& err);
    void close();

    // `depth` is any single-channel view of the scene's depth; its raw
    // hardware value is sent. Null: a picture without a scene, shown flat.
    // `clean` is the same picture without its interface, when it is known.
    // The card is told, not hurried: the caller presents or flushes next.
    // `clean`: what tells the interface apart, of the picture's size and kind; `kind`
    // says what it is.
    Publish publish(ID3D11DeviceContext* ctx, ID3D11Texture2D* color,
                    ID3D11ShaderResourceView* depth, const FrameInfo& info,
                    ID3D11Texture2D* clean = nullptr, Extra kind = Extra::Clean);

private:
    template <class T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    bool rebuild(const Shape& shape);
    void drop_textures() override;

    ComPtr<ID3D11Device5> device_;
    ComPtr<ID3D11ComputeShader> copy_depth_, normal_ms_, reversed_ms_;
    ComPtr<ID3DDeviceContextState> own_state_;

    Shape shape_;
    ComPtr<ID3D11Texture2D> color_[kSlots], depth_[kSlots], clean_[kSlots];
    ComPtr<ID3D11UnorderedAccessView> depth_uav_[kSlots];
    ComPtr<ID3D11Fence> written_fence_, read_fence_;
    Handles handles_;
};

}  // namespace sj3d
