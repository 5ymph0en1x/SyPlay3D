#include "core/frame_file.h"

#include <cstring>
#include <fstream>

namespace sj3d {
namespace {

struct Header {
    char magic[8];
    uint32_t version;
    uint32_t width, height, depth_width, depth_height;
    uint32_t reversed_depth;
};
// Since version 2, after the first part.
struct More {
    float own_from, own_to;
    // has: 1 = clean, 2 = layer (since version 4). color_space since version 3.
    uint32_t has, color_space;
};
constexpr char kMagic[8] = {'S', 'J', '3', 'D', 'F', 'R', 'M', '\n'};
constexpr uint32_t kMaxSide = 16384;   // Direct3D 11's largest texture

bool sane(uint32_t side) { return side >= 1 && side <= kMaxSide; }

}  // namespace

bool save_frame(const std::filesystem::path& path, const FrameData& f,
                std::string& err) {
    if (!sane(f.width) || !sane(f.height) || !sane(f.depth_width) ||
        !sane(f.depth_height) ||
        f.rgba.size() != size_t(f.width) * f.height * 4 ||
        (!f.clean.empty() && f.clean.size() != f.rgba.size()) ||
        (!f.layer.empty() && f.layer.size() != f.rgba.size()) ||
        f.depth.size() != size_t(f.depth_width) * f.depth_height) {
        err = "the frame's sizes and its data disagree";
        return false;
    }
    Header h = {};
    std::memcpy(h.magic, kMagic, sizeof kMagic);
    h.version = 4;
    h.width = f.width;
    h.height = f.height;
    h.depth_width = f.depth_width;
    h.depth_height = f.depth_height;
    h.reversed_depth = f.layout.reversed ? 1 : 0;
    const More more = {f.layout.own_from, f.layout.own_to,
                       (f.clean.empty() ? 0u : 1u) | (f.layer.empty() ? 0u : 2u),
                       uint32_t(f.color_space)};
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(&h), sizeof h);
    file.write(reinterpret_cast<const char*>(&more), sizeof more);
    file.write(reinterpret_cast<const char*>(f.rgba.data()),
               std::streamsize(f.rgba.size()));
    file.write(reinterpret_cast<const char*>(f.depth.data()),
               std::streamsize(f.depth.size() * sizeof(float)));
    file.write(reinterpret_cast<const char*>(f.clean.data()),
               std::streamsize(f.clean.size()));
    file.write(reinterpret_cast<const char*>(f.layer.data()),
               std::streamsize(f.layer.size()));
    file.close();
    if (!file) {
        err = "the file could not be written";
        return false;
    }
    return true;
}

bool load_frame(const std::filesystem::path& path, FrameData& out,
                std::string& err) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        err = "the file could not be opened";
        return false;
    }
    const uint64_t size = uint64_t(file.tellg());
    file.seekg(0);
    Header h = {};
    if (size < sizeof h || !file.read(reinterpret_cast<char*>(&h), sizeof h) ||
        std::memcmp(h.magic, kMagic, sizeof kMagic) != 0) {
        err = "not a .sj3d capture";
        return false;
    }
    if (h.version < 1 || h.version > 4) {
        err = "a .sj3d version this program does not know";
        return false;
    }
    if (!sane(h.width) || !sane(h.height) || !sane(h.depth_width) ||
        !sane(h.depth_height)) {
        err = "the capture's size makes no sense";
        return false;
    }
    // The size is checked against the file BEFORE anything is allocated.
    const uint64_t colour = uint64_t(h.width) * h.height * 4;
    const uint64_t depth = uint64_t(h.depth_width) * h.depth_height * 4;
    More more = {};
    const uint64_t head = sizeof h + (h.version >= 2 ? sizeof more : 0);
    if (h.version >= 2 && !file.read(reinterpret_cast<char*>(&more), sizeof more)) {
        err = "the capture is cut short or has extra data";
        return false;
    }
    if (size != head + colour + depth + (more.has & 1 ? colour : 0) +
                    (more.has & 2 ? colour : 0)) {
        err = "the capture is cut short or has extra data";
        return false;
    }
    FrameData f;
    f.width = h.width;
    f.height = h.height;
    f.depth_width = h.depth_width;
    f.depth_height = h.depth_height;
    f.color_space = ColorSpace(more.color_space);
    f.layout = {h.reversed_depth != 0, more.own_from, more.own_to};
    f.rgba.resize(size_t(colour));
    f.depth.resize(size_t(depth / 4));
    f.clean.resize(more.has & 1 ? size_t(colour) : 0);
    f.layer.resize(more.has & 2 ? size_t(colour) : 0);
    file.read(reinterpret_cast<char*>(f.rgba.data()), std::streamsize(colour));
    file.read(reinterpret_cast<char*>(f.depth.data()), std::streamsize(depth));
    file.read(reinterpret_cast<char*>(f.clean.data()), std::streamsize(f.clean.size()));
    file.read(reinterpret_cast<char*>(f.layer.data()), std::streamsize(f.layer.size()));
    if (!file) {
        err = "the capture could not be read";
        return false;
    }
    out = std::move(f);
    return true;
}

}  // namespace sj3d
