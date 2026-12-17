// What a survey grid stores for a colour: eight-bit codes as an SDR screen
// would show them. White is 203 cd/m2 (ITU-R BT.2408). Each channel stays
// apart: contours are compared, the gamut does not matter.
// The shader in bridge/survey12.cpp is the same calculation.
#pragma once
#include "core/color_space.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sj3d {
inline constexpr float kProbeWhite=203.f;

namespace probe {
inline float encoded(float light) {
    const float l=std::clamp(light,0.f,1.f);
    return l<=.0031308f ? 12.92f*l : 1.055f*std::pow(l,1/2.4f)-.055f;
}
inline float pq_light(float code) {
    const float p=std::pow(std::clamp(code,0.f,1.f),1/78.84375f);
    return 10000.f/kProbeWhite*
        std::pow(std::max(p-.8359375f,0.f)/(18.8515625f-18.6875f*p),1/.1593017578125f);
}
inline uint32_t channel(float v,ColorSpace space) {
    const float e=space==ColorSpace::Pq ? encoded(pq_light(v)) :
                  space==ColorSpace::ScRgb ? encoded(v*80.f/kProbeWhite) : std::clamp(v,0.f,1.f);
    return uint32_t(std::lround(e*255));
}
} // namespace probe

inline uint32_t probe_colour(float r,float g,float b,ColorSpace space) {
    return probe::channel(r,space)|probe::channel(g,space)<<8|probe::channel(b,space)<<16;
}
inline uint32_t probe_colour_pq10(uint32_t v) {
    static const auto table=[] {
        std::array<uint8_t,1024> t{};
        for(int i=0;i<1024;++i) t[i]=uint8_t(probe::channel(i/1023.f,ColorSpace::Pq));
        return t;
    }();
    return table[v&1023]|uint32_t(table[v>>10&1023])<<8|uint32_t(table[v>>20&1023])<<16;
}
} // namespace sj3d
