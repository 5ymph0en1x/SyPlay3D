// One completed 320 x 180 probe, in screen coordinates. Sample the bottom
// left 80 x 60 plus a two-pixel halo for the sharpness stencil. Compare
// only against the previous probe on this exact route, never a future frame.
#pragma once
#include "core/corner_sample.h"
#include "core/depth_signals.h"
#include "core/layer_analysis.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace sj3d {

class CornerObserver {
    static constexpr int w=kProbeWidth/4,h=kProbeHeight/3,stride=w+2;
    struct Pixel { uint32_t rgb; float z; }; // high byte is alpha coverage
    using Patch=std::array<Pixel,stride*(h+2)>;
    Patch patches_[2];
    unsigned index_=0;
    CornerSample last_{};
    bool reversed_=false;

    static int delta(uint32_t a,uint32_t b) {
        int d=0;
        for (auto k:{0,8,16}) d=std::max(d,std::abs(int(a>>k&255)-int(b>>k&255)));
        return d;
    }
    // Same depth jump, slope and colour sharpness units as the layer grid.
    // These local counts are deliberately independent of region acceptance.
    static bool valid(const Patch& p,int i,int step) {
        const auto good=[](float z) { return z>=0 && z<=1; };
        return good(p[i-step].z) && good(p[i].z) && good(p[i+step].z) && good(p[i+2*step].z);
    }
    static int edge(const Patch& p,int i,int step) {
        const float a=p[i].z,b=p[i+step].z,l=p[i-step].z,r=p[i+2*step].z;
        if (!valid(p,i,step)) return 0;
        const float slope=std::max(std::abs(a-l),std::abs(b-r));
        if (std::abs(a-b)<std::max({.00005f,.27f*std::max(a,b),1.5f*slope})) return 0;
        return a>b ? 1 : -1;
    }
    static bool sharp(const Patch& p,int i,int step) {
        const auto a=p[i].rgb,b=p[i+step].rgb;
        return delta(a,b)-.375f*(delta(p[i-step].rgb,a)+delta(b,p[i+2*step].rgb))>=6+.30f*42;
    }
    static bool masked(const Patch& p,int i,int step) {
        return ((p[i-step].rgb|p[i].rgb|p[i+step].rgb|p[i+2*step].rgb)>>24)!=0;
    }
    static bool similar(const Patch& a,int i,const Patch& b,int j,int step) {
        return delta(a[i].rgb,b[j].rgb)<=12 && delta(a[i+step].rgb,b[j+step].rgb)<=12;
    }
    // Check motion along the edge normal. Require a unique signed boundary,
    // a matching colour transition there and no surviving edge at its old
    // location. Repeated stripes and ambiguous matches stay unclassified.
    static bool follows(const Patch& now,const Patch& old,int x,int y,int i,int step,int sign) {
        int found=0;
        for (int d=-4;d<=4;++d) {
            if (!d) continue;
            const int xx=x+(step==1 ? d : 0),yy=y+(step==1 ? 0 : d);
            if (xx<2 || xx>=w || yy<2 || yy>=h) continue;
            const int j=i+d*(step==1 ? 1 : stride);
            if (edge(old,j,step)!=sign || !sharp(old,j,step) || masked(old,j,step) ||
                !similar(now,i,old,j,step)) continue;
            if (++found>1 || !valid(now,j,step) || edge(now,j,step) || sharp(now,j,step) || masked(now,j,step)) return false;
        }
        return found==1;
    }
public:
    void reset() { last_={}; }
    CornerSample observe(const DepthSignals& s,std::span<const LayerPoint> grid,
                         bool reversed,bool alpha,bool blocked) {
        CornerSample row{s.picture,s.tick,s.token,s.resource,0,s.generation};
        row.flip=s.flip;
        row.alpha=alpha;
        if (blocked || grid.size()!=kProbeWidth*kProbeHeight || !s.generation ||
            !s.picture || !s.token || !s.resource) {
            reset();
            row.blocked=true;
            return row;
        }
        if (last_.picture && s.picture>last_.picture && s.tick>last_.tick && s.tick-last_.tick<=100 &&
            s.generation==last_.generation && s.token==last_.token && s.resource==last_.resource &&
            s.flip==last_.flip && reversed==reversed_ && alpha==last_.alpha)
            row.reference=last_.picture;
        const auto& old=patches_[index_];
        index_^=1;
        auto& now=patches_[index_];
        for (int y=0;y<h+2;++y) for (int x=0;x<stride;++x) {
            const int screen=kProbeHeight-h-2+y;
            const auto& c=grid[screen*kProbeWidth+x];
            const float z=grid[(s.flip ? kProbeHeight-1-screen : screen)*kProbeWidth+x].depth;
            const unsigned mask=alpha && (c.extra>>24)>=40 ? 0xff000000u : 0;
            now[y*stride+x]={(c.whole&0xffffffu)|mask,reversed ? z : 1-z};
        }
        for (int y=2;y<h;++y) for (int x=2;x<w;++x) {
            const int i=y*stride+x;
            for (int step:{1,s.flip ? -stride : stride}) {
                const int sign=edge(now,i,step);
                if (!sign) continue;
                ++row.edges;
                if (!sharp(now,i,step)) continue;
                ++row.matched;
                if (masked(now,i,step)) { ++row.covered; continue; }
                if (!row.reference || !valid(old,i,step) || masked(old,i,step) || edge(old,i,step)) continue;
                // The old stencil may have missed the slope threshold by a
                // fraction. Only count a substantial change on either side.
                const auto moved=[&](int j) {
                    const float a=now[j].z,b=old[j].z;
                    return std::abs(a-b)>=std::max(.00005f,.15f*std::max(a,b));
                };
                if (!moved(i) && !moved(i+step)) continue;
                ++row.changed;
                if (sharp(old,i,step)) row.fixed+=similar(now,i,old,i,step);
                else row.follow+=follows(now,old,x,y,i,step,sign);
            }
        }
        last_=row;
        reversed_=reversed;
        return row;
    }
};

} // namespace sj3d
