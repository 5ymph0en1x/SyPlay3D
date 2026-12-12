// A captured frame on disk (.sj3d): the colour and the raw hardware depth of
// one game frame, so that the relief is tuned without the game.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "core/color_space.h"
#include "core/depth_layout.h"

namespace sj3d {

struct FrameData {
    uint32_t width = 0, height = 0;               // colour
    uint32_t depth_width = 0, depth_height = 0;   // may be smaller (upscalers)
    DepthLayout layout;
    ColorSpace color_space = ColorSpace::Sdr;
    // Four bytes to a pixel: red, green, blue, alpha; or for HDR10 ten bits each.
    std::vector<uint8_t> rgba;
    std::vector<uint8_t> clean;                   // without the interface, or empty
    std::vector<uint8_t> layer;                   // the interface alone, or empty
    std::vector<float> depth;
};

// False with a reason in `err`; `out` is then untouched.
bool save_frame(const std::filesystem::path& path, const FrameData& frame,
                std::string& err);
bool load_frame(const std::filesystem::path& path, FrameData& out,
                std::string& err);

}  // namespace sj3d
