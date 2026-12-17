// EDID is an optional reconnect hint. A partial read must never authorize a timing.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>

namespace sj3d {

inline bool valid_edid(std::span<const unsigned char> bytes) {
    constexpr unsigned char header[] = {0,255,255,255,255,255,255,0};
    if (bytes.size() < 128 || bytes.size() != 128u * (1u + bytes[126]) ||
        !std::equal(header,header+8,bytes.begin()) || bytes[18] != 1 ||
        (bytes[8] == 0 && bytes[9] == 0)) return false;
    for (size_t offset = 0; offset < bytes.size(); offset += 128) {
        unsigned sum = 0;
        for (auto byte : bytes.subspan(offset,128)) sum += byte;
        if (sum == 0 || (sum & 255) != 0) return false;
    }
    return true;
}

}  // namespace sj3d
