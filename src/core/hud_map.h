// Where a game draws its interface, and how sure we are. It only says where
// to look: what is protected always comes from the picture on screen.
#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>

namespace sj3d {
struct HudMap {
    static constexpr unsigned width=320,height=180;
    static constexpr uint8_t sure=128;          // strokes are protected at once
    static constexpr uint8_t loaded_max=96;     // of an earlier game: to be confirmed
    // Not arrays: several copies would not fit on a stack.
    std::vector<uint8_t> trust=std::vector<uint8_t>(size_t(width)*height);
    std::vector<uint16_t> ink=std::vector<uint16_t>(size_t(width)*height);  // 5:6:5, the lightest colour seen there
    bool operator==(const HudMap&) const=default;
    unsigned count(uint8_t least) const {
        return unsigned(std::count_if(trust.begin(),trust.end(),[&](uint8_t v){return v>=least;}));
    }
    bool empty() const { return !count(1); }
    HudMap halved() const {
        auto m=*this;
        for (auto& v:m.trust) v=std::min(v,loaded_max);
        return m;
    }
};
} // namespace sj3d
