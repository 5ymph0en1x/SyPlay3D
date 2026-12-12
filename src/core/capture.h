// One frame between the GPU and a .sj3d file.
#pragma once

#include "core/frame_file.h"
#include "core/gpu.h"

namespace sj3d {

// Copies a colour and a raw depth texture, and the picture without its interface or
// the interface alone unless they are null. False with a reason when the
// colour format has no faithful 8-bit form (HDR games).
bool capture_frame(ID3D11Device* device, ID3D11DeviceContext* ctx,
                   ID3D11ShaderResourceView* color, ID3D11ShaderResourceView* depth,
                   ID3D11ShaderResourceView* clean, ID3D11ShaderResourceView* layer,
                   const DepthLayout& layout, ColorSpace space, FrameData& out, std::string& err);

struct FrameTextures {
    Texture color, depth, clean, layer;   // no clean, no layer: empty
};
FrameTextures upload_frame(ID3D11Device* device, const FrameData& frame);

}  // namespace sj3d
