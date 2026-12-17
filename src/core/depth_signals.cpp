#include "core/depth_signals.h"
#include "core/depth_cloud.h"
#include "core/conviction.h"
#include "core/surface_memory.h"
#include "core/probe_grid.h"
#include <algorithm>
#include <bit>
#include <bitset>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <new>

namespace sj3d {
namespace {
constexpr int w=kSignalWidth,h=kSignalHeight;
constexpr uint64_t kOutOfSight=1500;   // ms without a depth that a belief may outlive
bool same_view(const SignalFrame& a,const SignalFrame& b) {
    return a.generation==b.generation && a.source.epoch==b.source.epoch &&
           a.width==b.width && a.height==b.height && a.format==b.format && a.space==b.space;
}
bool adjacent(const SignalFrame& a,const SignalFrame& b) {
    return a.picture && a.picture+1==b.picture && same_view(a,b) &&
           b.tick>=a.tick && b.tick-a.tick<=100;
}
bool same_source(const SignalFrame& a,const SignalFrame& b) {
    return same_view(a,b) && a.dw==b.dw && a.dh==b.dh &&
           a.source.resource==b.source.resource && a.source.token==b.source.token &&
           a.source.reversed==b.source.reversed && a.source.flip==b.source.flip;
}
bool reference(const SignalFrame& a,const SignalFrame& b) {
    return a.picture && a.picture<b.picture && same_source(a,b) && b.tick>=a.tick &&
           b.tick-a.tick<=1500;
}
int delta(uint32_t a,uint32_t b) {
    int peak=0;
    for (unsigned shift:{0u,8u,16u})
        peak=std::max(peak,std::abs(int((a>>shift)&255)-int((b>>shift)&255)));
    return peak;
}
float z(const SignalPixel& p,bool reversed) {
    if (!(p.z>=0 && p.z<=1)) return -1; // also rejects NaNs
    return reversed ? p.z : 1-p.z;
}
// A signed depth boundary, independent of colour. Exclude invalid samples.
int boundary(float a,float b) {
    if (a<0 || b<0 || std::abs(a-b)<std::max(.00005f,.27f*std::max(a,b))) return 0;
    return a>b ? 1 : -1;
}
struct Match {
    int count=0;
    float sum=0;
    float mean() const { return count>=12 ? sum/count : -1.f; }
};
bool masked(const SignalPixel* c,int i,int step) {
    return c && ((c[i].rgb | c[i+step].rgb | c[i-step].rgb | c[i+2*step].rgb)>>24)!=0;
}
// Local sharpness in 8-bit RGB levels. Keep both absolute and contrast-
// relative responses. Noise or a uniform image cannot earn a relative match.
void observe(Match& m,const SignalPixel* c,int i,int step,float* relative=nullptr,float* contrast=nullptr) {
    if (!c) return;
    const auto a=c[i].rgb,b=c[i+step].rgb,l=c[i-step].rgb,r=c[i+2*step].rgb;
    const float edge=float(delta(a,b));
    const float surround=.375f*(delta(l,a)+delta(b,r));
    ++m.count;
    m.sum+=std::clamp((edge-surround-6.f)/42.f,0.f,1.f);
    if (contrast) *contrast+=edge;
    if (relative && edge>=3) *relative+=std::max(0.f,(edge-surround)/(edge+surround));
}
// Equal velocity does not prove registration. Compare the current colour
// response at Z edges against translations in the same 17x17 neighbourhood
// as the offline strict check. Fixed support keeps competitors comparable.
// Only run this after the independent displacement estimates agree.
template<bool exhaustive,bool strict=false>
bool registration_sample(const SignalGrid& grid,bool rev,bool flip,bool& sampled,unsigned omit=0) {
    // The sample is stratified by tile. The exact pass must not drop
    // any boundary, so share its fixed budget across the whole picture.
    // Groups below are still assigned from the original coordinates.
    constexpr unsigned capacity=exhaustive ? 12*256 : 64;
    constexpr unsigned sectors=exhaustive ? 1 : 12;
    struct Sector { unsigned count=0; uint16_t points[capacity]{}; };
    Sector cells[sectors]{};
    uint8_t score[2*w*h]{};
    constexpr int radius=8, border=radius+2;
    const auto* p=grid.data();
    for (int y=2;y<h-2;++y) for (int x=2;x<w-2;++x) {
        const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
        for (int axis=0;axis<2;++axis) {
            const int d=axis?w:1,step=flip && axis?-w:d;
            if (masked(p,j,step)) continue;
            if(omit) {
                const auto excluded=[&](int m) {return omit&(1u<<((m/w/30)*4+(m%w)/40));};
                if(excluded(j-step) || excluded(j) || excluded(j+step) || excluded(j+2*step))continue;
            }
            const int k=2*i+axis;
            const int c=delta(p[j].rgb,p[j+step].rgb);
            if (c>=3) {
                const int side=3*(delta(p[j-step].rgb,p[j].rgb)+delta(p[j+step].rgb,p[j+2*step].rgb));
                score[k]=uint8_t(std::max(0,8*c-side)*255/(8*c+side));
            }
            if (x<border || y<border || x>=w-border || y>=h-border ||
                !boundary(z(p[i],rev),z(p[i+d],rev))) continue;
            auto& cell=cells[exhaustive ? 0 : (y*3/h)*4+x*4/w];
            const unsigned count=++cell.count;
            if (count>capacity) {
                sampled=true;
                if constexpr (exhaustive) return false; // no partial second vote
            }
            const auto idx=count<=capacity ? count-1 : (uint32_t(k)*2654435761u)%count;
            if (idx<capacity) cell.points[idx]=uint16_t(k);
        }
    }
    // Two interleaved sets of regions must independently prefer the
    // centre, without the lower-right UI area. This still tests both
    // sides when a featureless wall occupies one half of the frame.
    struct Group {
        uint16_t points[sectors*capacity];
        unsigned count=0,centre=0;
        unsigned sum(const uint8_t* scores,int offset) const {
            unsigned result=0;
            for (unsigned i=0;i<count;++i) result+=scores[points[i]+offset];
            return result;
        }
    };
    Group groups[3];
    for (const auto& cell:cells) for (unsigned j=0;j<std::min(capacity,cell.count);++j) {
        const auto i=cell.points[j];
        const int x=(i/2)%w,y=(i/2)/w;
        const bool corner=x>=w/2 && (flip?h-1-y:y)>=4*h/5;
        auto& group=groups[corner?2:(x*4/w+y*3/h)%2];
        group.points[group.count++]=i;
        group.centre+=score[i];
    }
    const auto& [a,b,corner]=groups;
    const unsigned outside=a.count+b.count,centre=a.centre+b.centre+corner.centre;
    if (!a.centre || !b.centre || outside<100 || (a.centre+b.centre)*100<16*255*outside ||
        centre*100<16*255*(outside+corner.count)) return false;
    for (int dy=-radius;dy<=radius;++dy) for (int dx=-radius;dx<=radius;++dx) {
        if (!dx && !dy) continue;
        const int offset=2*(dy*w+dx);
        const auto first=a.sum(score,offset);
        if (first>a.centre) return false;
        const auto second=b.sum(score,offset);
        if (second>b.centre) return false;
        const auto total=first+second+corner.sum(score,offset);
        if (total>centre || (strict && (total==centre || first+second==a.centre+b.centre))) return false;
    }
    return true;
}
bool registered(const SignalGrid& grid,bool rev,bool flip,bool verify=false) {
    bool sampled=false;
    if (registration_sample<false>(grid,rev,flip,sampled)) return true;
    if (!verify || !sampled) return false;
    // On an established track a sub-sample can miss an edge e.g. when
    // crossing a tile boundary. Only an exhaustive second vote can overturn
    // it. Keep the two checkerboards, all competitors and the full-frame veto.
    bool incomplete=false;
    return registration_sample<true>(grid,rev,flip,incomplete) && !incomplete;
}
// Fine blocks have their own sampling centres. Only compare equal physical
// footprints, never the rank in the saliency list. A masked or incomplete
// six-texel neighbourhood contributes to neither side of the challenge.
bool aurea_valid(const AureaGrid& grid) {
    std::bitset<AureaBlock::cols*AureaBlock::rows> seen;
    bool end=false;
    for(const auto& b:grid) {
        if(!b.key) { end=true;continue; }
        if(end || !b.priority || b.key>seen.size() || seen[b.key-1])return false;
        for(const auto& p:b.pixels)if(!(p.z>=0 && p.z<=1))return false;
        seen.set(b.key-1);
    }
    return seen.any();
}
void aurea_measure(const AureaGrid& now,const AureaGrid* old,const SignalFrame& info,AureaReport& r) {
    constexpr int width=AureaBlock::width,height=AureaBlock::height;
    const auto valid=[](const SignalPixel* g,int i,int d) {
        return !masked(g,i-d,d) && !masked(g,i+d,d) &&
               g[i].z>=0 && g[i].z<=1 && g[i+d].z>=0 && g[i+d].z<=1;
    };
    for(unsigned k=0;k<now.size();++k) {
        const auto& b=now[k];
        if(!b.key)break;
        ++r.blocks;
        const auto* p=b.pixels.data();
        const auto* q=old ? cloud::previous_block(*old,b.key) : nullptr;
        if(q)++r.paired;
        const int x0=int((b.key-1)%AureaBlock::cols)*width,y0=int((b.key-1)/AureaBlock::cols)*height;
        struct Peak {
            unsigned n=0,moved=0;
            float centre=0,minus=0,plus=0,own=0,other=0;
            void add(const SignalPixel* g,int i,int d,float value) {
                ++n;
                centre+=value;
                minus+=response_at(g,i-d,d);
                plus+=response_at(g,i+d,d);
            }
            static float response_at(const SignalPixel* g,int i,int d) {
                float score=0;
                Match unused;
                observe(unused,g,i,d,&score);
                return score;
            }
            bool peak() const { return n>=12 && centre>std::max(minus,plus); }
            bool wins() const { return peak() && moved>=3 && own>other; }
        } past,current;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            if(x0+x>=w && (info.source.flip?2*h-1-y0-y:y0+y)>=8*h/5)continue;
            const int i=y*width+x;
            for(int d:{1,width}) {
                const int u=d==1?x:y;
                if(u<2 || u+3>=(d==1?width:height))continue;
                if(!valid(p,i,d) || (q && !valid(q,i,d)))continue;
                const bool rev=info.source.reversed;
                const auto edge=[&](const SignalPixel* g) {
                    return boundary(z(g[i],rev),z(g[i+d],rev));
                };
                const int a=q?edge(q):0,c=edge(p);
                if(!a && !c)continue;
                const float before=q?Peak::response_at(q,i,d):0,after=Peak::response_at(p,i,d);
                if(c)current.add(p,i,d,after);
                if(a)past.add(q,i,d,before);
                if(!q || a==c)continue;
                if(a){++past.moved;past.own+=before;past.other+=after;}
                if(c){++current.moved;current.own+=after;current.other+=before;}
            }
        }
        r.edges+=current.n;
        if(current.peak())r.peaks|=1u<<k;
        if(past.wins() && current.wins()) {
            r.confirmed|=1u<<k;
            r.regions|=1u<<b.region();
        }
    }
}

// An opening with little colour change may be a sampling ambiguity.
// Require each disputed region to resolve it independently on this
// original. Match the moving edges to their own RGB in both directions,
// and compare the current peak to both neighbours along the edge normal.
bool local_peak(const SignalGrid& old,const SignalGrid& now,bool rev,bool flip,unsigned mask) {
    for(;mask;mask&=mask-1) {
        const int k=std::countr_zero(mask),x0=k%4*w/4,y0=k/4*h/3;
        struct Change { int n=0; float own=0,other=0; };
        Change before,after;
        int n=0;
        float centre=0,minus=0,plus=0;
        for(int y=std::max(3,y0);y<std::min(h-3,y0+h/3);++y)
            for(int x=std::max(3,x0);x<std::min(w-3,x0+w/4);++x) {
                if(x>=w/2 && (flip?h-1-y:y)>=4*h/5)continue;
                const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
                for(int d:{1,w}) {
                    const int step=flip && d==w?-w:d;
                    const int a=boundary(z(old[i],rev),z(old[i+d],rev));
                    const int b=boundary(z(now[i],rev),z(now[i+d],rev));
                    if((!a && !b) || masked(old.data(),j,step) || masked(now.data(),j,step) ||
                       masked(now.data(),j-step,step) || masked(now.data(),j+step,step))continue;
                    const auto score=[&](const SignalGrid& g,int pos) {
                        Match ignored;
                        float rel=0;
                        observe(ignored,g.data(),pos,step,&rel);
                        return rel;
                    };
                    const float prior=score(old,j),current=score(now,j);
                    if(b) {
                        ++n;
                        centre+=current;
                        minus+=score(now,j-step);
                        plus+=score(now,j+step);
                    }
                    if(a==b)continue;
                    if(a){++before.n;before.own+=prior;before.other+=current;}
                    if(b){++after.n;after.own+=current;after.other+=prior;}
                }
            }
        if(n<12 || centre<=std::max(minus,plus))return false;
        if(before.n<3 || after.n<3 || before.own<=before.other || after.own<=after.other)return false;
    }
    return true;
}
// A causal two-way challenge. On each colour, compare the response at
// its own Z contours with the response at the other original's contours.
// Both orders must win, including the older original. This also rejects
// a global exposure change and a static silhouette. No future RGB needed.
bool synchronous(const SignalGrid& old,const SignalGrid& now,bool rev,bool flip,unsigned omit=0) {
    const SignalPixel* grids[]={old.data(),now.data()};
    unsigned n[2]{},strength[2]{};
    float match[2][2]{};
    for (int y=2;y<h-2;++y) for (int x=2;x<w-2;++x) {
        const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
        for (const int step:{1,w}) {
            const int d=flip && step==w?-step:step;
            if(omit) {
                const auto excluded=[&](int m) {return omit&(1u<<((m/w/30)*4+(m%w)/40));};
                if(excluded(i-step) || excluded(i) || excluded(i+step) || excluded(i+2*step))continue;
            }
            const bool edge[]={boundary(z(old[i],rev),z(old[i+step],rev))!=0,
                               boundary(z(now[i],rev),z(now[i+step],rev))!=0};
            if ((!edge[0] && !edge[1]) || masked(grids[0],j,d) || masked(grids[1],j,d)) continue;
            for (int k=0;k<2;++k) if (edge[k]) {
                ++n[k];
                strength[k]+=delta(grids[k][j].rgb,grids[k][j+d].rgb);
                for (int c=0;c<2;++c) {
                    Match unused;
                    observe(unused,grids[c],j,d,&match[k][c]);
                }
            }
        }
    }
    return n[0]>=100 && n[1]>=100 && strength[0]>=3*n[0] && strength[1]>=3*n[1] &&
        match[0][0]*n[1]>match[1][0]*n[0] && match[1][1]*n[0]>match[0][1]*n[1];
}
// Compare against the fixed proven original. Adjacent non-negative floats
// have adjoining encodings, irrespective of the Z convention. A rolling
// comparison here would allow a slow drift away from the trusted surface.
using cloud::same_sample;
bool same_colour(uint32_t a,uint32_t b) {
    return !((a|b)>>24) && (a==b || delta(a,b)<=2);
}
bool stationary(const SignalGrid& last,const SignalGrid& now,bool rev,bool flip) {
    bool changed=false;
    for (size_t i=0;i<now.size();++i) {
        if (!same_sample(now[i].z,last[i].z) || !same_colour(now[i].rgb,last[i].rgb)) return false;
        changed|=now[i].rgb!=last[i].rgb;
    }
    return !changed || registered(now,rev,flip);
}
// A global peak can be carried by one half while the other half still
// contains the preceding Z. Compare corresponding tiles, independently.
// A flat surface with moving texture has no boundary to contradict.
bool frozen_region(const SignalGrid& old,const SignalGrid& now,bool rev,bool flip) {
    // A crisp edge can stay well aligned even if an entire part of Z
    // belongs to the preceding original. Look for an unchanged depth field
    // over a substantial area with changing RGB. On a textured plane the
    // samples have no variation in Z, so there is no evidence of a freeze.
    // This veto is independent of the votes on moving contours elsewhere.
    for (int y0:{0,h/4,h/2}) for (int x0:{0,w/4,w/2}) {
        bool same=true,changed=false,nonuniform=false;
        const float initial=old[y0*w+x0].z;
        for (int y=y0;same && y<y0+h/2;++y) for (int x=x0;x<x0+w/2;++x) {
            const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
            if (!same_sample(old[i].z,now[i].z)) { same=false; break; }
            nonuniform|=old[i].z!=initial;
            if (!changed && !((old[j].rgb|now[j].rgb)>>24))
                changed=!same_colour(old[j].rgb,now[j].rgb);
        }
        if (same && nonuniform && changed) return true;
    }
    for (int row=0;row<3;++row) for (int col=0;col<4;++col) {
        const int x0=col*w/4,x1=(col+1)*w/4,y0=row*h/3,y1=(row+1)*h/3;
        bool same_z=true,same_rgb=true;
        for (int y=y0;y<y1 && (same_z || same_rgb);++y)
            for (int x=x0;x<x1 && (same_z || same_rgb);++x) {
                const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
                same_z&=same_sample(old[i].z,now[i].z);
                // A dark moving edge can change by a single level. Only
                // bit-identical colour establishes a frozen tile.
                same_rgb&=old[j].rgb==now[j].rgb;
            }
        if (same_z==same_rgb) continue;
        int before=0,after=0;
        for (int y=y0;y<y1-1;++y) for (int x=x0;x<x1-1;++x) {
            const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
            for (int d:{1,w}) {
                const int step=flip && d==w?-w:d;
                const int prior=boundary(z(old[i],rev),z(old[i+d],rev));
                const int current=boundary(z(now[i],rev),z(now[i+d],rev));
                if (same_rgb && prior!=current && delta(old[j].rgb,old[j+step].rgb)>=3) return true;
                if (same_z && prior) {
                    before+=delta(old[j].rgb,old[j+step].rgb);
                    after+=delta(now[j].rgb,now[j+step].rgb);
                }
            }
        }
        if (before>0 && 2*after<before) return true;
    }
    return false;
}
// A rigidly transported image cannot explain a change of surface under
// the same pixels. Check the entire overlap, independently of the sparse
// voting patches. Do not equate an ambiguous flat patch with a translation.
bool conflicting_surface(const SignalGrid& old,const SignalGrid& now,bool rev,bool flip) {
    constexpr int radius=3;
    bool conflict=false;
    for (int dy=-radius;dy<=radius;++dy) for (int dx=-radius;dx<=radius;++dx) {
        const int offset=dy*w+dx;
        bool same=true,changed=false;
        for (int y=radius;same && y<h-radius;++y) for (int x=radius;x<w-radius;++x) {
            const int i=y*w+x;
            const int j=flip?(h-1-y)*w+x:i;
            if (!same_colour(old[j+(flip?-dy*w+dx:offset)].rgb,now[j].rgb)) { same=false; break; }
            if (!changed) changed=boundary(z(old[i+offset],rev),z(now[i],rev))!=0;
        }
        // A featureless axis can have several equivalent displacements.
        if (same && !changed) return false;
        conflict|=same;
    }
    return conflict;
}
} // namespace

const char* follow_name(FollowResult result) {
    switch (result) {
    case FollowResult::Identity: return "identity";
    case FollowResult::Receipt: return "receipt";
    case FollowResult::Gap: return "gap";
    case FollowResult::Conflict: return "surface-conflict";
    case FollowResult::Motion: return "motion";
    case FollowResult::Registration: return "registration";
    case FollowResult::Timing: return "timing";
    case FollowResult::Building: return "building";
    case FollowResult::Ready: return "ready";
    case FollowResult::Moving: return "moving";
    case FollowResult::Still: return "still";
    case FollowResult::Mapped: return "map";
    case FollowResult::Believed: return "belief";
    case FollowResult::Preserved: return "preserved";
    default: return "missing";
    }
}

const char* cloud_name(CloudResult result) {
    switch (result) {
    case CloudResult::Seed: return "seed";
    case CloudResult::Gap: return "gap";
    case CloudResult::Sparse: return "sparse";
    case CloudResult::Singular: return "singular";
    case CloudResult::Pose: return "pose";
    case CloudResult::Overlap: return "overlap";
    case CloudResult::Colour: return "colour";
    case CloudResult::Alignment: return "alignment";
    case CloudResult::Conflict: return "conflict";
    case CloudResult::Building: return "building";
    case CloudResult::Ready: return "ready";
    case CloudResult::Still: return "still";
    case CloudResult::Accepted: return "accepted";
    default: return "off";
    }
}

// A fixed one-frame delay can fit the very same camera motion in both
// streams. Challenge each Z silhouette against BOTH colours, locally.
// The depth fit supplies camera motion, RGB can veto it, never create it.
static bool paired_edges(const SignalGrid& old,const SignalGrid& now,bool rev,bool flip,unsigned omit=0) {
    struct Evidence { int count=0,current=0,other=0; };
    Evidence tiles[12][2]{};
    const SignalGrid* grid[]={&old,&now};
    for(int y=2;y<h-2;++y)for(int x=2;x<w-2;++x) {
        const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
        auto& tile=tiles[y*3/h*4+x*4/w];
        for(int d:{1,w}) {
            const int step=flip && d==w?-w:d;
            if(omit&((1u<<((y/30)*4+x/40)) | (1u<<(((i+d)/w/30)*4+((i+d)%w)/40))))continue;
            const auto prior=boundary(z(old[i],rev),z(old[i+d],rev));
            const auto next=boundary(z(now[i],rev),z(now[i+d],rev));
            if(prior==next || masked(old.data(),j,step) || masked(now.data(),j,step))continue;
            for(int k=0;k<2;++k)if(k?next:prior) {
                auto& t=tile[k];
                auto contrast=[&](const SignalGrid& g){return std::min(32,delta(g[j].rgb,g[j+step].rgb));};
                t.current+=contrast(*grid[k]);
                t.other+=contrast(*grid[1-k]);
                ++t.count;
            }
        }
    }
    int wins[2]{},margin[2]{};
    for(const auto& tile:tiles)for(int k=0;k<2;++k) {
        const auto& t=tile[k];
        if(t.count<3)continue;
        if(t.other>2*t.current+t.count)return false;
        margin[k]+=t.current-t.other;
        if(t.current>t.other+t.count)++wins[k];
    }
    return wins[0]>=2 && wins[1]>=2 && margin[0]>0 && margin[1]>0;
}

// Fresh evidence below a texel of motion. The ICP fit used the 3x3 lattice.
// Test only the complementary lattice, in both directions. A plane must
// prefer the fitted twist to zero motion in its own sector. Every vote is
// carrier-local: a good floor cannot compensate for a contradictory wall.
static unsigned plane_motion(const SignalGrid& old,const SignalGrid& now,
                             const SignalFrame& f,const CloudProof& r) {
    if(!(r.scale>0))return 0;
    const cloud::View view{w*.5f,h*.5f*float(f.width)/float(f.height),r.scale,f.source.reversed,false};
    const cloud::Pose pose{{r.pitch,r.yaw,r.roll},{r.dx,r.dy,r.dz}};
    struct Costs { unsigned samples=0; double predicted=0,still=0; };
    Costs tiles[12][2]{};
    for(int y=2;y<h-2;y+=2)for(int x=2;x<w-2;x+=2) {
        if(!(x%3) && !(y%3))continue;
        const int i=y*w+x;
        if((old[i].rgb|now[i].rgb)>>24)continue;
        cloud::Point a,b;
        if(!view.plane(old,x,y,a) || !view.plane(now,x,y,b))continue;
        const auto qa=view.q(old[i]),qb=view.q(now[i]);
        if(qa<=.001f || qb<=.001f || cloud::same_sample(old[i].z,now[i].z))continue;
        const auto ray=view.ray(x,y),p=ray*(1/qa),q=ray*(1/qb);
        const auto forward=pose.apply(q);
        const auto v=p+pose.translation*(-1),d=v.cross(pose.rotation);
        const auto backward=v+d+d.cross(pose.rotation)*.5f;
        const unsigned k=(y/30)*4+x/40;
        auto measure=[&](Costs& c,cloud::Point n,cloud::Point prediction,cloud::Point fixed) {
            float u,vv;
            if(!view.project(prediction,u,vv) || std::abs(u-x)>.5f || std::abs(vv-y)>.5f)return;
            ++c.samples;
            c.predicted+=std::min(.012f,std::abs(n.dot(prediction)-1));
            c.still+=std::min(.012f,std::abs(n.dot(fixed)-1));
        };
        measure(tiles[k][0],a,forward,q);
        measure(tiles[k][1],b,backward,p);
    }
    unsigned mask=0;
    for(unsigned k=0;k<12;++k) {
        bool wins=true;
        for(const auto& c:tiles[k]) {
            if(c.samples<40 || c.still<=1.e-6*c.samples) {wins=false;continue;}
            if(c.predicted>c.still)return 0;
            wins&=2*c.predicted<c.still;
        }
        if(wins)mask|=1u<<k;
    }
    return cloud::distributed(mask) && (mask&0x111) && (mask&0x888) ? mask : 0;
}

// A disputed tile contributes no evidence to the other eleven. Require
// the full spatial search and the old/current temporal challenge again
// without its pixels, as well as a positive match on the intact image.
static bool outside_agrees(const SignalGrid& old,const SignalGrid& now,bool rev,unsigned bit) {
    if(std::popcount(bit)>2 || (bit&~0xfffu))return false;
    bool truncated=false;
    const auto reg=cloud::registration(now,rev,false);
    if((reg.displaced[0]|reg.displaced[1])&~bit)return false;
    return synchronous(old,now,rev,false) && registered(now,rev,false,true) &&
           paired_edges(old,now,rev,false,bit) && synchronous(old,now,rev,false,bit) &&
           registration_sample<true,true>(now,rev,false,truncated,bit) && !truncated;
}

// A provisional regional copy cannot borrow the motion of the rest of
// the picture. Check both channels independently, including dark tiles
// where a colour derivative can quantise to zero. A freshly duplicated
// edge line also reveals a shifted rectangle even on a smooth plane.
static bool local_copy_intact(const SignalGrid& old,const SignalGrid& now) {
    for(int k=0;k<12;++k) {
        const int x0=(k%4)*40,y0=(k/4)*30;
        bool rgb=false,z=false,textured=false,shaped=false;
        const int base=y0*w+x0;
        for(int y=y0;y<y0+30 && !(rgb&&z);++y)for(int x=x0;x<x0+40;++x) {
            const int i=y*w+x;
            z|=old[i].z!=now[i].z;
            rgb|=!((old[i].rgb|now[i].rgb)>>24) && old[i].rgb!=now[i].rgb;
            textured|=old[i].rgb!=old[base].rgb;
            shaped|=old[i].z!=old[base].z;
            if(rgb && z)break;
        }
        if((!rgb && textured) || (!z && shaped))return false;
        for(const int d:{1,w})for(const int sign:{-1,1}) {
            const int x=x0+(sign>0 && d==1?39:0),y=y0+(sign>0 && d==w?29:0);
            const int n=d==1?30:40,stride=d==1?w:1;
            const int len=d==1?w:h,pos=d==1?x:y;
            const bool edge=pos+sign<0 || pos+sign>=len;
            const auto duplicated=[&](int diff) {
                int changed=0;
                for(int s=0;s<n;++s) {
                    const int j=y*w+x+s*stride;
                    if(now[j].z!=now[j+diff].z)return false;
                    changed+=old[j].z!=old[j+diff].z &&
                             old[j-sign*d].z!=old[j-2*sign*d].z &&
                             (now[j-sign*d].z-now[j-2*sign*d].z)*
                             (now[j-2*sign*d].z-now[j-3*sign*d].z)>0;
                }
                return changed*2>n;
            };
            const auto back=-sign*d;
            if(duplicated(back) || duplicated(edge?back*(len-1):-back))return false;
            // Under perspective a plane is affine in inverse depth. A
            // displaced block can wrap rather than duplicate its last
            // column. Challenge a new line-wide jump in the first slope.
            int broken=0;
            for(int s=0;s<n;++s) {
                const int j=y*w+x+s*stride;
                const auto jump=[&](const SignalGrid& g) {
                    const auto other=j+back*(d==1?39:29);
                    const float first=g[j+back].z-g[j].z;
                    const float slope=g[j+2*back].z-g[j+back].z;
                    const float seam=g[j].z-g[other].z;
                    return first*slope<0 && std::abs(first)>2*std::abs(slope)
                        && std::abs(seam)<=2*std::abs(slope);
                };
                broken+=jump(now) && !jump(old);
            }
            if(broken*2>n)return false;
        }
    }
    return true;
}

// A changing GPU stamp alone does not disprove a cycle A -> B -> A.
// Keep only per-sector signatures. Equality may veto a provisional Map,
// never confirm one or supply pixels to the renderer.
bool SignalHistory::repeated_sector(const SignalGrid& g) {
    echoes_.fill(0);
    auto& current=prints_[cursor_];
    bool replay=false;
    for(int k=0;k<12;++k) {
        const int base=k/4*30*w+k%4*40;
        uint64_t hash=14695981039346656037ull;
        bool shaped=false;
        for(int y=0;y<30;++y)for(int x=0;x<40;++x) {
            const float z=g[base+y*w+x].z;
            shaped|=z!=g[base].z;
            hash=(hash^std::bit_cast<uint32_t>(z))*1099511628211ull;
        }
        // Uniform backgrounds carry no distinguishing shape. The
        // immediate predecessor is already checked by local_copy_intact.
        if(shaped)for(unsigned j=2;j<=filled_;++j)
            if(hash==prints_[(cursor_+prints_.size()-j)%prints_.size()][k]) {
                echoes_[j]|=1u<<k;
                replay=true;
            }
        current[k]=hash;
    }
    cursor_=unsigned((cursor_+1)%prints_.size());
    if(filled_<prints_.size())++filled_;
    return replay;
}

void SignalHistory::map_surfaces(const AureaGrid* detail) {
    const auto& a=frames_[previous_];
    const auto& b=frames_[last_];
    const auto& f=b.info;
    // Fail closed on every early return. A token change, missing receipt
    // or broken adjacency invalidates even the private regional history.
    rest_pair_=wake_pair_=false;
    const unsigned prior=map_run_;
    const auto previous=witness_.info;
    witness_.info={};
    auto memory=regions_;
    const auto isolated=memory.isolated;
    memory.isolated=0;
    const auto rebuilt=acquisition_;
    acquisition_={};
    const unsigned review=memory.review;
    const unsigned recheck=memory.recheck;
    memory.review=memory.recheck=0;
    const bool bad_reference=quarantine_;
    quarantine_=false;
    map_run_=0;
    regions_={};
    auto& result=proof_.cloud;
    const auto authorized=[](const SignalFrame& s) {
        return s.source.writer && s.source.resource && s.source.token && s.source.epoch &&
               s.generation && s.stamp && (s.follow!=FollowMode::Off || s.sampled);
    };
    const bool record=f.spatial && f.regional && authorized(f);
    if(!record || !same_source(a.info,f) || a.info.source.writer!=f.source.writer)
        cursor_=filled_=0;
    if(!authorized(f))return;
    result.result=CloudResult::Gap;
    if(f.stamp<=map_stamp_)return;
    map_stamp_=f.stamp;
    const bool replay=record && repeated_sector(b.grid);
    const bool paired=!bad_reference && authorized(a.info) && adjacent(a.info,f) &&
        same_source(a.info,f) && a.info.source.writer==f.source.writer && a.info.stamp<f.stamp;
    const auto* prior_detail=paired && detailed_ ? &detail_ : nullptr;
    if(detail)aurea_measure(*detail,prior_detail,f,result.aurea);
    auto identity=mapped_source_;
    // Resource is the capture lifetime identifier, never the COM address.
    // Remember only the approved physical source across token retirement.
    identity.source.token=f.source.token;
    if(f.follow==FollowMode::Admitted) {
        if(proof_.result==FollowResult::Conflict) { mapped_source_={};return; }
        mapped_source_=f;
    }
    if(!identity.stamp || !same_source(identity,f) || identity.source.writer!=f.source.writer) {
        result.result=CloudResult::Seed;
        return;
    }
    if(!paired)return;
    bool cleared=false;
    const bool active=f.follow==FollowMode::Map;
    // Map requests may already be queued when a veto arrives. Even a
    // good one can then only rebuild the private state, never publish.
    const bool spatial=f.regional && f.spatial && !f.source.flip &&
                       a.info.regional && a.info.spatial;
    rest_pair_=spatial && mapped_source_.source.token==f.source.token;
    wake_pair_=rest_pair_ && !replay;
    const bool request=active && prior==required;
    const bool retry=active && review && f.tick-memory.start<=100;
    if(retry)result.rechecked=review;
    bool identical=true;
    for(size_t i=0;i<b.grid.size();++i) {
        const auto& p=a.grid[i];
        const auto& q=b.grid[i];
        if(!(p.z>=0 && p.z<=1 && q.z>=0 && q.z<=1)) {
            result.result=CloudResult::Conflict;
            return;
        }
        identical&=p.z==q.z && p.rgb==q.rgb;
    }
    const bool rev=f.source.reversed,flip=f.source.flip;
    const bool hold=(f.follow==FollowMode::Maintain || f.follow==FollowMode::Continue) &&
                    a.info.follow==FollowMode::Admitted;
    const bool legacy_hold=f.follow==FollowMode::Maintain && proof_.maintained;
    if(!identical && (cloud::contradictory_patch(a.grid,b.grid,rev,flip) ||
       (legacy_hold && (frozen_region(a.grid,b.grid,rev,flip) || !cloud::registration(b.grid,rev,flip).local)))) {
        quarantine_=true;
        proof_.maintained=false;
        anchored_=false;
        proof_.result=FollowResult::Conflict;
        result.result=CloudResult::Conflict;
        return;
    }
    // A provisional spatial Map must demonstrate a fresh observation.
    // Even a new stamp cannot distinguish an exact RGB+Z replay from a
    // stopped camera here. Ordinary admitted/static rendering is separate.
    if(spatial && active && identical) {
        result.result=CloudResult::Still;
        return;
    }
    if(identical && prior==required) {
        // An identical frame may keep a proven map, never start one.
        result.result=CloudResult::Still;
        regions_=memory;
        map_run_=prior;
    } else {
        const bool history=request && adjacent(previous,a.info) && f.tick-previous.tick<=100 &&
                           previous_fit_.scale>0;
        auto fit=cloud::fit(a.grid,b.grid,f,legacy_hold,request?memory.persistent():0,result,
                            history?&witness_.grid:nullptr,&previous_fit_);
        // A bubble request is weaker than an ordinary prepared run. Keep
        // these copies isolated: a failed trial cannot fall through to a
        // local exception, become a Still or donate a temporal baseline.
        if(active && wake_.armed) {
            if(!wake_pair_ || result.veto() || result.regions!=0xfff ||
               proof_.result==FollowResult::Conflict || proof_.maintained ||
               !local_copy_intact(a.grid,b.grid) || frozen_region(a.grid,b.grid,rev,false) ||
               conflicting_surface(a.grid,b.grid,rev,false) ||
               !cloud::registration(b.grid,rev,false).local ||
               !outside_agrees(a.grid,b.grid,rev,0))return;
            if(fit!=cloud::Fit::Verified || result.witnesses<3) {
                if(result.result!=CloudResult::Colour || result.witnesses>=3)return;
                const auto mask=plane_motion(a.grid,b.grid,f,result);
                if(!cloud::distributed(mask) || !(mask&0x111) || !(mask&0x888))return;
                result.witnesses3d=mask;
            }
            result.result=CloudResult::Building;
            result.wake=WakeCheck::First;
            return;
        }
        // On replacement, a camera can move less than half a cell. In that
        // case the integer colour warp has no witnesses. Only open a distinct
        // private run if every spatial and timing test succeeds and both
        // subpixel directions beat the stationary scene. Never override a veto.
        const bool replacing=f.source.token!=mapped_source_.source.token;
        if(spatial && replacing && !identical && !result.veto() && result.regions==0xfff &&
           !proof_.maintained && proof_.result!=FollowResult::Conflict &&
           (f.follow==FollowMode::Watch || f.follow==FollowMode::Search || active ||
            (f.follow==FollowMode::Off && f.sampled)) &&
           (fit==cloud::Fit::Verified || (result.result==CloudResult::Colour && result.witnesses<3))) {
            const auto mask=plane_motion(a.grid,b.grid,f,result);
            bool incomplete=false;
            if(mask && !frozen_region(a.grid,b.grid,rev,false) && !conflicting_surface(a.grid,b.grid,rev,false) &&
               paired_edges(a.grid,b.grid,rev,false) && synchronous(a.grid,b.grid,rev,false) &&
               registration_sample<true,true>(b.grid,rev,false,incomplete) && !incomplete) {
                const auto peak=cloud::registration(b.grid,rev,false);
                if(peak.local && !(peak.displaced[0]|peak.displaced[1])) {
                    result.witnesses3d=mask;
                    acquisition_=rebuilt;
                    acquisition_.observe(mask);
                    const auto common=mask&rebuilt.persistent();
                    if(active && cloud::distributed(common) && (common&0x111) && (common&0x888)) {
                        // This is the fourth checked pair, with a new full
                        // receipt. A Watch, Search, or sparse copy cannot pass.
                        result.rebuilt=common;
                        proof_.result=FollowResult::Mapped;
                        proof_.maintained=true;
                        result.result=CloudResult::Accepted;
                        // Stay on the private proof path. A repeated pair
                        // must not inherit the ordinary map's Still privilege.
                        result.streak=required;
                        return;
                    }
                }
            }
        }
        if(fit!=cloud::Fit::Verified && legacy_hold && result.result==CloudResult::Conflict) {
            proof_.maintained=false;
            anchored_=false;
            proof_.result=FollowResult::Conflict;
        }
        if(fit==cloud::Fit::Invalid || proof_.result==FollowResult::Conflict)return;
        if(frozen_region(a.grid,b.grid,rev,flip) ||
           conflicting_surface(a.grid,b.grid,rev,flip) ||
           !paired_edges(a.grid,b.grid,rev,flip)) {
            result.result=CloudResult::Conflict;
            return;
        }
        if(fit==cloud::Fit::LocalVeto && !legacy_hold && !result.geometry && !result.offset &&
           !result.colour && result.opening) {
            // Only a missing confirmation of an opening can be resolved.
            // Retain the original mask for diagnostics, even on success.
            result.relative_tested=true;
            if(!(result.opening&~(result.regions&result.joint)) &&
               synchronous(a.grid,b.grid,rev,flip)) {
                // One exact spatial check at most, even when the opening
                // needs an independent temporal or dense confirmation.
                const bool local=local_peak(a.grid,b.grid,rev,flip,result.opening);
                const bool single=std::has_single_bit(result.opening);
                const bool temporal=single && history && !(result.opening&~memory.persistent());
                const bool dense=single && request && result.joint_view;
                bool incomplete=false;
                if((local || temporal || dense) &&
                   registration_sample<true,true>(b.grid,rev,flip,incomplete) && !incomplete) {
                    if(local) {
                        result.relative=true;
                        fit=cloud::Fit::Verified;
                    } else if(temporal) {
                        if(cloud::temporal_motion(witness_.grid,a.grid,b.grid,f,previous_fit_,result))
                            fit=cloud::Fit::Verified;
                    } else if(dense && cloud::refine(a.grid,b.grid,f,result,prior_detail,detail)) {
                        result.dense=result.opening;
                    }
                }
            }
        }
        // Two surfaces shifted together can agree perfectly in motion.
        // On a first hold there is no previous geometric proof. If both
        // frames lack a local peak and prefer the same displacement in
        // the same region, require a separate image-wide registration.
        if(hold && !prior && !legacy_hold && result.angular) {
            const auto now=cloud::registration(b.grid,rev,flip);
            if(!now.local && now.stronger && now.repeated_shift(cloud::registration(a.grid,rev,flip)) &&
               !registered(b.grid,rev,flip,true)) {
                result.result=CloudResult::Alignment;
                return;
            }
        }
        if(spatial && active && !proof_.maintained &&
           (local_.mask || isolated || recheck || fit==cloud::Fit::LocalVeto) &&
           (replay || !local_copy_intact(a.grid,b.grid))) {
            quarantine_=true;
            result.result=CloudResult::Conflict;
            proof_.result=FollowResult::Conflict;
            return;
        }
        // Keep only regions supported by the current pair. A veto clears
        // the offending bits at every age, including on consecutive vetoes.
        // Never learn across a hard patch/registration/receipt failure.
        memory.observe(fit==cloud::Fit::LocalVeto ? result.regions&~result.veto() : result.regions);
        regions_=memory;
        result.persistent=memory.persistent();
        // Reachable only after same writer/lifetime, adjacent receipt,
        // moving pose, photometry, temporal edges and stale-patch checks.
        if(spatial && active && !retry && !review && !legacy_hold &&
           (request || local_.mask) && !identical && !result.geometry &&
           !result.offset && !result.opening && result.witnesses>=3 &&
           result.regions==0xfff && !proof_.maintained &&
           (fit==cloud::Fit::Verified || fit==cloud::Fit::LocalVeto))
            result.local_test=BubbleCheck::Candidate;
        // A single suspect offset or reveal may lose stereo locally.
        // Never reconstruct the contested tile. Renew its exclusion on
        // every fresh Map until it has rebuilt its own full run. Two
        // different faults cannot share a one-tile output mask.
        if(spatial && !retry && !proof_.maintained &&
           (isolated || (request && fit==cloud::Fit::LocalVeto && !result.dense &&
                        (result.offset || result.opening) && !result.colour))) {
            const unsigned mask=isolated|result.veto();
            cleared=isolated && !result.veto() && result.persistent==0xfff;
            if(isolated && !cleared && !active) {
                if(mask==isolated && (result.persistent&~isolated)==(0xfffu^isolated))
                    regions_.isolated=isolated;
                return;
            }
            if(active && !cleared && !result.geometry && !result.colour &&
               std::has_single_bit(mask) && result.regions==0xfff &&
               result.persistent==(0xfffu^mask) && result.witnesses>=3 &&
               outside_agrees(a.grid,b.grid,rev,mask)) {
                regions_.isolated=result.isolated=result.excluded=mask;
                return;
            }
            if(isolated && !cleared)return;
        }
        if(fit==cloud::Fit::LocalVeto) {
            // The pose, global photometry, identity, correspondence and
            // stale-patch checks above must already have passed. Only lose
            // colour in a single tile, never excuse a geometric contradiction.
            // No promotion of a Watch, a cold source or a queued retry.
            if(f.regional && request && !retry && !flip && !proof_.maintained &&
               result.colour && std::has_single_bit(result.colour) &&
               !result.geometry && !result.offset && !(result.opening&~result.colour) &&
               result.regions==0xfff && result.persistent==(0xfffu^result.colour) &&
               result.witnesses>=3 && registered(b.grid,rev,flip,true) &&
               synchronous(a.grid,b.grid,rev,flip)) {
                regions_.recheck=result.excluded=result.colour;
                // This copy never validates a track. A new complete Map
                // still has to re-establish itself on the following original.
                return;
            }
            // A dense confirmation covers only this requested original.
            // Rebuild privately exactly as after a missing local proof.
            if(result.dense && !proof_.maintained) {
                proof_.result=FollowResult::Mapped;
                proof_.maintained=true;
                result.result=CloudResult::Accepted;
            } else if(!proof_.maintained && !legacy_hold && !review &&
                      !result.offset && !result.geometry && !(result.opening && result.colour) &&
                      std::has_single_bit(result.veto()) && cloud::distributed(result.persistent) &&
                      (result.aurea.regions&result.persistent)) {
                if(result.colour && (result.regions&result.colour)) {
                    const cloud::View view{w*.5f,h*.5f*float(f.width)/float(f.height),result.scale,rev,flip};
                    if(cloud::independent_motion(a.grid,b.grid,view,cloud::rescaled(result,view),
                                                 std::countr_zero(result.colour)))
                        result.independent=result.colour;
                }
                if(!result.joint_view && !result.independent)return;
                // Fine motion in an independently established region can pay
                // for one more full read. The disputed region has already
                // lost its age. Neither the pose nor the refused pair is used
                // as stereo output, even for an already queued Map.
                regions_.review=result.review=result.veto();
                regions_.start=a.info.tick;
            }
            return;
        }

        map_run_=std::min(required,prior+1);
        if(map_run_<required && cloud::distributed(result.persistent)) {
            // The current pair passed every test. Surviving regions have
            // independently accumulated the full private run. Only the
            // *next* original can be requested on that evidence.
            map_run_=required;
            result.renewed=true;
        }
        if(map_run_==required) {
            witness_=a;
            previous_fit_=result;
        }
        // Never insert an unconditional flat Watch after a partial pair.
        // On the one requested successor, re-prove the eleven regions and
        // keep the previous exclusion. A failure grants no further request.
        if(recheck && f.regional && active && !flip && !review && !prior &&
           map_run_==required && !result.veto() && !proof_.maintained &&
           result.regions==0xfff && result.persistent==(0xfffu^recheck) &&
           result.witnesses>=3 && registered(b.grid,rev,flip,true) &&
           synchronous(a.grid,b.grid,rev,flip)) {
            result.excluded=recheck;
            return;
        }
        if(retry && map_run_==required && result.joint_view && !result.veto() &&
           (result.regions&review)==review) {
            // The vetoed pair donated only the request. This new fit
            // has to pass in every region, then on the complete grid.
            const cloud::View view{w*.5f,h*.5f*float(f.width)/float(f.height),result.scale,rev,flip};
            const auto pose=cloud::rescaled(result,view);
            bool incomplete=false;
            if(cloud::review_motion(a.grid,b.grid,view,pose) &&
               synchronous(a.grid,b.grid,rev,flip) &&
               registration_sample<true,true>(b.grid,rev,flip,incomplete) && !incomplete)
                result.restored=review;
        }
        result.result=map_run_==required?CloudResult::Ready:CloudResult::Building;
    }
    result.streak=map_run_;
    // Even on an unprepared hold we have the immediately preceding normal
    // admission. A cold token instead needs a complete private run AND a
    // separately checked full pair. Never release a Watch/Search frame.
    if((request || hold || result.restored || (active && cleared)) && !proof_.maintained && proof_.result!=FollowResult::Conflict) {
        if(hold)result.streak=map_run_=required;
        proof_.result=FollowResult::Mapped;
        proof_.maintained=true;
        result.result=CloudResult::Accepted;
    }
}

// Historical points are private until two adjacent *new-token* pairs
// independently pass the current grid tests. The first pair can only
// request another read. No vote, pose, or texture crosses the token.
void SignalHistory::handover(SurfaceMemory& memory,SurfaceHints& out,unsigned prior) {
    const auto& a=frames_[previous_];
    const auto& b=frames_[last_];
    const auto& f=b.info;
    memory.update(f,b.grid,proof_,out);
    auto& r=proof_.cloud;
    if(memory.crossing_) {
        r.crossing=true;
        r.carried=memory.support_;
        return;
    }
    if(!memory.support_ || !f.spatial || !f.regional || !f.source.writer ||
       !a.info.spatial || !a.info.regional || a.info.source.writer!=f.source.writer ||
       !same_source(a.info,f) || !adjacent(a.info,f) || f.stamp<=a.info.stamp ||
       proof_.maintained || proof_.result==FollowResult::Conflict ||
       r.veto() || r.excluded || r.regions!=0xfff || quarantine_)return;
    if(f.follow!=FollowMode::Map && f.follow!=FollowMode::Watch &&
       f.follow!=FollowMode::Search && !(f.follow==FollowMode::Off && f.sampled))return;
    // The subpixel test has already checked these guards. For the
    // ordinary fit require strict current registration as well.
    unsigned mask=memory.support_&out.tag.sync;
    if(r.witnesses3d)mask&=r.witnesses3d;
    else {
        const auto rev=f.source.reversed;
        if((r.result!=CloudResult::Building && r.result!=CloudResult::Ready) || r.witnesses<3 ||
           frozen_region(a.grid,b.grid,rev,false) || conflicting_surface(a.grid,b.grid,rev,false) ||
           !paired_edges(a.grid,b.grid,rev,false) || !synchronous(a.grid,b.grid,rev,false) ||
           !registered(b.grid,rev,false,true))return;
        const auto peak=cloud::registration(b.grid,rev,false);
        if(!peak.local || peak.displaced[0] || peak.displaced[1])return;
    }
    const auto spread=[](unsigned m){return cloud::distributed(m) && (m&0x111) && (m&0x888);};
    if(!spread(mask))return;
    private_link_=r.carried=mask;
    const unsigned common=mask&prior;
    if(f.follow!=FollowMode::Map || !spread(common))return;
    // Re-prove the same landmarks, not simply two similar sector counts.
    // Proposals exist only after two confirmations on a single point.
    unsigned votes[12]{},confirmed=0;
    for(unsigned j=0;j<memory.proposed_.size();++j)
        if(memory.proposed_[j].support)++votes[j%32/8+4*(j/32/6)];
    for(unsigned k=0;k<12;++k)if(votes[k]>=3)confirmed|=1u<<k;
    if(!spread(confirmed&common))return;
    r.handover=confirmed&common;
    // Keep requesting fresh checks through the short hand-off. Revoke
    // on the next failed check, or yield to the normal map as it matures.
    memory.promote(r.handover,out);
    proof_.result=FollowResult::Mapped;
    proof_.maintained=true;
    r.result=CloudResult::Accepted;
}

// At most two disputed colour cells. Evidence is rebuilt on every receipt.
// The cells themselves never contribute a vote for their own exclusion.
void SignalHistory::local_bubbles(const SurfaceHints& hints, LocalProof prior) {
    auto& r=proof_.cloud;
    const auto& a=frames_[previous_];
    const auto& b=frames_[last_];
    const auto& f=b.info;
    if(r.local_test!=BubbleCheck::Candidate || proof_.maintained || r.carried || r.crossing ||
       proof_.result==FollowResult::Conflict || quarantine_)return;
    if(!prior.mask && !r.excluded && !r.colour) {
        r.local_test=BubbleCheck::None;
        return;
    }
    const unsigned all=0xfffu;
    // A tile loses its age on a veto. To leave the mask it must again
    // survive all three independent local observations on this token.
    const unsigned mask=(prior.mask&~r.persistent)|r.veto()|r.excluded;
    const auto start=prior.mask?prior.start:f.tick;
    r.local_test=BubbleCheck::Expired;
    if(f.tick<start || f.tick-start>100 || prior.steps>=12)return;
    r.local_test=BubbleCheck::Coverage;
    if(std::popcount(mask)>2 || (r.persistent|mask)!=all ||
       (r.veto()&~r.colour))return;
    // The patches belong to reprojected, anchored landmarks. A confirmed
    // patch exists only after its current plane and synchrony passed.
    unsigned counts[12]{},anchors=0;
    for(unsigned j=0;j<hints.patches.size();++j) {
        const auto k=j%32/8+4*(j/32/6);
        if(hints.patches[j].support>0 && ++counts[k]>=3)anchors|=1u<<k;
    }
    const auto support=anchors&hints.tag.sync&r.persistent&~mask;
    r.local_support=support;
    r.local_test=BubbleCheck::Support;
    if(!cloud::distributed(support) || !(support&0x111) || !(support&0x888))return;
    const auto common=prior.mask?support&prior.support:support;
    if(!cloud::distributed(common) || !(common&0x111) || !(common&0x888))return;
    r.local_test=BubbleCheck::Alignment;
    const bool rev=f.source.reversed;
    if(!outside_agrees(a.grid,b.grid,rev,mask))return;
    if(!mask) {
        // The current Map is fully verified again. No pose, texture or
        // previous admission is taken from the local history.
        if(r.result!=CloudResult::Ready || r.veto())return;
        proof_.result=FollowResult::Mapped;
        proof_.maintained=true;
        r.result=CloudResult::Accepted;
        r.local_test=BubbleCheck::Restored;
        return;
    }
    if(r.excluded && r.excluded!=mask)return;
    if(r.excluded) {
        // An ordinary admission renews the seed. Once in probation,
        // never move the deadline on a provisional or queued copy.
        local_=prior.steps?LocalProof{mask,support,prior.steps+1,start}:LocalProof{mask,support,0,f.tick};
        r.local_test=BubbleCheck::Seed;
        return; // Normal regional path provided this exposure.
    }
    r.local_test=BubbleCheck::Partial;
    local_={mask,support,prior.steps+1,start};
    r.excluded=mask;
    // A provisional pair buys only one new Map. It cannot provide a
    // Still privilege, a temporal baseline or a second retry path.
    map_run_=0;
    witness_.info={};
    regions_.review=regions_.recheck=regions_.isolated=0;
}

// Support can be sparse in a dark corridor. Demand distinct image rows
// and columns here. The full copy must still verify all twelve sectors.
static bool wake_spread(unsigned mask) {
    return std::popcount(mask)>=3 && std::popcount((mask|(mask>>4)|(mask>>8))&15u)>=2 &&
           (unsigned(bool(mask&15))+unsigned(bool(mask&240))+unsigned(bool(mask&3840)))>=2;
}

void SignalHistory::wake_bubbles(const SurfaceHints& hints) {
    const auto& a=frames_[previous_];
    const auto& b=frames_[last_];
    const auto& f=b.info;
    const auto& t=hints.tag;
    auto& r=proof_.cloud;
    auto trial=wake_;
    wake_={};
    // Private neighbourhoods may solicit a new copy only. They never
    // populate patches, change a vote or replace either full Map check.
    const unsigned proposals=hints.lab.config.enabled()?hints.lab.proposals:0;
    const bool verified=r.wake==WakeCheck::First;
    if(trial.armed) {
        r.wake_from=trial.sample.picture;
        r.wake=WakeCheck::Refused;
    }
    // Never pre-empt a normal fit already rebuilding its run. A private
    // request must not discard the regions that could finish that run.
    if(map_run_ || r.result==CloudResult::Alignment ||
       !wake_pair_ || quarantine_ || proof_.maintained || proof_.result==FollowResult::Conflict ||
       r.result==CloudResult::Conflict || r.result==CloudResult::Still || r.veto() || r.excluded ||
       r.crossing || r.carried || mapped(f.source.token) || f.follow==FollowMode::Admitted ||
       (!trial.sample.picture && !f.sampled) || t.picture!=f.picture || t.stamp!=f.stamp ||
       t.generation!=f.generation || t.token!=f.source.token || (!t.usable && !proposals))return;
    const bool checking=trial.armed && f.follow==FollowMode::Map;
    if(checking && !verified)return;
    if(!checking && !local_copy_intact(a.grid,b.grid))return;
    if(!trial.armed && f.sampled)trial={f,0xfffu};
    const auto& seed=trial.sample;
    if(!seed.picture || f.picture<seed.picture || f.picture-seed.picture>12 ||
       f.tick<seed.tick || f.tick-seed.tick>100 || !same_source(seed,f) ||
       seed.source.writer!=f.source.writer)return;
    unsigned support=0;
    for(unsigned j=0;j<hints.patches.size();++j)
        if(hints.patches[j].support>0)support|=1u<<(j%32/8+4*(j/32/6));
    trial.support&=(support|proposals)&t.sync;
    if(checking && r.witnesses3d)trial.support&=r.witnesses3d;
    if(trial.armed)r.wake_support=trial.support;
    if(!wake_spread(trial.support))return;
    if(checking) {
        r.wake=WakeCheck::First;
        trial.verified=r.witnesses3d?0:trial.verified+1;
        if(++trial.passed>=2) {
            proof_.result=FollowResult::Mapped;
            proof_.maintained=true;
            r.result=CloudResult::Accepted;
            r.wake=WakeCheck::Restored;
            if(f.sampled)trial.renewal=f;
        }
        if(trial.verified==required) {
            r.streak=map_run_=required;
            return;
        }
    } else if(trial.armed) {
        // Already queued private observations cannot serve as full copies.
        if(trial.passed || (f.follow!=FollowMode::Watch && f.follow!=FollowMode::Search &&
                            !(f.follow==FollowMode::Off && f.sampled)))return;
        r.wake=WakeCheck::Waiting;
    }
    wake_=trial;
}

// The worker answers about one exact sampled original. Never accept a
// vote, another view of the same resource or a reply for its neighbour.
static bool answers(const ProbeTag& t,const SignalFrame& s,uint64_t anchor) {
    return s.picture && s.picture==t.picture && anchor && anchor<t.picture && t.valid() &&
           !t.vote() && !t.live() && !t.dark && !t.flip && t.generation==s.generation &&
           t.resource==s.source.resource && t.epoch==s.source.epoch && t.token==s.source.token &&
           t.reversed==unsigned(s.source.reversed) && t.width==s.width && t.height==s.height &&
           t.dw==s.dw && t.dh==s.dh && t.view==s.format && t.space==s.space &&
           std::max(t.tick,s.tick)-std::min(t.tick,s.tick)<=16;
}

bool SignalHistory::request_map(const ProbeTag& t,uint64_t anchor,SurveyReply reply) {
    auto& cold=rest_.cold;
    const bool known=t.picture>cold.picture && answers(t,cold.sample,anchor);
    if(reply==SurveyReply::Quiet) {
        cancel_motion();
        if(!known || !cold.picture)return false;
        proof_.cold_from=cold.picture=t.picture;
        cold.tick=cold.sample.tick;
        return true;
    }
    const bool rest=known;
    if(rest) {
        if(!cold.picture)proof_.cold=MotionProof::Cold::Asked;
        proof_.cold_from=cold.picture=t.picture;
        cold.tick=cold.strict=cold.sample.tick;
        // At rest the motion request below has nothing to measure.
        if(!wake_.armed)return true;
    }
    if(reply!=SurveyReply::Strict) { cancel_motion(); return rest; }
    return request_wake(t,anchor) || rest;
}

bool SignalHistory::request_wake(const ProbeTag& t,uint64_t anchor) {
    auto& r=proof_.cloud;
    // A long subpixel motion may never produce integer witnesses. Only
    // a *new* sampled, already verified Map and its own independent
    // worker reply can start a fresh interval. Ordinary copies, previous
    // replies and the first private check can never move the deadline.
    if(wake_.armed) {
        if(r.wake!=WakeCheck::Restored || anchor!=wake_.anchor ||
           t.picture<=wake_.sample.picture)return false;
    } else {
        if(r.wake!=WakeCheck::None)return false;
        r.wake_from=t.picture;
        r.wake=WakeCheck::Unavailable;
    }
    const auto& s=wake_.armed?wake_.renewal:wake_.sample;
    if(!answers(t,s,anchor))return false;
    if(wake_.armed) {
        wake_.sample=s;
        wake_.renewal={};
        r.wake_from=t.picture;
        return true;
    }
    wake_.armed=true;
    wake_.anchor=anchor;
    r.wake_support=wake_.support;
    r.wake=WakeCheck::Requested;
    return true;
}

namespace {
// A stationary camera with a changing subpixel sample position leaves
// a measurable signature on sloping planes. In inverse depth, dq = grad(q)
// dot jitter. Estimate a single displacement on one checkerboard and
// challenge it on the complementary samples of each 5 x 5 bubble.
bool rest_planes(const SignalGrid& old,const SignalGrid& now,bool rev,bool consecutive,
                 MotionProof& proof,std::array<uint8_t,SurfaceHints::count>& support) {
    using Stage=MotionProof::Rest;
    proof.rest=Stage::Change;
    struct Cell { int tested=0,agree=0,changed=0,colour=0,live=0,diverged=0; };
    Cell cells[SurfaceHints::count]{};
    double xx=0,xy=0,yy=0,xq=0,yq=0;
    int total=0,rgb=0;
    const auto plane=[&](int i,float& x,float& y,float& dq) {
        const float q=z(old[i],rev);
        if(q<=1.e-6f || ((old[i].rgb|now[i].rgb)>>24))return false;
        const float l=z(old[i-1],rev),r=z(old[i+1],rev),u=z(old[i-w],rev),d=z(old[i+w],rev);
        if(std::max(std::abs(l+r-2*q),std::abs(u+d-2*q))>.0002f*q ||
           std::max(std::abs(l-r),std::abs(u-d))>.15f*q)return false;
        x=.5f*(r-l)/q;y=.5f*(d-u)/q;dq=(z(now[i],rev)-q)/q;
        return true;
    };
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        const int i=y*w+x;
        auto& cell=cells[y/5*32+x/5];
        const float a=z(old[i],rev),b=z(now[i],rev);
        if(a<0 || b<0)return false;
        if(a!=b)++cell.live;
        if(std::abs(a-b)>.005f*std::max(a,b)) {
            ++cell.changed;
            if((consecutive && cell.changed>15) || ++total>(consecutive?900:1200))return false;
            // Jitter may toggle thin silhouettes but never excuses a
            // contiguous new surface, including across bubble boundaries.
            if(consecutive && x>=2 && y>=2 && std::abs(a-b)>.02f*std::max(a,b)) {
                bool patch=true;
                for(int v=0;v<3 && patch;++v)for(int u=0;u<3;++u) {
                    const int j=i-v*w-u;
                    const float p=z(old[j],rev),q=z(now[j],rev);
                    if(std::abs(p-q)<=.02f*std::max(p,q)) { patch=false;break; }
                }
                if(patch)return false;
            }
        }
        if(consecutive && !((old[i].rgb|now[i].rgb)>>24) && delta(old[i].rgb,now[i].rgb)>6) {
            if(++cell.colour>10 || ++rgb>180)return false;
        }
        if(!x || !y || x==w-1 || y==h-1 || ((x+y)&1))continue;
        float u,v,q;
        if(!plane(i,u,v,q) || std::abs(q)>.005f)continue;
        xx+=u*u;xy+=u*v;yy+=v*v;xq+=u*q;yq+=v*q;
    }
    proof.rest=Stage::Fit;
    const double det=xx*yy-xy*xy;
    if(det<=1.e-6*(xx+yy) || det<=1.e-10)return false;
    const float dx=float((yy*xq-xy*yq)/det),dy=float((xx*yq-xy*xq)/det);
    if(std::max(std::abs(dx),std::abs(dy))>.09f ||
       (consecutive && dx*dx+dy*dy<.000025f))return false;
    proof.rest=Stage::Support;
    for(int y=1;y<h-1;++y)for(int x=1+(y&1);x<w-1;x+=2) {
        float u,v,q;
        if(!plane(y*w+x,u,v,q))continue;
        auto& cell=cells[y/5*32+x/5];
        ++cell.tested;
        const float prediction=u*dx+v*dy;
        if(std::abs(prediction-q)>.0015f)++cell.diverged;
        if(std::abs(prediction-q)<.00012f &&
           (!consecutive || std::abs(prediction)<.0001f || std::abs(prediction-q)<.5f*std::abs(q)))
            ++cell.agree;
    }
    struct Sector { int tested=0,agree=0,bubbles=0; } sectors[12]{};
    int checked=0,good=0;
    for(int i=0;i<SurfaceHints::count;++i) {
        const auto& c=cells[i];
        // A whole frozen cell, or a new coherent patch inside a plane,
        // cannot be outvoted by a large wall in the other half of the view.
        if(consecutive && (c.live<5 || (c.tested>=7 && c.diverged*2>=c.tested)))return false;
        auto& s=sectors[i/32/6*4+i%32/8];
        s.tested+=c.tested;s.agree+=c.agree;
        if(c.agree>=3 && 4*c.agree>=3*c.tested && c.changed<=15)++s.bubbles;
        else support[i]=0;
    }
    unsigned bubbles=0;
    for(unsigned k=0;k<std::size(sectors);++k) {
        const auto& s=sectors[k];
        if(s.bubbles<5)return false;
        // A repeatable subpixel pattern can be a better local predictor
        // than a plane at grazing incidence. It can replace only this ratio,
        // never the cell vetoes, actual bubble support or whole-grid fit.
        if(consecutive && 5*s.agree<4*s.tested) {
            if(!(proof.predicted&(1u<<k)))return false;
            proof.prediction_used|=1u<<k;
        }
        checked+=s.tested;good+=s.agree;bubbles+=s.bubbles;
    }
    if(checked<1400 || 100*good<(consecutive?93:90)*checked)return false;
    if(consecutive)proof.rest_cells=bubbles;
    return true;
}

// Use the measured colour at the depth contours, with and without the
// HUD corner. Reject even a one-cell offset in any of eight directions.
bool rest_alignment(const SignalGrid& g,bool rev) {
    unsigned score[2][9]{},edges[2]{};
    constexpr int shift[]={0,-1,1,-w,w,-w-1,-w+1,w-1,w+1};
    for(int y=3;y<h-3;++y)for(int x=3;x<w-3;++x)for(int d:{1,w}) {
        const int i=y*w+x;
        if(!boundary(z(g[i],rev),z(g[i+d],rev)) || masked(g.data(),i,d))continue;
        const bool corner=x>=w/2 && y>=4*h/5;
        ++edges[corner];
        for(int k=0;k<9;++k) {
            const int j=i+shift[k];
            if(masked(g.data(),j,d))continue;
            const int a=delta(g[j].rgb,g[j+d].rgb);
            if(a<2)continue;
            const int b=delta(g[j-d].rgb,g[j].rgb)+delta(g[j+d].rgb,g[j+2*d].rgb);
            score[corner][k]+=256*a/(a+b);
        }
    }
    if(edges[0]<100 || score[0][0]<edges[0]*24)return false;
    for(int k=1;k<9;++k)
        if(score[0][k]>=score[0][0] || score[0][k]+score[1][k]>=score[0][0]+score[1][0])return false;
    return true;
}
} // namespace

bool SignalHistory::fresh_phase(bool trial) {
    using Phase=MotionProof::Phase;
    constexpr unsigned size=RestHistory::max_period;
    static_assert(2*size<std::tuple_size_v<decltype(echoes_)>);
    // A jitter cycle must have been observed for a whole period under
    // admission. Do not infer a period from a trial. A partial replay,
    // an unexpected phase or an exact full-frame loop remains a veto.
    auto& s=rest_;
    const auto& current=frames_[last_];
    const auto& g=current.grid;
    unsigned lag=0,mask=0;
    bool invalid=false;
    for(unsigned j=2;j<echoes_.size();++j)if(echoes_[j]) {
        if(!lag) { lag=j;mask=echoes_[j]; }
        if(j%lag || mask!=echoes_[j])invalid=true;
    }
    proof_.period=lag;
    proof_.phase_mask=mask;
    if(invalid || lag>size || (lag && (lag<4 || std::popcount(mask)<8 || mask==0xfff)) ||
       (trial && (lag!=s.lag || mask!=s.mask))) {
        proof_.phase=mask==0xfff ? Phase::Loop :
            trial && (lag!=s.lag || mask!=s.mask) ? Phase::Changed : Phase::Invalid;
        s.forget_phase();
        return false;
    }
    if(s.samples.empty()) {
        try { s.samples.resize(size); }
        catch(const std::bad_alloc&) {
            proof_.phase=Phase::Unavailable;
            s.forget_phase();
            return false;
        }
    }
    if(lag!=s.lag || mask!=s.mask) {
        s.run=0;
        s.twice.fill(0);
    }
    s.lag=lag;s.mask=mask;
    const auto index=s.seen%size;
    const auto prior=(index+size-lag)%size;
    unsigned novel=0,predicted=0;
    if(lag && s.seen>=lag) {
        // At t-L, the comparison to (t-L)-2L already established the
        // third echo. This also covers L=16 without extending the Map
        // replay window. Read before overwriting the oldest ring slot.
        if(s.seen>=3*lag)predicted=mask & echoes_[2*lag] & s.twice[prior];
        const auto& old=s.samples[prior];
        const bool rev=current.info.source.reversed;
        for(unsigned j=0;j<SurfaceHints::count;++j) {
            const unsigned bit=1u<<(j/32/6*4+j%32/8);
            if(mask&bit)continue;
            // Only densify the live part of the view. A bubble can cast
            // at most one vote, and colour and Z must change at one site.
            const unsigned base=j/32*5*w+j%32*5;
            bool depth=false,joint=false;
            for(unsigned y=0;y<5 && !joint;++y)for(unsigned x=0;x<5;++x) {
                const unsigned i=base+y*w+x;
                const auto& p=g[i];
                const auto& q=old[i];
                if((p.rgb|q.rgb)>>24)continue;
                const float a=z(p,rev),b=z(q,rev);
                if(std::abs(a-b)<=.0001f*std::max(a,b))continue;
                depth=true;
                if(delta(p.rgb,q.rgb)>=2) { joint=true;break; }
            }
            if(depth) { novel|=bit; ++proof_.fresh_cells; }
            if(joint)++proof_.joint_cells;
        }
    }
    s.samples[index]=g;
    s.twice[index]=lag && s.seen>=2*lag ? echoes_[2*lag] : 0;
    ++s.seen;
    if(!lag)return true;
    if(s.seen<=lag) { proof_.phase=Phase::Learning;return false; }
    if((mask|novel)!=0xfff || proof_.fresh_cells<6 || proof_.joint_cells<3) {
        proof_.phase=(mask|novel)!=0xfff || proof_.fresh_cells<6 ? Phase::Depth : Phase::Colour;
        s.run=0;
        return false;
    }
    if(!trial && s.run<lag)++s.run;
    if(s.run!=lag) { proof_.phase=Phase::Learning;return false; }
    proof_.phase=Phase::Ready;
    proof_.predicted=predicted;
    return true;
}

void SignalHistory::stationary_bubbles(uint32_t revision) {
    using Stage=MotionProof::Rest;
    const auto& a=frames_[previous_];
    const auto& b=frames_[last_];
    const auto& f=b.info;
    const auto& r=proof_.cloud;
    const bool map=f.follow==FollowMode::Map;
    // A private original is examined in its own chain. Nothing learned
    // under an admission counts here, and nothing here prepares a hold.
    const bool unvoted=map || f.follow==FollowMode::Watch || f.follow==FollowMode::Search ||
                       (f.follow==FollowMode::Off && f.sampled);
    const bool changed=rest_.unvoted!=unvoted;
    rest_.unvoted=unvoted;
    auto cold=rest_.cold;
    rest_.cold={};
    if(changed)cold={};
    if(cold.picture) {
        proof_.cold_from=cold.picture;
        proof_.cold=MotionProof::Cold::Refused;
        if(f.tick-cold.tick>RestHistory::reply_ms || f.tick-cold.strict>RestHistory::strict_ms) {
            proof_.cold=MotionProof::Cold::Expired;
            cold.picture=cold.tick=cold.strict=0;
        }
    }
    if(!map || !cold.picture)cold.passed=0;
    const unsigned prior=changed ? 0 : rest_.pairs;
    const bool checking=map && cold.picture && prior==required &&
                        (rest_.lag || rest_.seen>=echoes_.size());
    rest_.pairs=0;
    const bool trial=f.follow==FollowMode::Continue || checking;
    const bool same=revision && rest_.revision==revision;
    rest_.revision=revision;
    if(changed)rest_.forget_phase();
    if(!same || !rest_pair_ || quarantine_ || proof_.result==FollowResult::Conflict ||
       (!trial && !unvoted && f.follow!=FollowMode::Admitted) || proof_.maintained) {
        rest_.forget_phase();
        return;
    }
    proof_.rest=Stage::Chain;
    if((trial && prior!=required) || (!unvoted && a.info.follow!=FollowMode::Admitted &&
       !(trial && a.info.follow==FollowMode::Continue)) || r.excluded ||
       r.geometry || r.colour || r.offset || r.witnesses) {
        rest_.forget_phase();
        return;
    }
    proof_.rest=Stage::Phase;
    if(!fresh_phase(trial))return;
    proof_.rest=Stage::Chain;
    // At rest a moving-camera fit can interpret jitter on slats as
    // disocclusion. Only challenge this hypothesis at full coverage,
    // with no movement witness and no independent contradiction.
    if(r.result!=CloudResult::Pose && r.result!=CloudResult::Colour &&
       !(r.result==CloudResult::Conflict && r.opening && r.regions==0xfff))return;
    const bool rev=f.source.reversed;
    std::array<uint8_t,SurfaceHints::count> support;
    support.fill(1);
    if(!rest_planes(a.grid,b.grid,rev,true,proof_,support))return;
    if(prior && !rest_planes(rest_.anchor.grid,b.grid,rev,false,proof_,support))return;
    proof_.rest=Stage::Alignment;
    if(!local_copy_intact(a.grid,b.grid) || frozen_region(a.grid,b.grid,rev,false) ||
       conflicting_surface(a.grid,b.grid,rev,false) || !rest_alignment(b.grid,rev))return;
    if(!prior) {
        rest_.anchor=a;
        rest_.ages.fill(0);
    }
    // Accumulate on the same bubble, never by summing interchangeable
    // supporters. A single missing measurement restarts that bubble.
    unsigned persistent[12]{};
    proof_.rest_cells=0;
    for(unsigned i=0;i<support.size();++i) {
        auto& age=rest_.ages[i];
        age=support[i]?uint8_t(std::min(required,age+1u)):0;
        if(age==required) {
            ++persistent[i/32/6*4+i%32/8];
            ++proof_.rest_cells;
        }
    }
    if(prior+1>=required)for(auto n:persistent)if(n<3) {
        proof_.rest=Stage::Support;
        return;
    }
    rest_.pairs=std::min(required,prior+1);
    proof_.rest=rest_.pairs==required ? Stage::Ready : Stage::Seed;
    if(unvoted) {
        using Cold=MotionProof::Cold;
        if(f.sampled)cold.sample=f;
        if(checking) {
            cold.passed=std::min(2u,cold.passed+1);
            proof_.cold=cold.passed<2 ? Cold::First : Cold::Held;
        } else if(proof_.cold!=Cold::Expired)proof_.cold=Cold::None;
        rest_.cold=cold;
        // The first full copy stays flat. Only its adjacent successor,
        // with a fresh receipt and the same checks, may be presented.
        if(cold.passed<2)return;
    }
    if(trial) {
        proof_.adjacent=proof_.maintained=true;
        proof_.result=FollowResult::Still;
        proof_.rest=Stage::Held;
    }
}

// Last word on a pair, after every stricter examination. These refill the belief and
// are never overruled when they accept. When they can not conclude, it carries the
// original, with its own depth, until something contradicts it or it has faded.
void SignalHistory::believe() {
    const auto& b=frames_[last_].info;
    if(!carry_)return;
    // The same buffer, seen the same way. Its number in the survey is not its identity.
    const auto same=[&](const SignalFrame& a) {
        return a.picture && a.regional && b.regional && same_view(a,b) && a.dw==b.dw && a.dh==b.dh &&
            a.source.resource==b.source.resource && a.source.reversed==b.source.reversed &&
            a.source.flip==b.source.flip;
    };
    if(!b.source.token || !b.source.resource) {
        // No depth came with this picture. The world is still there.
        if(belief_ && !(same_view(believed_,b) && b.picture>believed_.picture && b.tick>=believed_.tick))
            belief_->reset();
        return;
    }
    const auto a=believed_;
    believed_=b;
    const bool linked=same(a) && a.picture<b.picture && a.stamp && b.stamp>a.stamp && b.tick>=a.tick &&
        b.tick-a.tick<=kOutOfSight && (a.source.writer==b.source.writer || !a.source.writer || !b.source.writer);
    const bool gap=frames_[previous_].info.picture!=a.picture || b.picture-a.picture>3 || b.tick-a.tick>100;
    if(!belief_)belief_=std::make_shared<conviction::Belief>();
    // Histories are copied on the bench. Never share what is still changing.
    else if(belief_.use_count()>1)belief_=std::make_shared<conviction::Belief>(*belief_);
    if(!linked)belief_->reset();
    const bool strict=proof_.maintained;
    // The writer is only declared once a copy is asked for. Unknown is not another one.
    const bool proven=same(proven_) && (!b.source.writer || b.source.writer==proven_.source.writer);
    const bool known=proven && b.source.writer;
    const bool agreed=belief_->learn(frames_[previous_].grid,frames_[last_].grid,b,
                                     linked?float(b.tick-a.tick):0.f,linked && gap,proven);
    if(agreed && b.regional && (strict || b.follow==FollowMode::Admitted)) {
        belief_->trust();
        if(b.source.writer)proven_=b;
    }
    const auto& p=belief_->passage();
    proof_.belief={belief_->level(),belief_->ballots().evidence,p.impossible,p.worst,
                   p.likeness,unsigned(belief_->verdict()),true,belief_->held(),!agreed};
    // What is shown has the writer that was proven, never one that is only guessed.
    if(strict || !belief_->held() || !known || !conditional(b.follow))return;
    proof_.adjacent=proof_.maintained=true;
    proof_.result=FollowResult::Believed;
}

bool SignalHistory::believes(uint64_t resource,bool reversed) const {
    const auto& f=believed_;
    return belief_ && resource && f.source.resource==resource && f.source.reversed==reversed &&
        belief_->waiting(proven_.source.resource==resource && proven_.source.reversed==reversed &&
                         proven_.source.flip==f.source.flip && same_view(proven_,f));
}

void SignalHistory::reset() {
    // proven_ stays: one bad copy does not make another buffer of this one.
    if(belief_)belief_=nullptr;
    believed_={};
    rest_.pairs=rest_.revision=0;
    rest_.cold={};
    rest_.unvoted=false;
    rest_.forget_phase();
    wake_={};
    cursor_=filled_=0;
    local_={};
    private_link_=0;
    detailed_=false;
    mapped_source_={};
    acquisition_={};
    map_run_=0;
    regions_={};
    map_stamp_=0;
    witness_.info={};
    quarantine_=false;
    continuous_=false;
    ages_.fill(0);
    pending_.reset();
    proof_={};
    anchored_=false;
    admitted_={};
    locked_info_={};
    replacement_=0;
    relink_=false;
    last_stamp_=streak_=0;
    conflict_=fresh_=false;
    older_.info={};
    for (auto& f:frames_) f.info={};
}

std::optional<DepthSignals> SignalHistory::append(const SignalFrame& info,std::span<const SignalPixel> pixels,
                                                  const AureaGrid* detail,SurfaceMemory* memory,
                                                  SurfaceHints* hints) {
    const unsigned request=private_link_;
    private_link_=0;
    if (!info.picture || pixels.size()!=w*h) {
        auto result=flush();
        if(memory)memory->reset();
        if(hints)*hints={};
        reset();
        return result;
    }
    auto result=complete(&info,pixels);
    // Rotate indices only. Keep the last probe even if several colour-only
    // submissions separate it from the next measurement.
    if (frames_[previous_].info.sampled) std::swap(previous_,baseline_);
    std::swap(previous_,last_);
    auto& frame=frames_[last_];
    frame.info=info;
    std::copy(pixels.begin(),pixels.end(),frame.grid.begin());
    follow();
    if(detail && (info.stamp<=map_stamp_ || !aurea_valid(*detail)))detail=nullptr;
    map_surfaces(detail);
    stationary_bubbles(memory && hints && memory->config_.enabled()?memory->config_.revision:0);
    const auto local=local_;
    local_={};
    if(memory && hints) {
        handover(*memory,*hints,request);
        local_bubbles(*hints,local);
        wake_bubbles(*hints);
        if(!proof_.cloud.carried)memory->support_=0;
    } else wake_={};
    detailed_=detail && !quarantine_ && proof_.result!=FollowResult::Conflict &&
              proof_.cloud.result!=CloudResult::Conflict && proof_.cloud.aurea.blocks;
    if(detailed_)detail_=*detail;
    believe();
    older_.info={};
    if (fresh_ && proof_.adjacent) older_=frames_[previous_];
    if (info.sampled && info.source.token && info.source.resource) measure();
    return result;
}

bool MotionProof::coherent() const {
    const unsigned cols=(regions | (regions>>4) | (regions>>8))&15u;
    const unsigned rows=unsigned(bool(regions&15))+unsigned(bool(regions&240))+unsigned(bool(regions&3840));
    return adjacent && matched>=24 &&
        std::popcount(regions)>=3 && std::popcount(cols)>=2 && rows>=2;
}

// A joined pair on the same proven source can keep its geometry even when
// very few boundaries move. Separate what remained in place from what was
// covered or uncovered. Credit neither a new contour nor the UI for the
// surviving geometry. A good half cannot pay for a stale half.
bool SignalHistory::preserve(const SignalGrid& old) {
    const auto& curr=frames_[last_];
    const auto& now=curr.grid;
    const bool rev=curr.info.source.reversed,flip=curr.info.source.flip;
    struct Change {
        int departed=0,arrived=0;
        int retained=0;
        bool lost=false,found=false,switched=false;
    };
    Change zones[12]{};
    MotionProof fixed{};
    fixed.adjacent=true;
    unsigned prior=0,current=0;
    bool changed=false,exact=true;
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
        const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
        const int cell=(y*3/h)*4+x*4/w;
        auto& zone=zones[cell];
        const float a=z(old[i],rev),b=z(now[i],rev);
        const bool switched=boundary(a,b)!=0;
        zone.switched|=switched;
        changed|=switched;
        // A wall may leave all the contours in one column. Test the
        // actual interiors as well, including the border. Every sample
        // outside the reveal must still agree in BOTH modalities.
        const bool quiet=same_colour(old[j].rgb,now[j].rgb);
        if (switched) exact&=!quiet;
        else {
            ++zone.retained;
            exact&=quiet && same_sample(old[i].z,now[i].z);
        }
        for (int d:{1,w}) {
            if (d==1 ? x+1==w : y+1==h) continue;
            const int step=flip && d==w?-w:d;
            const float u=z(old[i+d],rev),v=z(now[i+d],rev);
            const int left=boundary(a,u),right=boundary(b,v);
            if (!left && !right) {
                // A new sharp RGB edge on a frozen patch cannot be excused
                // by a different reveal in the same tile.
                if ((!same_colour(old[j].rgb,now[j].rgb) || !same_colour(old[j+step].rgb,now[j+step].rgb)) &&
                    same_sample(old[i].z,now[i].z) && same_sample(old[i+d].z,now[i+d].z) &&
                    (delta(old[j].rgb,old[j+step].rgb)>=3)!=(delta(now[j].rgb,now[j+step].rgb)>=3))
                    return false;
                continue;
            }
            if ((old[j].rgb|old[j+step].rgb|now[j].rgb|now[j+step].rgb)>>24) return false;
            const int was=delta(old[j].rgb,old[j+step].rgb);
            const int is=delta(now[j].rgb,now[j+step].rgb);
            // Count support on the same interior in both originals. The
            // border and UI corner may veto, but cannot lend support.
            const bool interior=x>=5 && y>=5 && x<w-5 && y<h-5 && (x<w/2 || j/w<4*h/5);
            if (interior) {
                prior+=left!=0;
                current+=right!=0;
            }
            if (left==right && !switched && !boundary(u,v)) {
                if (interior) {
                    ++fixed.matched;
                    fixed.regions|=1u<<cell;
                }
            } else {
                // A reversed or rescaled surface at a stationary contour
                // cannot be attested by that same colour edge.
                if (left && right) return false;
                if (same_colour(old[j].rgb,now[j].rgb) &&
                    same_colour(old[j+step].rgb,now[j+step].rgb)) return false;
                if (left) { zone.lost=true; zone.departed+=was-is; }
                if (right) { zone.found=true; zone.arrived+=is-was; }
            }
        }
    }
    // Neither two near-identical depth fields with changing colour nor a
    // wholesale replacement are a partial reveal. Rest has its own check.
    if (!changed || 2*fixed.matched<=std::max(prior,current)) return false;
    // Dense support can replace the spatial spread of fixed contours
    // only for pure appearance or disappearance. A translation, split
    // or mixed turnover still requires distributed evidence.
    const bool dense=exact && fixed.matched>=24 && (fixed.matched==prior || fixed.matched==current) &&
        std::all_of(std::begin(zones),std::end(zones),
            [](const Change& zone){return 2*zone.retained>(w/4)*(h/3);});
    if (!fixed.coherent() && !dense) return false;
    for (const auto& zone:zones) {
        if (zone.switched && !zone.lost && !zone.found) return false;
        if ((zone.lost && zone.departed<=0) || (zone.found && zone.arrived<=0)) return false;
    }
    if (frozen_region(old,now,rev,flip) || conflicting_surface(old,now,rev,flip)) return false;
    proof_.result=FollowResult::Preserved;
    proof_.maintained=conditional(curr.info.follow);
    return true;
}

// Match both sides of each visible depth boundary, independently along its
// normal. Different parts of the picture may move at different speeds, or
// in opposite directions. A newly uncovered edge has no inherited age.
// Return evidence only. The caller still checks registration, timing,
// identity, and a fresh receipt for the exact submitted original.
bool SignalHistory::transport(const SignalGrid& old,Transport mode) {
    const auto& curr=frames_[last_];
    const auto& now=curr.grid;
    const bool rev=curr.info.source.reversed,flip=curr.info.source.flip;
    Ages next{};
    std::bitset<2*w*h> claimed;
    const bool warming=mode==Transport::Prepare;
    const bool learning=mode!=Transport::Relink;
    unsigned inherited=0,carried=0;
    MotionProof persistentMotion{};
    persistentMotion.adjacent=true;
    unsigned candidates=0,supported=0,tracked=0,moving=0,regions=0,stable=0,mature=0;
    auto visible=[&](int i) {return flip?(h-1-i/w)*w+i%w:i;};
    const auto sharp=[&](const SignalGrid& g,int i,int step) {
        const int j=visible(i),d=flip && step==w?-step:step;
        if (masked(g.data(),j,d)) return false;
        const int contrast=delta(g[j].rgb,g[j+d].rgb);
        return contrast>=3 && contrast>delta(g[j-d].rgb,g[j].rgb) &&
               contrast>delta(g[j+d].rgb,g[j+2*d].rgb);
    };
    for (int y=5;y<h-5;++y) for (int x=5;x<w-5;++x) {
        const int i=y*w+x;
        const float q=z(now[i],rev);
        for (int axis=0;axis<2;++axis) {
            const int d=axis?w:1;
            inherited+=ages_[2*i+axis]!=0;
            const float r=z(now[i+d],rev);
            const int sign=boundary(q,r);
            if (!sign) continue;
            ++candidates;
            if (!sharp(now,i,d)) continue;
            ++supported;
            // Ambiguous predecessors do not carry history.
            int match=-1;
            for (int offset=-3;offset<=3;++offset) {
                const int j=i+offset*d;
                const float a=z(old[j],rev),b=z(old[j+d],rev);
                if (boundary(a,b)!=sign || boundary(a,q) || boundary(b,r) || !sharp(old,j,d)) continue;
                if (match>=0) {match=-1;break;}
                match=j;
            }
            if (match<0) continue;
            const unsigned cell=1u<<((y*3/h)*4+x*4/w);
            // Count a predecessor once even when two new edges both
            // point to it. A split cannot manufacture extra history.
            const int key=2*match+axis;
            const unsigned age=claimed[key] ? 1u : std::min(required,1u+ages_[key]);
            claimed.set(key);
            next[2*i+axis]=uint8_t(age);
            if(age>1) ++carried;
            ++tracked;
            if (age==required) {stable|=cell;++mature;}
            if (match!=i) {
                ++moving;
                regions|=cell;
                if (age>1) {
                    ++persistentMotion.matched;
                    persistentMotion.regions|=cell;
                }
            }
        }
    }
    proof_.candidates=candidates;
    proof_.persistent=mature;
    proof_.tracked=tracked;
    proof_.moving=moving;
    proof_.supported=supported;
    proof_.moved=moving;
    proof_.matched=tracked;
    proof_.regions=regions;
    if (learning) ages_=next;
    MotionProof motion{};
    motion.adjacent=true;
    motion.matched=moving;
    motion.regions=regions;
    if (supported<100 || 2*tracked<=supported || !motion.coherent()) return false;
    motion.regions=stable;
    motion.matched=mature;
    if (2*supported>candidates) return !warming || motion.coherent();
    // A weak or newly revealed boundary need not be visible in RGB. In
    // that case require a majority of previously tracked edges to survive,
    // distributed mature support AND movement on surviving edges. Cold
    // relinking is private and has a separate temporal proof in overlap().
    if (!learning) return true;
    return 2*carried>inherited && motion.coherent() && persistentMotion.coherent();
}

bool SignalHistory::overlap() {
    const auto& curr=frames_[last_];
    const auto& f=curr.info;
    auto prior=locked_info_;
    prior.source.token=f.source.token;
    const bool rev=f.source.reversed,flip=f.source.flip;
    if (!prior.stamp || f.stamp<=prior.stamp || !reference(prior,f) ||
        !transport(locked_,Transport::Relink) || !registered(curr.grid,rev,flip) ||
        conflicting_surface(locked_,curr.grid,rev,flip) || frozen_region(locked_,curr.grid,rev,flip))
        return false;
    if (2*proof_.supported>proof_.candidates) return true;
    // No persistent edge credit transfers through a rejected pair. Require
    // an independent displacement estimate and a two-way match against
    // the last verified grid, within the normal short reconnect interval.
    if (f.picture-prior.picture>3 || f.tick-prior.tick>=95) return false;
    const auto evidence=proof_;
    proof_={};
    proof_.adjacent=true;
    displacement(locked_);
    const bool fits=proof_.coherent();
    proof_=evidence;
    return fits && synchronous(locked_,curr.grid,rev,flip);
}

void SignalHistory::continuity() {
    const auto& prev=frames_[previous_];
    const auto& curr=frames_[last_];
    const auto& a=prev.info;
    const auto& b=curr.info;
    const bool warm=continuous_,trial=surface_trial(b.follow);
    continuous_=false;
    // A replacement token carries zero votes. Compare geometry only for
    // the same physical lifetime, queue (checked by DepthFollow), view and
    // generation. A replacement must demonstrate movement on this pair.
    const bool changed=a.source.token!=b.source.token;
    auto physical=a;
    physical.source.token=b.source.token;
    // Only the capture policy may mark an intentional short hold. A lost
    // readback, an unordered pair or a missed GPU receipt never qualifies.
    const bool reconnect=b.follow==FollowMode::Reconnect;
    const bool joined=reconnect ? b.picture>a.picture && b.picture-a.picture>=2 &&
        b.picture-a.picture<=3 && b.tick>=a.tick && b.tick-a.tick<95 : adjacent(a,b);
    if ((a.follow!=FollowMode::Admitted && !surface_trial(a.follow)) ||
        !a.stamp || b.stamp<=a.stamp || !same_source(physical,b) ||
        !joined || (changed && !trial) || (trial && !warm)) {
        ages_.fill(0);
        if (trial && a.stamp && b.stamp<=a.stamp) proof_.result=FollowResult::Receipt;
        return;
    }
    if (changed) {
        replacement_=b.source.token;
        relink_=true;
    }
    const bool rev=b.source.reversed,flip=b.source.flip;
    proof_.adjacent=!reconnect;
    if (warm && !changed && !reconnect && stationary(locked_,curr.grid,rev,flip)) {
        locked_info_=b;
        continuous_=true;
        proof_.result=FollowResult::Still;
        proof_.maintained=trial;
        return;
    }
    proof_.result=FollowResult::Motion;
    if (transport(prev.grid,Transport::Prepare)) {
        proof_.result=FollowResult::Registration;
        if (!registered(curr.grid,rev,flip,true)) return;
        proof_.result=FollowResult::Timing;
        if (!synchronous(prev.grid,curr.grid,rev,flip)) return;
        if (frozen_region(prev.grid,curr.grid,rev,flip) ||
            conflicting_surface(prev.grid,curr.grid,rev,flip)) {
            proof_.result=FollowResult::Conflict;
            return;
        }
        proof_.result=trial?FollowResult::Moving:FollowResult::Ready;
    } else {
        // Never reconnect or transfer on unchanged surfaces alone.
        // Two admitted originals with fresh receipts can establish the
        // reference without forcing the camera to move.
        if (changed || reconnect) return;
        if (!warm) {
            if (a.follow!=FollowMode::Admitted) return;
            if (!stationary(prev.grid,curr.grid,rev,flip) && !preserve(prev.grid)) return;
            proof_.result=FollowResult::Registration;
            if (!registered(prev.grid,rev,flip,true)) return;
            proof_.result=FollowResult::Ready;
        } else if (!preserve(prev.grid)) return;
    }
    locked_=curr.grid;
    locked_info_=b;
    continuous_=true;
    relink_=false;
    proof_.maintained=trial;
}

void SignalHistory::follow() {
    const auto& curr=frames_[last_];
    const auto& prev=frames_[previous_];
    const auto& f=curr.info;
    proof_={};
    const bool armed=anchored_;
    anchored_=false;
    const auto prior=streak_;
    streak_=0;
    const bool searching=f.follow==FollowMode::Search || f.follow==FollowMode::Reacquire;
    const bool reference_ok=fresh_;
    fresh_=false;
    proof_.result=FollowResult::Identity;
    const bool known=f.source.token && f.source.resource && f.generation && f.source.epoch;
    if (!known || (f.follow!=FollowMode::Admitted && !surface_trial(f.follow))) {
        continuous_=false;
        if (!known || !searching || !prior) ages_.fill(0);
    }
    if (!known) return;
    // Both motion estimators skip a border. A successful inner match
    // cannot validate non-finite/out-of-range depth elsewhere on this grid.
    // Leave the passive probe and its timestamps intact.
    if ((f.follow==FollowMode::Admitted || conditional(f.follow) || searching ||
         (relink_ && f.sampled)) && std::any_of(curr.grid.begin(),curr.grid.end(),
             [](const SignalPixel& p) { return !(p.z>=0 && p.z<=1); })) {
        continuous_=false;
        ages_.fill(0);
        admitted_={};
        replacement_=0;
        relink_=false;
        proof_.result=FollowResult::Conflict;
        return;
    }
    if (surface_trial(f.follow)) {
        continuity();
        if (f.source.token==admitted_.source.token || f.source.token==replacement_)
            last_stamp_=std::max(last_stamp_,f.stamp);
        return;
    }
    if (f.follow==FollowMode::Admitted) {
        continuity();
        anchored_=true;
        admitted_=f;
        replacement_=0;
        relink_=false;
        last_stamp_=f.stamp;
        conflict_=false;
        return;
    }
    auto origin=admitted_;
    if (replacement_) origin.source.token=replacement_;
    if (searching && (!admitted_.stamp || !same_source(origin,f) ||
        f.picture<=admitted_.picture || f.tick<admitted_.tick)) return;
    const bool fresh=f.stamp && f.stamp>last_stamp_;
    if (same_source(origin,f)) last_stamp_=std::max(last_stamp_,f.stamp);
    if (!searching && (f.follow!=FollowMode::Maintain || !armed)) {
        // The probe permitting a fresh search normally completes before
        // Search is scheduled. Do not lose that original of overlap.
        if (relink_ && f.sampled && fresh && same_source(origin,f) &&
            f.picture>admitted_.picture && f.tick>=admitted_.tick && overlap())
            relink_=false;
        return;
    }
    if (!fresh && (searching || f.stamp || last_stamp_ || f.source.writer)) {
        proof_.result=FollowResult::Receipt;
        return;
    }
    fresh_=searching;
    if (searching) {
        // Even across a missing original a known contradiction must not
        // be ignored. This is a veto only. No credit crosses the gap.
        // Quarantine an unsuccessful transfer. Its pixels cannot be
        // evidence for or against the next frame. overlap() uses locked_.
        if (!relink_ && !conflict_ && prev.info.stamp && reference(prev.info,f) &&
            conflicting_surface(prev.grid,curr.grid,f.source.reversed,f.source.flip)) conflict_=true;
        if (conflict_) { proof_.result=FollowResult::Conflict; return; }
        // A failed handover into a new token cannot bootstrap a different
        // depth range, even if its own subsequent images agree perfectly.
        // Establish overlap with the last trusted surfaces before starting
        // an independent series of motion proofs. Never publish this pair.
        if (relink_) {
            proof_.result=FollowResult::Motion;
            if (!overlap()) {
                fresh_=false;
                return;
            }
            relink_=false;
            proof_.result=FollowResult::Building;
            return;
        }
    }
    proof_.result=FollowResult::Gap;
    if (!adjacent(prev.info,f) || !reference(prev.info,f)) return;
    // The first post-rejection original is a baseline only. A stale
    // request already in the GPU queue cannot skip rebuilding the chain.
    if (searching && (!reference_ok || !prev.info.stamp || f.stamp<=prev.info.stamp)) return;
    proof_.adjacent=true;
    if (searching && prior==required && stationary(locked_,curr.grid,f.source.reversed,f.source.flip)) {
        streak_=required;
        proof_.result=FollowResult::Still;
        proof_.maintained=f.follow==FollowMode::Reacquire;
        return;
    }
    proof_.result=FollowResult::Motion;
    displacement(prev.grid);
    // Slow pans can move less than one cell per original. Resolve motion
    // over two steps only with an unbroken chain. Both adjacent colours
    // still have to reject each other's Z below.
    if (searching && !proof_.coherent() && adjacent(older_.info,prev.info) &&
        reference(older_.info,f) && f.tick-older_.info.tick<=100) {
        proof_.regions=proof_.matched=proof_.moved=0;
        displacement(older_.grid);
    }
    const bool direct=proof_.coherent();
    if (searching && (direct || prior==required)) {
        // Keep associations warm throughout the three independent proofs.
        // They may carry an already acquired scene, never start a search.
        const auto displacementProof=proof_;
        const bool overlap=transport(prev.grid,Transport::Recover);
        if (direct) {
            proof_.matched=displacementProof.matched;
            proof_.moved=displacementProof.moved;
            proof_.regions=displacementProof.regions;
        }
        else if (!overlap) {
            // Same source, same three independent search proofs. Only an
            // already complete series can carry across a local reveal.
            if (!preserve(prev.grid)) return;
            locked_=curr.grid;
            locked_info_=f;
            streak_=required;
            return;
        }
    } else if (!direct) return;
    proof_.result=FollowResult::Registration;
    if (!registered(curr.grid,f.source.reversed,f.source.flip,searching && prior==required)) return;
    if (!searching) {
        anchored_=proof_.maintained=true;
        proof_.result=FollowResult::Moving;
        return;
    }
    proof_.result=FollowResult::Timing;
    if (!synchronous(prev.grid,curr.grid,f.source.reversed,f.source.flip)) return;
    if (frozen_region(prev.grid,curr.grid,f.source.reversed,f.source.flip)) {
        proof_.result=FollowResult::Conflict;
        return;
    }
    streak_=std::min(required,prior+1);
    if (ready()) locked_=curr.grid;
    proof_.maintained=f.follow==FollowMode::Reacquire && prior==required;
    proof_.result=proof_.maintained ? FollowResult::Moving :
                  ready() ? FollowResult::Ready : FollowResult::Building;
}

void SignalHistory::displacement(const SignalGrid& previous) {
    const auto& curr=frames_[last_];
    const auto& f=curr.info;
    struct Patch { int index,step; };
    struct Region { Patch patches[8]{}; unsigned count=0; };
    Region regions[12]{};
    const auto* a=previous.data();
    const auto* b=curr.grid.data();
    const bool rev=f.source.reversed,flip=f.source.flip;
    // Find a unique displaced depth boundary of the same polarity along
    // its normal. Require the two colour edges to have traded positions.
    // Stationary scenery, an overlay and a one-frame lag are not motion.
    const auto edge=[&](const SignalPixel* p,int i,int step) {
        return boundary(z(p[i],rev),z(p[i+step],rev));
    };
    const auto contrast=[](const SignalPixel* p,int j,int d) {
        return delta(p[j].rgb,p[j+d].rgb);
    };
    for (int y=5;y<h-5;++y) for (int x=5;x<w-5;++x) {
        const int i=y*w+x,j=flip?(h-1-y)*w+x:i;
        for (const int step:{1,w}) {
            const int sign=edge(b,i,step);
            if (!sign || edge(a,i,step)==sign) continue;
            const int d=flip && step==w?-step:step;
            if (masked(a,j,d) || masked(b,j,d)) continue;
            ++proof_.moved;
            int offset=0;
            for (int k=-3;k<=3;++k) if (k && edge(a,i+k*step,step)==sign) {
                if (offset) { offset=0; break; }
                offset=k;
            }
            if (!offset || edge(b,i+offset*step,step)) continue;
            const int old=j+offset*d;
            if (masked(a,old,d) || masked(b,old,d)) continue;
            const int was=contrast(a,old,d),now=contrast(b,j,d);
            if (was<3 || now<3 || was<=2*contrast(a,j,d) || now<=2*contrast(b,old,d)) continue;
            // Each edge must also win locally. Contrast is assessed within
            // its own original, so a change of exposure is not displacement.
            if (was<=std::max(contrast(a,old-d,d),contrast(a,old+d,d)) ||
                now<=std::max(contrast(b,j-d,d),contrast(b,j+d,d))) continue;
            ++proof_.matched;
            const int cell=(y*3/h)*4+x*4/w;
            auto& region=regions[cell];
            // Bounded sample covering the whole tile, even with many edges.
            const auto count=++region.count;
            const unsigned pos=count<=8 ? count-1 : (uint32_t(i)*2654435761u)%count;
            if (pos<8) region.patches[pos]={i,step};
        }
    }
    if (proof_.matched<24) return;
    // A weak or textureless boundary casts no ballot. For each informative
    // region estimate displacement *independently* in Z and in RGB, allowing
    // diagonal motion. Reject a region if the minima disagree, if keeping
    // the old position is just as good or if the match is ambiguous in only
    // one modality (e.g. colour sliding along a straight depth edge).
    const auto visible=[&](int p){return flip?(h-1-p/w)*w+p%w:p;};
    const auto light=[](const SignalPixel& p) {
        return int(54*(p.rgb&255)+183*((p.rgb>>8)&255)+19*((p.rgb>>16)&255));
    };
    unsigned tested=0;
    for (unsigned cell=0;cell<12;++cell) {
        const auto& region=regions[cell];
        if (region.count<4) continue;
        ++tested;
        const int n=int(std::min(region.count,8u));
        float min_z=1e9f,min_c=1e9f,zero_z=0,zero_c=0;
        uint64_t zm=0,cm=0;
        for (int dy=-3;dy<=3;++dy) for (int dx=-3;dx<=3;++dx) {
            const int shift=dy*w+dx;
            float ez=0,ec=0;
            for (int k=0;k<n;++k) {
                const auto [p,d]=region.patches[k];
                const int tangent=d==1?w:1;
                const int i=visible(p),j=visible(p+shift);
                const float scale_a=float(std::max(3*256,std::abs(light(a[visible(p+shift+d)])-light(a[j]))));
                const float scale_b=float(std::max(3*256,std::abs(light(b[visible(p+d)])-light(b[i]))));
                for (const int q:{p,p+d,p-d,p+2*d,p-tangent,p+d+tangent,p+2*tangent,p+d-2*tangent}) {
                    const float u=z(a[q+shift],rev),v=z(b[q],rev);
                    const auto& old=a[visible(q+shift)];
                    const auto& current=b[visible(q)];
                    if (u<0 || v<0 || ((old.rgb|current.rgb)>>24)) {
                        ez+=1; ec+=1; continue;
                    }
                    ez+=std::abs(u-v)/std::max(.00005f,std::max(u,v));
                    const float left=float(light(old)-light(a[j]))/scale_a;
                    const float right=float(light(current)-light(b[i]))/scale_b;
                    ec+=std::min(1.f,std::abs(left-right));
                }
            }
            if (!shift) {zero_z=ez; zero_c=ec;}
            const uint64_t bit=uint64_t(1)<<((dy+3)*7+dx+3);
            if (ez<min_z) { min_z=ez; zm=0; }
            if (ec<min_c) { min_c=ec; cm=0; }
            if (ez==min_z) zm|=bit;
            if (ec==min_c) cm|=bit;
        }
        if (zm!=cm || !zm || min_z*2>=zero_z || min_c*2>=zero_c) continue;
        // The fit used only displaced, visible edges. Check it on the rest
        // of the tile too: half-cell motion can otherwise look like a full
        // step by selecting just the boundaries that crossed a sample.
        // Resolve flat tangential directions by the shortest displacement.
        int best=0,length=100;
        for (auto mask=zm;mask;mask&=mask-1) {
            const int pos=std::countr_zero(mask);
            const int dx=pos%7-3,dy=pos/7-3;
            if (dx*dx+dy*dy<length) {
                length=dx*dx+dy*dy;
                best=dy*w+dx;
            }
        }
        const int x0=int(cell%4)*w/4,y0=int(cell/4)*h/3;
        float still=0,shifted=0;
        for (int y=std::max(3,y0);y<std::min(h-3,y0+h/3);++y)
            for (int x=std::max(3,x0);x<std::min(w-3,x0+w/4);++x) {
                const int p=y*w+x;
                if ((a[visible(p)].rgb|a[visible(p+best)].rgb|b[visible(p)].rgb)>>24) continue;
                const float v=z(b[p],rev),u=z(a[p],rev),q=z(a[p+best],rev);
                if (v<0 || u<0 || q<0) continue;
                const float scale=std::max(.00005f,std::max(v,std::max(u,q)));
                still+=std::abs(v-u)/scale;
                shifted+=std::abs(v-q)/scale;
            }
        if (shifted*2<still) proof_.regions|=1u<<cell;
    }
    if (unsigned(std::popcount(proof_.regions))*2<=tested) proof_.regions=0;
}

void SignalHistory::measure() {
    const auto& f=frames_[last_];
    const auto& tag=f.info;
    const auto& prior=frames_[previous_];
    const auto& older=frames_[baseline_];
    const bool prev=adjacent(prior.info,tag);
    const auto* past=(prev || prior.info.sampled) && reference(prior.info,tag) ? &prior :
                     reference(older.info,tag) ? &older : nullptr;
    const auto* before=prev ? prior.grid.data() : nullptr;
    DepthSignals r;
    r.generation=tag.generation; r.token=tag.source.token; r.resource=tag.source.resource;
    r.tick=tag.tick; r.picture=tag.picture; r.flip=tag.source.flip;
    if (past) { r.reference=past->info.picture; r.elapsed=tag.tick-past->info.tick; }
    const bool reverse=tag.source.reversed;
    int live=0,stable=0,kept=0,colours=0,gradients=0;
    float light=0,total=0,relative=0,at_edges=0;
    Match now;
    for (int y=2;y<h-2;++y) for (int x=2;x<w-2;++x) {
        const int i=y*w+x,j=r.flip ? (h-1-y)*w+x : i;
        const auto rgb=f.grid[j].rgb;
        if (!(rgb>>24)) {
            ++colours;
            light+=float(54*(rgb&255)+183*((rgb>>8)&255)+19*((rgb>>16)&255))/256.f;
        }
        const float a=z(f.grid[i],reverse);
        if (a>0) ++live;
        const float old=past ? z(past->grid[i],reverse) : -1;
        if (a>=0 && old>=0 && (a>0 || old>0)) {
            ++r.overlap;
            if (std::abs(a-old)<=.05f*std::max(a,old)) ++stable;
        }
        for (const int step:{1,w}) {
            const int d=r.flip && step==w ? -w : step;
            if (!((rgb|f.grid[j+d].rgb)>>24)) {
                ++gradients;
                total+=float(delta(rgb,f.grid[j+d].rgb));
            }
            const int sign=boundary(a,z(f.grid[i+step],reverse));
            if (!sign) continue;
            ++r.edges;
            if (past && sign==boundary(old,z(past->grid[i+step],reverse))) ++kept;
            if (masked(f.grid.data(),j,d) || masked(before,j,d)) continue;
            static_assert(2*w*h<=65536);
            contours_[now.count]=uint16_t(2*j+(step==w));
            observe(now,f.grid.data(),j,d,&relative,&at_edges);
        }
    }
    r.occupied=float(live)/((w-4)*(h-4));
    if (r.overlap>=32) r.stable=float(stable)/r.overlap;
    if (past && r.edges>=12) r.retained=float(kept)/r.edges;
    r.contrast=gradients ? total/gradients : -1;
    r.brightness=colours ? light/colours : -1;
    r.compared=uint32_t(now.count);
    if (now.count>=12) {
        r.at_edges=at_edges/now.count;
        r.relative=relative/now.count;
    }
    pending_=r;
}

std::optional<DepthSignals> SignalHistory::complete(const SignalFrame* next,std::span<const SignalPixel> pixels) {
    if (!pending_) return {};
    auto r=*pending_;
    pending_.reset();
    const auto& f=frames_[last_];
    const auto& prior=frames_[previous_];
    const auto* before=adjacent(prior.info,f.info) ? prior.grid.data() : nullptr;
    const auto* after=next && adjacent(f.info,*next) ? pixels.data() : nullptr;
    Match minus,now,plus;
    for (unsigned n=0;n<r.compared;++n) {
        const int j=contours_[n]/2,d=(contours_[n]&1) ? (r.flip ? -w : w) : 1;
        if (masked(after,j,d)) continue;
        observe(now,f.grid.data(),j,d);
        observe(minus,before,j,d);
        observe(plus,after,j,d);
    }
    r.compared=uint32_t(now.count);
    r.before=minus.mean(); r.current=now.mean(); r.after=plus.mean();
    return r;
}

std::string DepthSignals::report() const {
    const auto metric=[](float v) {
        if (v<0 || !std::isfinite(v)) return std::string("NA");
        char text[32]; std::snprintf(text,sizeof text,"%.3f",v); return std::string(text);
    };
    using std::to_string;
    return "Depth signals: picture "+to_string(picture)+" tick "+to_string(tick)+
           " R"+to_string(resource)+" #"+to_string(token)+(flip?" flipped":" upright")+
           " reference "+(reference ? to_string(reference)+" dt_ms "+to_string(elapsed) : "NA")+
           " occupied "+metric(occupied)+" overlap "+to_string(overlap)+" stable "+metric(stable)+
           " edges "+to_string(edges)+" retained "+metric(retained)+" luma "+metric(brightness)+
           " contrast "+metric(contrast)+" at-edges "+metric(at_edges)+" relative "+metric(relative)+
           " compared "+to_string(compared)+" colour[-1/0/+1] "+metric(before)+"/"+metric(current)+"/"+metric(after);
}

} // namespace sj3d
