// Read-only experiments on completed survey grids. Runs in the engine's
// diagnostic worker or the offline reader, never in the capture add-on.
#pragma once
#include "apps/relative_grid.h"
#include "core/depth_votes.h"
#include <vector>

namespace sj3d {
struct WidePeak {
    float best=-1;
    int x=0,y=0;
    unsigned least=~0u;
    void consider(int dx,int dy,float sum,unsigned count) {
        least=std::min(least,count);
        const float score=count?sum/count:0.f;
        if(score>best) { best=score; x=dx; y=dy; }
    }
    bool wins(float centre) const { return least>=100 && centre>best; }
};
struct WideGrid {
    static constexpr int radius=8,side=2*radius+1;
    struct Bin {float sum[2]{}; unsigned count[2]{};};
    std::array<Bin,side*side> bins{};
    WidePeak peak[2]{};
    bool checked=false;
    const Bin& at(int dx,int dy) const {return bins[(dy+radius)*side+dx+radius];}

    // Match explicit clamped Z translation, including at the frame boundary.
    // The mask stays in image coordinates. Both views share the edge scan.
    void measure(const ProbeGrid& g) {
        constexpr int W=kProbeWidth,H=kProbeHeight;
        const auto& pixels=g.pixels;
        const auto z=[&](int x,int y) {
            const float d=pixels[std::clamp(y,0,H-1)*W+std::clamp(x,0,W-1)].depth;
            return g.tag.reversed?d:1-d;
        };
        struct Cell {float score; bool visible,outside;};
        std::vector<Cell> cells(2*W*H);
        bins={}; peak[0]={}; peak[1]={};
        const auto delta=[](uint32_t a,uint32_t b){
            int d=0;
            for(int s:{0,8,16}) d=std::max(d,std::abs(int(a>>s&255)-int(b>>s&255)));
            return d;
        };
        // Keep horizontal and vertical contributions in the exact row order
        // of compare_grid. A negative slope sample at the mask edge vetoes
        // the whole four-point stencil.
        struct Edge {int x,y;};
        std::vector<Edge> edges;
        edges.reserve(4096);
        for(int y=2-radius;y<H-2+radius;++y) for(int x=2-radius;x<W-2+radius;++x) {
            const float a=z(x,y);
            if(!(a>=0 && a<=1)) continue;
            for(int axis=0;axis<2;++axis) {
                const int dx=1-axis,dy=axis;
                const float b=z(x+dx,y+dy);
                if(!(b>=0 && b<=1)) continue;
                const float slope=std::max(std::abs(a-z(x-dx,y-dy)),std::abs(b-z(x+2*dx,y+2*dy)));
                if(std::abs(a-b)>=std::max({.00005f,.27f*std::max(a,b),1.5f*slope}))
                    edges.push_back({2*x+axis,y});
            }
        }
        for(int y=2;y<H-2;++y) for(int x=2;x<W-2;++x) for(int axis=0;axis<2;++axis) {
            const int i=y*W+x,j=(H-1-y)*W+x,d=axis?W:1,opp=axis?-W:1;
            auto& cell=cells[2*i+axis];
            if(g.tag.alpha && (std::max({pixels[i].extra,pixels[i+d].extra,
               pixels[j].extra,pixels[j+opp].extra})>>24)>=40) continue;
            const int p=g.tag.flip?j:i,step=g.tag.flip?opp:d;
            const auto l=pixels[p].whole,r=pixels[p+step].whole;
            const float e=float(delta(l,r));
            const float around=.375f*(delta(pixels[p-step].whole,l)+delta(r,pixels[p+2*step].whole));
            cell.score=e>=3?std::max(0.f,(e-around)/(e+around)):0.f;
            cell.visible=true;
            const int xmax=x+2*(1-axis),ymax=g.tag.flip?H-1-y+axis:y+2*axis;
            cell.outside=xmax<W/2 || ymax<4*H/5;
        }
        for(const auto& e:edges) {
            const int axis=e.x&1,x=(e.x-axis)/2,y=e.y;
            const int left=std::max(-radius,x-(W-3)),right=std::min(radius,x-2);
            const int top=std::max(-radius,y-(H-3)),bottom=std::min(radius,y-2);
            for(int dy=top;dy<=bottom;++dy) {
                auto* row=bins.data()+(dy+radius)*side+radius;
                const int base=2*((y-dy)*W+x)+axis;
                for(int dx=left;dx<=right;++dx) {
                    const auto& cell=cells[base-2*dx];
                    if(!cell.visible) continue;
                    auto& b=row[dx];
                    b.sum[0]+=cell.score;
                    ++b.count[0];
                    if(cell.outside) { b.sum[1]+=cell.score; ++b.count[1]; }
                }
            }
        }
        for(int dx=-radius;dx<=radius;++dx) for(int dy=-radius;dy<=radius;++dy) if(dx || dy) {
            const auto& b=at(dx,dy);
            for(int i=0;i<2;++i) peak[i].consider(dx,dy,b.sum[i],b.count[i]);
        }
        checked=true;
    }
    bool matches(const GridComparison& c,unsigned flip,int region) const {
        const auto& centre=at(0,0);
        const auto n=centre.count[region];
        return checked && n && n==c.at[0].edges &&
               std::abs(c.at[0].relative[flip]-centre.sum[region]/n)<.000001f;
    }
};

struct SpatialChecks {
    GridComparison outside;
    WideGrid wide;
    bool both=false,consistent=false,frame=false,strict=false;
    // The whole picture is centred but the part outside the HUD corner has
    // no unique peak. That neither confirms nor contradicts the depth.
    bool quiet=false;
    SpatialChecks(const ProbeGrid& g,const GridComparison& full):outside(compare_grid(g,true)) {
        const unsigned flip=g.tag.flip;
        const bool whole=RelativeVote(full,flip).aligned;
        both=whole && RelativeVote(outside,flip).aligned;
        quiet=whole && !both;
        if(!both) return;
        wide.measure(g);
        consistent=wide.matches(full,flip,0) && wide.matches(outside,flip,1);
        frame=consistent && wide.peak[0].wins(full.at[0].relative[flip]);
        strict=frame && wide.peak[1].wins(outside.at[0].relative[flip]);
    }
    std::string report(const ProbeTag& t) const {
        char text[512];
        const auto& a=wide.peak[0]; const auto& b=wide.peak[1];
        std::snprintf(text,sizeof text,
            "Depth wide: picture %llu tick %llu R%llu #%llu generation %u epoch %llu "
            "radius 8 status %s full %d/%d/%.6f min %u outside %d/%d/%.6f min %u peak2d %u frame %u strict %u",
            t.picture,t.tick,t.resource,t.token,t.generation,t.epoch,
            !both?"skipped":consistent?"checked":"invalid",a.x,a.y,a.best,both?a.least:0,
            b.x,b.y,b.best,both?b.least:0,
            unsigned(consistent && wide.at(0,0).sum[0]/wide.at(0,0).count[0]>a.best &&
                     wide.at(0,0).sum[1]/wide.at(0,0).count[1]>b.best),
            unsigned(frame),unsigned(strict));
        return text;
    }
};

// The live state is input only. Never infer continuity from an archive of
// selected grids: missing measurements could interrupt any candidate run.
class GridAssist {
    struct Series {
        uint64_t ticks[3]{};
        unsigned n=0;
        bool step(bool good,uint64_t now) {
            if(!good) { n=0; return false; }
            while(n && (n==3 || now-ticks[0]>=uint64_t(DepthVotes::trust_ms))) {
                for(unsigned i=1;i<n;++i) ticks[i-1]=ticks[i];
                --n;
            }
            ticks[n++]=now;
            return n==3;
        }
    };
    ProbeTag previous_{};
    uint64_t anchor_=0;
    Series local_,strict_;
    bool local_hit_=false,strict_hit_=false;
    // Sampling jitter repeats over a few originals and the survey beats with
    // it: the same still wall can be strict on even phases only. Count the
    // confirmations over a bounded window. A quiet reply adds nothing, a
    // contradiction erases everything.
    struct Paced {
        static constexpr unsigned window=8,needed=3;
        uint64_t ticks[window]{};
        bool good[window]{};
        unsigned n=0;
        bool step(bool strict,bool quiet,uint64_t now) {
            if(!strict && !quiet) { n=0; return false; }
            while(n && (n==window || now-ticks[0]>=uint64_t(DepthVotes::trust_ms))) {
                for(unsigned i=1;i<n;++i) { ticks[i-1]=ticks[i]; good[i-1]=good[i]; }
                --n;
            }
            ticks[n]=now; good[n++]=strict;
            unsigned votes=0;
            for(unsigned i=0;i<n;++i)votes+=good[i];
            return strict && votes>=needed;
        }
    } paced_;
    bool same(const ProbeTag& t) const {
        const auto& p=previous_;
        return t.token==p.token && t.resource==p.resource && t.epoch==p.epoch &&
            t.generation==p.generation && t.site==p.site && t.reversed==p.reversed &&
            t.flip==p.flip && t.alpha==p.alpha && t.width==p.width && t.height==p.height &&
            t.dw==p.dw && t.dh==p.dh && t.format==p.format && t.view==p.view &&
            t.space==p.space && t.raw_space==p.raw_space &&
            t.picture>p.picture && t.tick>=p.tick;
    }
public:
    void gap() { *this={}; }
    struct Result {
        uint64_t anchor;
        unsigned local,strict;
        bool first_local,first_strict;
        const char* status;
        bool paced=false;
        std::string report(const ProbeTag& t) const {
            char line[320];
            std::snprintf(line,sizeof line,
                "Depth assist: picture %llu tick %llu R%llu #%llu generation %u epoch %llu "
                "state %s anchor %llu local %u strict %u first-local %u first-strict %u paced %u",
                t.picture,t.tick,t.resource,t.token,t.generation,t.epoch,status,anchor,local,strict,
                unsigned(first_local),unsigned(first_strict),unsigned(paced));
            return line;
        }
    };
    Result observe(const ProbeTag& t,bool local,bool strict,bool quiet=false) {
        if(!same(t)) gap();
        previous_=t;
        if(!t.valid() || t.dark) {
            gap();
            return {0,0,0,false,false,t.dark?"dark":"invalid"};
        }
        if(t.live()) {
            const auto old=anchor_;
            if(t.vote() && t.state==uint32_t(GeometryState::Validated)) anchor_=t.picture;
            local_=strict_={};
            paced_={};
            local_hit_=strict_hit_=false;
            return {anchor_,0,0,false,false,old?"live":anchor_?"proven":"unproven"};
        }
        if(!anchor_) return {0,0,0,false,false,"unproven"};
        const bool a=local_.step(local,t.tick),b=strict_.step(local && strict,t.tick);
        Result r{anchor_,local_.n,strict_.n,a && !local_hit_,b && !strict_hit_,"observing",
                 paced_.step(local && strict,quiet,t.tick)};
        local_hit_|=a; strict_hit_|=b;
        return r;
    }
};
} // namespace sj3d
