#include "core/layer_analysis.h"
#include "core/probe_colour.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <sstream>

namespace sj3d {
namespace {
constexpr int w=kProbeWidth,h=kProbeHeight;
int channel(uint32_t c,int i) { return int((c>>(8*i))&255); }
int contrast(uint32_t a,uint32_t b) {
    int delta=0;
    for (int c=0;c<3;++c) delta=std::max(delta,std::abs(channel(a,c)-channel(b,c)));
    return delta;
}

// White UI over a coloured scene gives three observations of the same
// opacity. Compare their agreement in each transfer function. Exclude
// clipped channels, nearly grey backgrounds, opaque and tinted strokes.
void fit_blend(LayerAnalysis& result,uint32_t final,uint32_t background,int& votes) {
    static const auto decoded=[] {
        std::array<float,256> table{};
        for (int i=0;i<256;++i) {
            const float x=float(i)/255;
            table[i]=x<.04045f ? x/12.92f : std::pow((x+.055f)/1.055f,2.4f);
        }
        return table;
    }();
    int lo=255,hi=0,darkest=255;
    float min_e=1,max_e=0,min_l=1,max_l=0;
    for (int c=0;c<3;++c) {
        const int a=channel(final,c), b=channel(background,c);
        if (b>240 || a-b<4) return;
        lo=std::min(lo,b);
        hi=std::max(hi,b);
        darkest=std::min(darkest,a);
        const float e=float(255-a)/float(255-b), l=(1-decoded[a])/(1-decoded[b]);
        min_e=std::min(min_e,e); max_e=std::max(max_e,e);
        min_l=std::min(min_l,l); max_l=std::max(max_l,l);
    }
    const float e=max_e-min_e, l=max_l-min_l;
    if (hi-lo<24 || darkest>249 || std::min(e,l)>.045f) return;
    result.encoded_error+=e;
    result.linear_error+=l;
    ++result.white_samples;
    votes+=int(e>l+.018f)-int(l>e+.018f);
}
} // namespace

LayerAnalysis analyse_layers(std::span<const LayerPoint> grid,LayerSource source,
                             bool reversed,bool sdr) {
    LayerAnalysis r;
    if (grid.size()!=w*h) return r;
    const bool clean=source==LayerSource::Clean, alpha=source==LayerSource::Alpha;
    int covered=0, votes=0;
    for (const auto& p:grid) {
        if (clean && contrast(p.whole,p.extra)>=4) {
            ++covered;
            if (sdr) fit_blend(r,p.whole,p.extra,votes);
        } else if (alpha && (p.extra>>24)>=40) ++covered;
    }
    r.coverage=float(covered)/(w*h);
    if (r.white_samples) {
        r.encoded_error/=float(r.white_samples);
        r.linear_error/=float(r.white_samples);
        if (r.white_samples>=32 && r.coverage<.45f && std::abs(votes)*3>=r.white_samples &&
            std::min(r.linear_error,r.encoded_error)<.025f &&
            std::min(r.linear_error,r.encoded_error)*2<std::max(r.linear_error,r.encoded_error))
            r.linear=votes>0;
    }
    if (r.coverage>.50f) return r; // a full-screen menu or movie
    // Ignore the HUD and low colour bits when recognising a repeated view.
    // Only the hash survives this probe.
    r.signature=14695981039346656037ull;
    for (size_t i=0;i<grid.size();i+=17) {
        const auto rgb=clean ? grid[i].extra : grid[i].whole;
        r.signature=(r.signature^(rgb&0x00f0f0f0u))*1099511628211ull;
    }
    const auto q=[&](int i) {
        const float d=grid[i].depth;
        return reversed ? d : 1-d;
    };
    const auto colour=[&](int i) { return clean ? grid[i].extra : grid[i].whole; };
    // A broad textured region should not beat a sharp coincident contour.
    const auto score=[&](int i,int step) {
        const int edge=contrast(colour(i),colour(i+step));
        const int nearby=contrast(colour(i-step),colour(i))+contrast(colour(i+step),colour(i+2*step));
        return std::clamp((float(edge)-.375f*float(nearby)-6)/42,0.f,1.f);
    };
    struct Region { float normal=0, inverted=0; int edges=0; };
    std::array<Region,12> regions{};
    struct Tile { float difference=0; int n=0; };
    std::array<Tile,((w+15)/16)*((h+15)/16)> tiles{};
    for (int y=2;y<h-2;++y) for (int x=2;x<w-2;++x) {
        const int i=y*w+x, j=(h-1-y)*w+x;
        for (int step:{1,w}) {
            const int opposite=step==w ? -w : 1;
            const float a=q(i),b=q(i+step);
            if (!(a>=0 && a<=1 && b>=0 && b<=1)) continue;
            const float slope=std::max(std::abs(a-q(i-step)),std::abs(b-q(i+2*step)));
            if (std::abs(a-b)<std::max({.00005f,.27f*std::max(a,b),1.5f*slope})) continue;
            if (alpha && (std::max({grid[i].extra,grid[i+step].extra,
                                    grid[j].extra,grid[j+opposite].extra})>>24)>=40)
                continue;
            const float u=score(i,step), f=score(j,opposite);
            auto& region=regions[(y*3/h)*4+x*4/w];
            region.normal+=u;
            region.inverted+=f;
            ++region.edges;
            r.upright+=u;
            r.flipped+=f;
            ++r.edges;
            auto& tile=tiles[(y/16)*((w+15)/16)+x/16];
            tile.difference+=u-f;
            ++tile.n;
        }
    }
    // Keep the original global decision for calibration. Only the live
    // depth survey may use these independent local measurements.
    for (unsigned i=0;i<regions.size();++i) {
        const auto& z=regions[i];
        if (z.edges<16 || std::max(z.normal,z.inverted)<.30f*z.edges ||
            std::abs(z.normal-z.inverted)<.16f*z.edges) continue;
        auto& side=z.normal>z.inverted ? r.normal_regions : r.inverted_regions;
        side.mask|=1u<<i;
        side.edges+=z.edges;
    }
    for (const auto& tile:tiles) {
        if (tile.n<3 || std::abs(tile.difference)<.12f*float(tile.n)) continue;
        if (tile.difference>0) ++r.upright_tiles;
        else ++r.flipped_tiles;
    }
    if (r.edges) {
        r.upright/=float(r.edges);
        r.flipped/=float(r.edges);
    }
    const bool flip=r.flipped>r.upright;
    const int win=flip ? r.flipped_tiles : r.upright_tiles;
    const int lose=flip ? r.upright_tiles : r.flipped_tiles;
    if (r.edges>=100 && win>=8 && win>=3*lose &&
        std::max(r.flipped,r.upright)>=.24f && std::abs(r.flipped-r.upright)>=.12f)
        r.flip_y=flip;
    return r;
}

LayerAnalysis analyse_layers(const FrameData& f) {
    const auto pixels=size_t(f.width)*f.height;
    if (!pixels || !f.depth_width || !f.depth_height || f.rgba.size()!=pixels*4 ||
        f.depth.size()!=size_t(f.depth_width)*f.depth_height ||
        (!f.clean.empty() && f.clean.size()!=pixels*4) ||
        (!f.layer.empty() && f.layer.size()!=pixels*4)) return {};
    const auto source=!f.clean.empty()?LayerSource::Clean:
                      !f.layer.empty()?LayerSource::Alpha:LayerSource::Composite;
    std::vector<LayerPoint> grid(w*h);
    for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x) {
        const auto at=[&](unsigned width,unsigned height) {
            return (2*y+1)*height/(2*h)*width+(2*x+1)*width/(2*w);
        };
        const auto c=at(f.width,f.height)*4;
        const auto sample=[&](const std::vector<uint8_t>& data,bool pq) {
            uint32_t v;
            std::memcpy(&v,&data[c],4);
            return pq ? probe_colour_pq10(v) : v;
        };
        const bool pq=f.color_space==ColorSpace::Pq;
        auto& p=grid[y*w+x];
        p.whole=sample(f.rgba,pq);
        if (source==LayerSource::Clean) p.extra=sample(f.clean,pq);
        if (source==LayerSource::Alpha) p.extra=sample(f.layer,false);
        p.depth=f.depth[at(f.depth_width,f.depth_height)];
    }
    return analyse_layers(grid,source,f.layout.reversed,f.color_space==ColorSpace::Sdr);
}

std::string LayerAnalysis::report() const {
    std::ostringstream s;
    s<<std::fixed<<std::setprecision(3)<<"Layer analysis: "<<edges<<" edges, upright "<<upright
     <<" ("<<upright_tiles<<" tiles), flip Y "<<flipped<<" ("<<flipped_tiles<<" tiles), "
     <<(!flip_y?"undecided":*flip_y?"flip Y":"upright")<<", HUD "<<100*coverage
     <<"%, "<<white_samples<<" blend probes, encoded "<<encoded_error<<", linear "<<linear_error
     <<", "<<(!linear?"undecided":*linear?"linear":"encoded");
    return s.str();
}

void LayerVotes::add(std::optional<bool> vote) {
    if (vote) *vote ? ++yes : ++no;
}
std::optional<float> LayerVotes::consensus() const {
    if (std::max(yes,no)<4 || std::max(yes,no)<4*std::min(yes,no)) return {};
    return yes>no ? 1.f : 0.f;
}
void LayerHistory::Decision::consider(std::optional<bool> vote,bool& selected) {
    if (!vote) { streak=0; return; }
    streak=*vote ? std::max(streak,0)+1 : std::min(streak,0)-1;
    if (std::abs(streak)>=(locked?5:3)) {
        selected=*vote;
        locked=true;
        streak=0;
    }
}
void LayerHistory::reset(LayerChoice initial) {
    depth_={}; blend_={}; choice_=initial;
}
LayerChoice LayerHistory::observe(const LayerAnalysis& a) {
    depth_.consider(a.flip_y,choice_.flip_y);
    blend_.consider(a.linear,choice_.linear);
    return choice_;
}
} // namespace sj3d
