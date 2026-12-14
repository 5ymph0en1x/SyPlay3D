// Copies of what a game is about to lose: a depth buffer, in a form a shader can
// read, and the shown picture before its interface.
#pragma once

#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

namespace sj3d {

class DepthSnapshot {
public:
    // Costs one copy on the card; the context's state is not touched. False with a
    // reason for a depth buffer this cannot read. MSAA is resolved at publication,
    // when the direction of the scene's depth is known.
    bool take(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* depth,
              std::string& err);

    // Of the last copy taken.
    ID3D11ShaderResourceView* view() const { return copies_[last_].view.Get(); }
    void drop();

private:
    // Two: a game that goes back and forth between two sizes of depth within a
    // picture must not have new textures made each time.
    struct Copy {
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
    } copies_[2];
    int last_ = 0;
};

class PictureCopy {
public:
    bool take(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* picture);
    ID3D11Texture2D* texture() const { return copy_.Get(); }
    void drop() { copy_.Reset(); }

private:
    Microsoft::WRL::ComPtr<ID3D11Texture2D> copy_;
};

}  // namespace sj3d
