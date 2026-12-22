// Survey grids and the comparison of a depth with its own shifted copies.
#pragma once
#include "core/depth_geometry.h"
#include "core/layer_analysis.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <type_traits>
#include <vector>

namespace sj3d {
struct ProbeTag {
    uint64_t picture=0,tick=0,resource=0,token=0,epoch=0;
    uint32_t generation=0,format=0,view=0,space=0,raw_space=0;
    uint32_t width=0,height=0,dw=0,dh=0;
    uint32_t reversed=0,flip=0,alpha=0,dark=0;
    uint32_t state=0,evidence=0,edges=0,site=0;
    float upright=0,flipped=0;
    uint32_t reserved=0;
    bool live() const {
        return state==uint32_t(GeometryState::Validated) || state==uint32_t(GeometryState::Uncertain);
    }
    bool vote() const {
        return evidence>=uint32_t(GeometryEvidence::Global) && evidence<=uint32_t(GeometryEvidence::Adaptive);
    }
    bool valid() const {
        const auto side=[](uint32_t n){return n && n<=16384;};
        return picture && tick && resource && token && epoch && generation && format && view && space<=2 &&
               side(width) && side(height) && side(dw) && side(dh) &&
               reversed<=1 && flip<=1 && alpha<=1 && dark<=1 && !reserved &&
               site<=uint32_t(DepthSite::AcrossQueuesScene) &&
               state>uint32_t(GeometryState::Expired) && state<=uint32_t(GeometryState::Rejected) &&
               evidence<=uint32_t(GeometryEvidence::Continuity) && edges<=2*kProbeWidth*kProbeHeight &&
               upright>=0 && upright<=1 && flipped>=0 && flipped<=1;
    }
};
static_assert(sizeof(ProbeTag)==120);
struct ProbeGrid {
    ProbeTag tag;
    std::array<LayerPoint,kProbeWidth*kProbeHeight> pixels;
};
static_assert(std::is_trivially_copyable_v<ProbeGrid>);
static_assert(sizeof(ProbeGrid)==sizeof(ProbeTag)+16*kProbeWidth*kProbeHeight);

struct GridResponse {
    uint32_t edges=0;
    float absolute[2]{},relative[2]{};
};
struct GridComparison {
    // Depth-coordinate offsets. Clamp exactly like translating the entire Z grid.
    enum Offset { Centre, Left, Right, Up, Down, UpLeft, UpRight, DownLeft, DownRight, Count };
    // Only the centre supplies regions and tile counts. No learned history.
    LayerAnalysis relative{};
    GridResponse at[Count]{};
    bool matches(const ProbeTag& t) const {
        const auto& c=at[Centre];
        return c.edges==t.edges && std::abs(c.absolute[0]-t.upright)<.00001f &&
               std::abs(c.absolute[1]-t.flipped)<.00001f;
    }
    // A flat or unsupported neighbour cannot certify a peak.
    bool supported(bool diagonals=false) const {
        for(int i=Centre;i<(diagonals?Count:UpLeft);++i) if(at[i].edges<100) return false;
        return true;
    }
    float margin(bool normalized,unsigned orientation,bool diagonals=false) const {
        const auto value=[&](const GridResponse& r){
            return normalized?r.relative[orientation]:r.absolute[orientation];
        };
        float other=0;
        for(int i=Left;i<(diagonals?Count:UpLeft);++i) other=std::max(other,value(at[i]));
        return value(at[Centre])-other;
    }
};

// Recompute both orientations independently on the exact survey lattice. The
// live witness votes and the engine's reports share this one calculation.
inline GridComparison compare_layers(std::span<const LayerPoint> pixels,bool reversed,bool alpha,
                                     bool flip=false,bool outside=false) {
    constexpr int width=kProbeWidth,height=kProbeHeight;
    GridComparison out;
    if(pixels.size()!=width*height) return out;
    auto& measurement=out.relative;
    if(alpha) {
        const auto covered=std::count_if(pixels.begin(),pixels.end(),[](const LayerPoint& p){
            return (p.extra>>24)>=40;
        });
        measurement.coverage=float(covered)/(width*height);
        if(measurement.coverage>.50f) return out;
    }
    struct Region { float up=0,down=0; int edges=0; };
    struct Tile { float difference=0; int edges=0; };
    std::array<Region,12> regions{};
    std::array<Tile,((width+15)/16)*((height+15)/16)> tiles{};
    const auto delta=[](uint32_t a,uint32_t b){
        int d=0;
        for(int s:{0,8,16}) d=std::max(d,std::abs(int(a>>s&255)-int(b>>s&255)));
        return d;
    };
    constexpr int ox[]={0,-1,1,0,0,-1,1,-1,1},oy[]={0,0,0,-1,1,-1,-1,1,1};
    // A translated Z sample has the same slope test at every offset.
    // Scan the union once, including a one-cell halo. Translation preserves
    // row order, so accumulation stays identical to nine independent scans.
    // This scratch storage belongs to a worker thread or an offline reader.
    struct Edge { int x,y,step; };
    std::vector<Edge> edges;
    edges.reserve(4096);
    const auto z=[&](int x,int y){
        x=std::min(x,width-1);
        y=std::min(y,height-1);
        // Exclude the patch in displayed coordinates before translating Z.
        if(outside && x>=width/2 && (flip?height-1-y:y)>=4*height/5) return -1.f;
        const float d=pixels[y*width+x].depth;
        return reversed?d:1-d;
    };
    for(int y=1;y<height-1;++y) for(int x=1;x<width-1;++x) {
        const float a=z(x,y);
        if(!(a>=0 && a<=1)) continue;
        for(int step:{1,width}) {
            const int dx=step==1,dy=step==width;
            const float b=z(x+dx,y+dy);
            if(!(b>=0 && b<=1)) continue;
            const float slope=std::max(std::abs(a-z(x-dx,y-dy)),std::abs(b-z(x+2*dx,y+2*dy)));
            if(std::abs(a-b)<std::max({.00005f,.27f*std::max(a,b),1.5f*slope})) continue;
            edges.push_back({x,y,step});
        }
    }
    for(int k=0;k<GridComparison::Count;++k) {
        auto& m=out.at[k];
        for(const auto& boundary:edges) {
            const int x=boundary.x-ox[k],y=boundary.y-oy[k],step=boundary.step;
            if(x<2 || x>=width-2 || y<2 || y>=height-2) continue;
            const int i=y*width+x,j=(height-1-y)*width+x;
            const int opp=step==width?-width:1;
            if(alpha && (std::max({pixels[i].extra,pixels[i+step].extra,
               pixels[j].extra,pixels[j+opp].extra})>>24)>=40) continue;
            ++m.edges;
            float local[2]{};
            for(int side:{0,1}) {
                const int p=side?j:i,d=side?opp:step;
                const auto l=pixels[p].whole,r=pixels[p+d].whole;
                const float edge=float(delta(l,r));
                const float around=.375f*(delta(pixels[p-d].whole,l)+delta(r,pixels[p+2*d].whole));
                m.absolute[side]+=std::clamp((edge-around-6.f)/42.f,0.f,1.f);
                if(edge>=3) local[side]=std::max(0.f,(edge-around)/(edge+around));
                m.relative[side]+=local[side];
            }
            if(k==GridComparison::Centre) {
                auto& region=regions[(y*3/height)*4+x*4/width];
                ++region.edges;
                region.up+=local[0]; region.down+=local[1];
                auto& tile=tiles[(y/16)*((width+15)/16)+x/16];
                ++tile.edges;
                tile.difference+=local[0]-local[1];
            }
        }
        if(m.edges) for(int side:{0,1}) {
            m.absolute[side]/=m.edges;
            m.relative[side]/=m.edges;
        }
    }
    const auto& centre=out.at[0];
    measurement.edges=int(centre.edges);
    measurement.upright=centre.relative[0]; measurement.flipped=centre.relative[1];
    // Same spatial criteria as analyse_layers, applied to relative contrast.
    for(unsigned i=0;i<regions.size();++i) {
        const auto& r=regions[i];
        if(r.edges<16 || std::max(r.up,r.down)<.30f*r.edges ||
           std::abs(r.up-r.down)<.16f*r.edges) continue;
        auto& match=r.up>r.down?measurement.normal_regions:measurement.inverted_regions;
        match.mask|=1u<<i;
        match.edges+=r.edges;
    }
    for(const auto& t:tiles) {
        if(t.edges<3 || std::abs(t.difference)<.12f*t.edges) continue;
        ++(t.difference>0?measurement.upright_tiles:measurement.flipped_tiles);
    }
    const bool inverted=measurement.flipped>measurement.upright;
    const int win=inverted?measurement.flipped_tiles:measurement.upright_tiles,lose=inverted?measurement.upright_tiles:measurement.flipped_tiles;
    if(measurement.edges>=100 && win>=8 && win>=3*lose &&
       std::max(measurement.upright,measurement.flipped)>=.24f && std::abs(measurement.upright-measurement.flipped)>=.12f)
        measurement.flip_y=inverted;
    return out;
}
// The native centre is checked against the actual vote's input before reporting.
inline GridComparison compare_grid(const ProbeGrid& g,bool outside=false) {
    return compare_layers(g.pixels,g.tag.reversed!=0,g.tag.alpha!=0,g.tag.flip!=0,outside);
}
} // namespace sj3d
