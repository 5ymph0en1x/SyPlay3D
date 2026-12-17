#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace sj3d {
// A snapshot is either accepted in full or ignored. A = reference, B = experiment.
struct BubbleConfig {
    enum Index { Inertia, Sharing, Fusion, Split, Autonomy, Refresh, Power, Count };
    static constexpr int minimum[Count]={40,0,1,1,10,10,20};
    static constexpr int maximum[Count]={240,100,12,30,95,95,100};
    uint32_t revision=0, bank=0;
    int value[Count]={74,65,6,12,35,60,100};
    int bias[12]{}; // local correction to the refresh threshold, in points
    bool valid() const {
        if(!revision || bank>1)return false;
        for(int i=0;i<Count;++i)if(value[i]<minimum[i] || value[i]>maximum[i])return false;
        for(int v:bias)if(v < -20 || v>20)return false;
        return true;
    }
    bool enabled() const { return bank==1 && valid(); }
    bool operator==(const BubbleConfig&) const = default;
};
struct BubbleReading {
    BubbleConfig config{};
    uint32_t proposals=0, refreshed=0, helped=0, observed=0;
    // Low 7 bits: confidence. High bit: local refresh, not admission.
    std::array<uint8_t,32*18> cells{};
};
namespace collective {
struct Sample {
    float q=0,du=0,dv=0,own=0;
};
// Only read direct, independently measured neighbours. No output is
// used as an input, even on the next original. Both tangents must predict
// the opposite point within the same relative disparity tolerance.
inline void measure(const std::array<Sample,576>& src,BubbleReading& out) {
    using C=BubbleConfig;
    const auto& c=out.config;
    out.observed=out.refreshed=out.helped=out.proposals=0;
    out.cells.fill(0);
    if(!c.enabled())return;
    unsigned votes[12]{};
    for(int i=0;i<576;++i) {
        const auto& a=src[i];
        if(!(a.own>0 && a.own<=1 && a.q>0))continue;
        ++out.observed;
        const int x=i%32,y=i/32,s=x/8+4*(y/6);
        float sum=0;
        unsigned n=0;
        for(int j:{-32,-1,1,32}) {
            if(i+j<0 || i+j>=576 || (j==-1 && !x) || (j==1 && x==31))continue;
            const auto& b=src[i+j];
            if(!(b.own>0 && b.own<=1 && b.q>0))continue;
            const float dx=float((i+j)%32-x)*5,dy=float((i+j)/32-y)*5;
            const float q=(std::min)(a.q,b.q);
            const float d=b.q-a.q;
            if(!(std::abs(d-a.du*dx-a.dv*dy)<=q*c.value[C::Fusion]*.001f &&
                 std::abs(d-b.du*dx-b.dv*dy)<=q*c.value[C::Fusion]*.001f &&
                 5*(std::abs(a.du-b.du)+std::abs(a.dv-b.dv))<=q*c.value[C::Split]*.001f))continue;
            sum+=b.own;
            ++n;
        }
        // Two independent witnesses, bounded by the bubble's own evidence.
        const bool personal=a.own*100>=c.value[C::Autonomy];
        const float bonus=personal && n>=2 ? a.own*(1-a.own)*sum*.0025f*c.value[C::Sharing] : 0;
        const int score=(std::min)(100,int(100*(a.own+bonus)+.5f));
        out.cells[i]=uint8_t(score);
        const int threshold=std::clamp(c.value[C::Refresh]+c.bias[s],10,100);
        if(!personal || score<threshold)continue;
        out.cells[i]|=128;
        ++out.refreshed;
        if(int(100*a.own+.5f)<threshold)++out.helped;
        if(n>=2 && c.value[C::Sharing]>0 && ++votes[s]>=3)out.proposals|=1u<<s;
    }
}
} // namespace collective
} // namespace sj3d
