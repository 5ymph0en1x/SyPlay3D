#pragma once
#include "core/depth_signals.h"
#include "core/colour_columns.h"
#include <algorithm>
#include <bit>
#include <cmath>

// A small organised point cloud, local to the capture process. Fit a new
// camera transform for each pair. A fit never provides pixels to either eye.
namespace sj3d::cloud {
constexpr int W=kSignalWidth,H=kSignalHeight;
struct Point {
    float x,y,z;
    Point operator+(Point b) const { return {x+b.x,y+b.y,z+b.z}; }
    Point operator*(float s) const { return {x*s,y*s,z*s}; }
    float dot(Point p) const { return x*p.x+y*p.y+z*p.z; }
    Point cross(Point p) const { return {y*p.z-z*p.y,z*p.x-x*p.z,x*p.y-y*p.x}; }
};
struct Pose {
    Point rotation{},translation{};
    Point apply(Point p) const {
        // Small inter-frame twist, with the second-order rotation term.
        const auto d=rotation.cross(p);
        return p+d+rotation.cross(d)*.5f+translation;
    }
};

// For an infinite perspective projection the hardware value is inverse
// distance up to scale. The game supplies neither intrinsics nor near/far.
// Use unit horizontal focal length in NDC and scale by the same typical
// inverse depth in BOTH frames. The fit is relative, never metric.
struct View {
    float fx,fy,scale;
    bool reversed,flip;
    float q(const SignalPixel& p) const { return (reversed?p.z:1-p.z)*scale; }
    Point ray(int x,int y) const { return {(float(x)+.5f-W*.5f)/fx,(float(y)+.5f-H*.5f)/fy,1}; }
    int colour(int i) const {return flip ? (H-1-i/W)*W+i%W:i;}
    bool project(Point p,float& x,float& y) const {
        if (!(p.z>0)) return false;
        x=fx*p.x/p.z+W*.5f-.5f;
        y=fy*p.y/p.z+H*.5f-.5f;
        return x>=1 && x<W-2 && y>=1 && y<H-2;
    }
    // A planar patch is affine in inverse depth. Its normal is normalised
    // such that n.p=1. Never estimate a normal across a silhouette.
    bool plane(const SignalGrid& g,int x,int y,Point& n) const {
        const int i=y*W+x;
        const float k=q(g[i]),l=q(g[i-1]),r=q(g[i+1]),u=q(g[i-W]),d=q(g[i+W]);
        if (!(k>.001f) || !(l>0 && r>0 && u>0 && d>0) ||
            std::abs(l+r-2*k)+std::abs(u+d-2*k)>.012f*k ||
            std::abs(l-r)+std::abs(d-u)>.20f*k) return false;
        const float a=fx*(r-l)*.5f,b=fy*(d-u)*.5f;
        const auto v=ray(x,y);
        n={a,b,k-a*v.x-b*v.y};
        return true;
    }
};

// Robust point-to-plane ICP, six unknowns and a fixed memory/time budget.
// Normalise the columns before elimination. A single flat wall cannot
// establish camera motion. Reject ill-conditioned fits instead of damping
// an unobservable direction into an apparently valid transform.
struct Equations {
    double a[6][7]{};
    unsigned pairs=0;
    void add(Point p,Point normal,float residual) {
        const auto w=p.cross(normal);
        const double row[]={w.x,w.y,w.z,normal.x,normal.y,normal.z,-residual};
        const double weight=.005/std::max(.005,std::abs(double(residual)));
        for(int i=0;i<6;++i)for(int j=i;j<7;++j)a[i][j]+=weight*row[i]*row[j];
        ++pairs;
    }
    bool step(Pose& pose) {
        double scale[6]{};
        for(int i=0;i<6;++i) {
            if (!(a[i][i]>.0001*pairs)) return false;
            scale[i]=1/std::sqrt(a[i][i]);
        }
        for(int i=0;i<6;++i) {
            for(int j=i;j<6;++j)a[j][i]=a[i][j]=a[i][j]*scale[i]*scale[j];
            a[i][6]*=scale[i];
        }
        for(int i=0;i<6;++i) {
            if (!(a[i][i]>.0002)) return false;
            for(int j=6;j>=i;--j)a[i][j]/=a[i][i];
            for(int k=0;k<6;++k)if(k!=i)
                for(int j=6;j>=i;--j)a[k][j]-=a[k][i]*a[i][j];
        }
        const auto delta=[&](int i){return float(a[i][6]*scale[i]);};
        pose.rotation=pose.rotation+Point{delta(0),delta(1),delta(2)};
        pose.translation=pose.translation+Point{delta(3),delta(4),delta(5)};
        return pose.rotation.dot(pose.rotation)<.01f && pose.translation.dot(pose.translation)<.0225f;
    }
};
inline int difference(uint32_t a,uint32_t b) {
    int peak=0;
    for(unsigned i:{0u,8u,16u})peak=std::max(peak,std::abs(int(a>>i&255)-int(b>>i&255)));
    return peak;
}
inline bool same_sample(float a,float b) {
    if (a==b) return true;
    const auto x=std::bit_cast<uint32_t>(a),y=std::bit_cast<uint32_t>(b);
    return x+1==y || y+1==x;
}
// Cover the edges as well as the centre. Empty quadrants have no points
// to vote against an otherwise excellent fit. Check them in sensor space
// before excluding missing points from the fit, including during learning.
inline bool contradictory_patch(const SignalGrid& old,const SignalGrid& now,bool rev,bool flip) {
    // Never let a whole tile vanish from the support of a camera fit.
    // All pixels are checked, including the border omitted by the fit.
    for(int k=0;k<12;++k) {
        bool had=false,has=false,frozen=true,varied=false,colour_changed=false;
        bool lit=false,visible=false;
        const int row=H*(k/4)/3,col=W*(k%4)/4;
        const float initial=old[row*W+col].z;
        for(int y=row;y<row+H/3 && (!has || frozen || !visible);++y)for(int x=col;x<col+W/4;++x) {
            const int i=y*W+x;
            had|=(rev?old[i].z:1-old[i].z)>0;
            has|=(rev?now[i].z:1-now[i].z)>0;
            // A stationary wall beside an opening is valid when BOTH
            // channels are stationary. Only a one-sided freeze is evidence.
            const int j=flip?(H-1-y)*W+x:i;
            colour_changed|=old[j].rgb!=now[j].rgb;
            varied|=!same_sample(initial,old[i].z);
            frozen&=same_sample(old[i].z,now[i].z);
            lit|=(old[j].rgb&0xffffffu)!=0;
            visible|=(now[j].rgb&0xffffffu)!=0;
            if(has && !frozen && visible)break;
        }
        if((had && !has) || (lit && !visible) || (varied && frozen && colour_changed))return true;
    }
    // A flat, textureless area alone cannot settle a partial freeze.
    // Compare every cell of a quadrant when one channel may be identical.
    // In a moving scene an entire plane changing alone is ambiguous.
    for(int y0:{0,H/2})for(int x0:{0,W/2}) {
        bool rgb=true,depth=true;
        for(int y=y0;(rgb || depth) && y<y0+H/2;++y)for(int x=x0;x<x0+W/2;++x) {
            const int i=y*W+x,j=flip?(H-1-y)*W+x:i;
            depth&=same_sample(old[i].z,now[i].z);
            rgb&=old[j].rgb==now[j].rgb;
            if(!rgb && !depth)break;
        }
        if(rgb!=depth)return true;
    }
    for(int y0:{0,H/4,H/2})for(int x0:{0,W/4,W/2}) {
        float a0=0,b0=0;
        bool same=true,structure=false,changed=false,frozen=true;
        unsigned before=0,after=0,jump=0,lit=0,visible=0;
        for(int y=y0;y<y0+H/2;y+=2)for(int x=x0;x<x0+W/2;x+=2) {
            const int i=y*W+x,j=flip?(H-1-y)*W+x:i;
            const float a=rev?old[i].z:1-old[i].z,b=rev?now[i].z:1-now[i].z;
            before+=a>0;
            after+=b>0;
            if(a>0 && b>0 && !a0) {a0=a;b0=b;}
            same&=(a>0)==(b>0) && std::abs(a*b0-b*a0)<=1.e-5f*a*b0;
            jump+=std::abs(a-b)>.27f*std::max(a,b);
            structure|=a>0 && std::abs(a-a0)>.05f*a0;
            const auto prior=old[j].rgb,next=now[j].rgb;
            if(!((prior|next)>>24)) {
                lit+=prior!=0;
                visible+=next!=0;
                frozen&=prior==next;
                changed|=difference(prior,next)>2;
            }
        }
        if((before>=40 && !after) || (lit>=40 && !visible)) return true;
        if(same && structure && changed)return true;
        if((frozen && jump) || (before>=40 && 2*jump>before))return true;
    }
    return false;
}

// Compare the local colour gradient at Z discontinuities with the same
// gradient shifted in sensor coordinates. Keep four overlapping half-views
// separate: the other half cannot outvote a synchronisation error.
struct Registration {
    bool local=false,axial=false;
    unsigned centred[2]{},displaced[2]{},weak=0;
    unsigned stronger=0; // Neighbour wins in total unmasked contrast on the same axis.
    // Tiles with a Z edge below the colour noise floor, and directions
    // preferred in both contrast mass and number of local colour peaks.
    unsigned silent=0,shift[4]{}; // -x, +x, -y, +y

    bool repeated_shift(const Registration& old) const {
        if(local || old.local)return false;
        for(int d=0;d<4;++d)
            if((stronger&(1u<<d)) && (old.shift[d]&shift[d]))return true;
        return false;
    }
};
inline Registration registration(const SignalGrid& g,bool reversed,bool flip) {
    struct Scores { int n=0,centre=0,shift[8]{}; };
    Scores scores[4]{},across[4]{};
    struct Axis {
        int count=0,centre=0,minus=0,plus=0;
        int peaks=0,back=0,ahead=0;
    };
    // Reuse column jumps for the competing positions. Keep the centre,
    // mass and peak counts on the independent raw RGB samples.
    const ColourColumns columns(g);
    Registration result{};
    Axis tiles[12][2]{};
    const int offsets[]={-1,1,-W,W,-W-1,-W+1,W-1,W+1};
    for(int y=3;y<H-3;++y)for(int x=3;x<W-3;++x) {
        const int i=y*W+x,j=flip?(H-1-y)*W+x:i;
        const float q=reversed?g[i].z:1-g[i].z;
        for(int d:{1,W}) {
            const float b=reversed?g[i+d].z:1-g[i+d].z;
            if(std::abs(q-b)<std::max(.00005f,.27f*std::max(q,b)))continue;
            const int k=flip && d==W?-W:d;
            auto edge=[&](int p){
                if((g[p].rgb|g[p+k].rgb|g[p-k].rgb|g[p+2*k].rgb)>>24)return 0;
                const int delta=columns.jump(p,k);
                const int side=columns.jump(p-k,k)+columns.jump(p+k,k);
                return delta<2?0:delta*256/(delta+side);
            };
            auto& a=scores[x<W/2?0:1];
            auto& c=scores[y<H/2?2:3];
            ++a.n; ++c.n;
            const int value=edge(j);
            a.centre+=value; c.centre+=value;
            // Test the component normal to each silhouette separately.
            // Horizontal seams do not establish horizontal alignment.
            auto& line=across[d==1 ? (x<W/2?0:1) : (y<H/2?2:3)];
            ++line.n;
            line.centre+=value;
            // Compare the same unmasked depth edges with both neighbours
            // on their normal. Keep raw differences for the temporal test.
            if(!((g[j].rgb|g[j-k].rgb|g[j+k].rgb|g[j+2*k].rgb)>>24)) {
                const int zone=4*(y*3/H)+x*4/W;
                auto& tile=tiles[zone][d==1?0:1];
                const int centre=difference(g[j].rgb,g[j+k].rgb);
                const int minus=difference(g[j-k].rgb,g[j].rgb);
                const int plus=difference(g[j+k].rgb,g[j+2*k].rgb);
                if(centre<3)result.silent|=1u<<zone;
                ++tile.count;
                tile.centre+=centre;
                tile.minus+=minus;
                tile.plus+=plus;
                tile.peaks+=centre>=2 && centre>minus && centre>plus;
                tile.back+=minus>=2 && minus>centre && minus>plus;
                tile.ahead+=plus>=2 && plus>centre && plus>minus;
            }
            line.shift[0]+=edge(j-k);
            line.shift[1]+=edge(j+k);
            for(int t=0;t<8;++t) {
                const int other=edge(j+offsets[t]);
                a.shift[t]+=other; c.shift[t]+=other;
            }
        }
    }
    // Pool within each axis, never across directions. The fallback still
    // needs a spatial peak on both axes to reject persistent offsets.
    struct Contrast { int centre=0,minus=0,plus=0; } total[2]{};
    for(int k=0;k<12;++k)for(int axis=0;axis<2;++axis) {
        const auto& tile=tiles[k][axis];
        total[axis].centre+=tile.centre;
        total[axis].minus+=tile.minus;
        total[axis].plus+=tile.plus;
        // A direction alone is insufficient. Test these weak peaks
        // against the independently fitted motion below.
        if(tile.minus>tile.centre && tile.back>tile.peaks)result.shift[2*axis]|=1u<<k;
        if(tile.plus>tile.centre && tile.ahead>tile.peaks)result.shift[2*axis+1]|=1u<<k;
        if(tile.count<12)continue;
        if(!tile.centre)result.weak|=1u<<k;
        // Require independent agreement in contrast mass AND in the
        // number of strict local maxima. A lone bright edge cannot
        // establish a displacement against a field of dark contours.
        if(tile.peaks>=12 && tile.centre>tile.minus+tile.plus)
            result.centred[axis]|=1u<<k;
        if((tile.back>=12 && tile.back>tile.peaks+tile.ahead && tile.minus>tile.centre+tile.plus) ||
           (tile.ahead>=12 && tile.ahead>tile.peaks+tile.back && tile.plus>tile.centre+tile.minus))
            result.displaced[axis]|=1u<<k;
    }
    for(int a=0;a<2;++a) {
        if(total[a].minus>total[a].centre)result.stronger|=1u<<(2*a);
        if(total[a].plus>total[a].centre)result.stronger|=2u<<(2*a);
    }
    result.axial=true;
    for(int i:{0,2}) {
        const auto& a=across[i];
        const auto& b=across[i+1];
        if(a.n+b.n<12 || a.centre+b.centre<=std::max(
                a.shift[0]+b.shift[0],a.shift[1]+b.shift[1]))result.axial=false;
    }
    for(const auto& line:across)
        if(line.n<12 || std::max(line.shift[0],line.shift[1])>=line.centre)return result;
    int supported=0;
    for(const auto& s:scores) {
        if(s.n<12)continue;
        if(!s.centre || *std::max_element(s.shift,s.shift+8)>=s.centre)return result;
        ++supported;
    }
    result.local=supported>=3;
    return result;
}

// For an ambiguous silhouette, test the fitted motion against competing
// explanations. A good global fit can hide a locally delayed half-view.
// In each quadrant *both* channels must independently prefer the predicted
// displacement over zero and its eight neighbours on identical support.
enum class Match { Parallax, Unknown, Conflict, Joint };
inline Match common_motion(const SignalGrid& old,const SignalGrid& now,const View& view,const Pose& pose) {
    constexpr int offsets[]={0,-1,1,-W,W,-W-1,-W+1,W-1,W+1};
    struct Region {
        float depth[10]{};
        unsigned rgb[10]{},points=0;
    };
    Region regions[4]{};
    for(int y=2;y<H-2;y+=2)for(int x=2;x<W-2;x+=2) {
        if(!(x%3) && !(y%3))continue;
        const int i=y*W+x;
        const float q=view.q(now[i]);
        const auto rgb=now[view.colour(i)].rgb;
        if(q<=.001f || rgb>>24)continue;
        const Point p=pose.apply(view.ray(x,y)*(1/q));
        float u,v;
        if(!view.project(p,u,v))continue;
        const int j=int(v+.5f)*W+int(u+.5f);
        // A rotation induces the same homography at every range. Allow
        // this certificate only when lateral parallax is sub-pixel
        // throughout the field. No average can hide a near obstacle.
        const auto t=pose.translation;
        const float dz=p.z-t.z;
        if(std::abs(view.fx*t.x-(u+.5f-W*.5f)*t.z)>=.5f*dz ||
           std::abs(view.fy*t.y-(v+.5f-H*.5f)*t.z)>=.5f*dz)return Match::Parallax;
        if(i==j)continue;
        auto& r=regions[2*(y>=H/2)+(x>=W/2)];
        unsigned mask=old[view.colour(i)].rgb;
        for(int d:offsets)mask|=old[view.colour(j+d)].rgb;
        if(mask>>24)continue;
        ++r.points;
        for(int k=0;k<10;++k) {
            const int pos=k==9?i:j+offsets[k];
            r.depth[k]+=std::min(.05f,std::abs(view.q(old[pos])*p.z-1));
            r.rgb[k]+=std::min(32,difference(old[view.colour(pos)].rgb,rgb));
        }
    }
    bool joint=true;
    for(const auto& r:regions) {
        if(r.points<40) {joint=false;continue;}
        for(int k=1;k<10;++k) {
            // A spatial edge may favour a wrong shift by one grey level.
            // A competing shift preferred by Z but contradicted by RGB
            // (or vice versa) invalidates even a strong silhouette score.
            if((r.depth[k]<r.depth[0] && r.rgb[k]>r.rgb[0]) ||
               (r.rgb[k]<r.rgb[0] && r.depth[k]>r.depth[0]))return Match::Conflict;
            if(r.depth[0]>=r.depth[k] || r.rgb[0]>=r.rgb[k])joint=false;
        }
    }
    return joint?Match::Joint:Match::Unknown;
}

inline bool distributed(unsigned mask) {
    return std::popcount(mask)>=6 && (mask&0xf) && (mask&0xf00);
}

// Compare the fitted displacement to a one-cell error on either axis.
// Interpolate the four costs, not the depths: an interpolated Z would
// manufacture a surface at each silhouette. All five hypotheses use
// exactly the same rays. No score in a neighbouring tile can help.
enum class Alignment { Unknown, Shifted, Joint };
struct Disagreement {
    unsigned directions=0,strong=0,closer=0;
    bool corroborates(const Disagreement& other,bool ambiguous) const {
        const auto common=directions & other.directions;
        return ambiguous ? common!=0 : (common & (strong | other.strong))!=0;
    }
};
template<bool with_colour>
inline Alignment local_motion(const SignalGrid& old,const SignalGrid& now,const View& view,
                              const Pose& pose,unsigned tile,const Registration& evidence,
                              const Pose* prior=nullptr,bool challenge=false,
                              Disagreement* opposing=nullptr,int stride=1) {
    constexpr int shift[]={0,-1,1,-W,W};
    constexpr float cap=.05f; // same bounded residual as common_motion
    float depth[5]{},colour[5]{},still_depth=0,still_colour=0;
    int used=0;
    const int left=tile%4*W/4,top=tile/4*H/3;
    for(int y=std::max(top,2);y<std::min(top+H/3,H-2);y+=stride)
        for(int x=std::max(left,2);x<std::min(left+W/4,W-2);x+=stride) {
            const int i=y*W+x;
            const float q=view.q(now[i]);
            const auto rgb=now[view.colour(i)].rgb;
            if(q<=.001f || rgb>>24)continue;
            Point p=pose.apply(view.ray(x,y)*(1/q));
            if(prior)p=prior->apply(p);
            float u,v;
            if(!view.project(p,u,v) || u<2 || v<2 || u>=W-3 || v>=H-3)continue;
            const int j=int(v)*W+int(u);
            const float a=u-int(u),b=v-int(v);
            const float weight[]={(1-a)*(1-b),a*(1-b),(1-a)*b,a*b};
            if(challenge) {
                if(x<=left || x>=left+W/4-1 || y<=top || y>=top+H/3-1)continue;
                const auto base=old[view.colour(i)].rgb;
                if(base>>24)return Alignment::Unknown;
                still_depth+=std::min(cap,std::abs(view.q(old[i])/q-1));
                still_colour+=float(std::min(32,difference(base,rgb)));
            }
            ++used;
            for(int k=0;k<5;++k)for(int corner=0;corner<4;++corner) {
                const int idx=j+shift[k]+corner%2+(corner/2)*W;
                depth[k]+=weight[corner]*std::min(cap,std::abs(view.q(old[idx])*p.z-1));
                if constexpr(with_colour) {
                    const auto c=old[view.colour(idx)].rgb;
                    if(c>>24)return Alignment::Unknown;
                    colour[k]+=weight[corner]*float(std::min(32,difference(c,rgb)));
                }
            }
        }
    if(opposing && used>=40) {
        for(int k=1;k<5;++k) {
            if(depth[k]+8*cap<depth[0])opposing->closer|=1u<<(k-1);
            if(depth[k]<depth[0] && colour[k]>colour[0]) {
                opposing->directions|=1u<<(k-1);
                if(depth[0]>depth[k]+8*cap)opposing->strong|=1u<<(k-1);
            }
            // A colour shift has the opposite sign in depth coordinates.
            if(colour[k]<colour[0] && depth[k]>depth[0]+8*cap)
                opposing->directions|=1u<<((k-1)^1);
        }
    }
    if(challenge && (!still_depth || !still_colour ||
        (prior && (depth[0]>=still_depth || colour[0]>=still_colour))))return Alignment::Unknown;
    bool joint=with_colour && used>=40;
    for(int k=1;k<5;++k) {
        // A large depth error is sufficient on its own. For a smaller
        // advantage the spatial peak must move the same way, while the
        // observed colour motion independently contradicts that shift.
        const bool displaced=(evidence.shift[k-1]&(1u<<tile)) && colour[k]>colour[0];
        if(depth[k]+8*cap<depth[0] || (displaced && depth[k]<depth[0]))
            return Alignment::Shifted;
        if(depth[k]<=depth[0] || colour[k]<=colour[0])joint=false;
    }
    return joint?Alignment::Joint:Alignment::Unknown;
}

inline Pose rescaled(const CloudProof& fit,const View& view) {
    return {{fit.pitch,fit.yaw,fit.roll},Point{fit.dx,fit.dy,fit.dz}*(fit.scale/view.scale)};
}

// A duplicated scan line may be legitimate at a clamped border. It is
// a reason to challenge motion, never a depth contradiction by itself.
struct Seams {
    // Depth-only copies split the channels. New or split lines are suspect.
    unsigned repeated=0,suspect=0,split=0,border=0,broken=0,axis[4]{};
};
inline Seams seams(const SignalGrid& old,const SignalGrid& now,const View& view,const Pose& pose) {
    Seams out;
    unsigned internal[2]{};
    for(int k=0;k<12;k++) {
        const int left=k%4*W/4,top=k/4*H/3;
        for(int d:{1,W})for(int sign:{-1,1}) {
            const int a=left+(d==1 && sign>0?W/4-1:0);
            const int b=top+(d==W && sign>0?H/3-1:0);
            const bool edge=d==1?(a==0 || a==W-1):(b==0 || b==H-1);
            const int offset=(edge?-sign:sign)*d;
            bool equal=true,was=true,same_rgb=true,flat=true;
            for(int n=0;n<(d==1?H/3:W/4);n++) {
                const int i=b*W+a+n*(d==1?W:1);
                const int j=i+offset;
                if(now[i].z!=now[j].z) { equal=false;break; }
                was&=old[i].z==old[j].z;
                flat&=now[i].z==now[i-2*sign*d].z;
                same_rgb&=now[view.colour(i)].rgb==now[view.colour(j)].rgb;
            }
            if(equal) {
                const bool normal=d==1 ? std::abs(pose.rotation.y)>std::abs(pose.rotation.x) :
                                         std::abs(pose.rotation.x)>std::abs(pose.rotation.y);
                out.repeated|=1u<<k;
                out.axis[(d==1?0:2)+(sign>0)]|=1u<<k;
                if(!was && !flat) {
                    if(edge && normal)out.border|=1u<<k;
                    if(!edge && !same_rgb)internal[d==W]|=1u<<k;
                }
                if(!same_rgb || !was)out.suspect|=1u<<k;
                if(!same_rgb)out.split|=1u<<k;
            }
        }
    }
    // At an internal boundary require both adjacent regions to report
    // the same isolated break. Extended flat bands and a wrap to the
    // next row of tiles do not count as a second observation.
    for(int axis=0;axis<2;++axis) {
        const int stride=axis?4:1;
        const unsigned left=out.axis[2*axis],right=out.axis[2*axis+1];
        const unsigned isolated=internal[axis]&~(left&right);
        const unsigned both=isolated&(isolated>>stride)&right&(left>>stride)&(axis?0xffu:0x777u);
        out.broken|=both|(both<<stride);
    }
    return out;
}

// An independent moving patch may lose against a stationary sample when
// reprojected with the camera. Test a rigid translation inside that region.
// Both checkerboards must agree in Z and RGB on a unique displacement,
// in both directions. This is only a reason to request a NEW verification.
inline bool independent_motion(const SignalGrid& old,const SignalGrid& now,
                               const View& view,const Pose& pose,unsigned region) {
    constexpr int radius=2,side=2*radius+1,centre=side*side/2;
    const int left=int(region%4)*W/4,top=int(region/4)*H/3;
    const auto estimate=[&](const SignalGrid& a,const SignalGrid& b,const Pose& camera) {
        struct Cost { float depth=0; unsigned colour=0; };
        struct Samples { Cost patch[side*side]{},camera{}; unsigned n=0; };
        Samples group[2]{};
        for(int y=top+radius;y<top+H/3-radius;y++)
            for(int x=left+radius;x<left+W/4-radius;x++) {
                const int i=y*W+x;
                const float q=view.q(b[i]);
                const auto rgb=b[view.colour(i)].rgb;
                if(q<=.001f || rgb>>24)continue;
                const auto projected=camera.apply(view.ray(x,y)*(1/q));
                float u,v;
                if(!view.project(projected,u,v))continue;
                const int j=int(v+.5f)*W+int(u+.5f);
                auto& s=group[(x+y)&1];
                const auto add=[&](Cost& cost,int pos,float z) {
                    const auto c=a[view.colour(pos)].rgb;
                    if(c>>24 || view.q(a[pos])<=.001f)return false;
                    cost.depth+=std::min(.05f,std::abs(view.q(a[pos])*z-1));
                    cost.colour+=std::min(32,difference(c,rgb));
                    return true;
                };
                // Identical support for all hypotheses. A mask cannot
                // remove a competitor and bias the minimum.
                if(!add(s.camera,j,projected.z))return -1;
                for(int k=0;k<side*side;k++)
                    if(!add(s.patch[k],i+(k/side-radius)*W+k%side-radius,1/q))return -1;
                ++s.n;
            }
        int winner=-1;
        for(const auto& s:group) {
            if(s.n<40)return -1;
            int k=0;
            for(int j=1;j<side*side;j++)if(s.patch[j].depth<s.patch[k].depth)k=j;
            const auto& best=s.patch[k];
            if(k==centre || (winner>=0 && k!=winner) ||
               best.depth>=s.camera.depth || best.colour>=s.camera.colour)return -1;
            for(int j=0;j<side*side;j++)if(j!=k &&
                (best.depth>=s.patch[j].depth || best.colour>=s.patch[j].colour))return -1;
            winner=k;
        }
        return winner;
    };
    const int shift=estimate(old,now,pose);
    if(shift<0)return false;
    Pose inverse{pose.rotation*(-1.f),{}};
    inverse.translation=inverse.apply(pose.translation*(-1.f));
    return estimate(now,old,inverse)==side*side-1-shift;
}

// The extra copy requested after a local veto is an exception to the
// normal private rebuilding delay. Every region, including those away
// from the veto, must independently defend the new pose in both directions.
inline bool review_motion(const SignalGrid& old,const SignalGrid& now,
                          const View& view,const Pose& pose) {
    if(seams(old,now,view,pose).suspect)return false;
    Pose inverse{pose.rotation*(-1.f),{}};
    inverse.translation=inverse.apply(pose.translation*(-1.f));
    for(unsigned k=0;k<12;k++) {
        if(local_motion<true>(old,now,view,pose,k,{},nullptr,true)!=Alignment::Joint ||
           local_motion<true>(now,old,view,inverse,k,{},nullptr,true)!=Alignment::Joint)
            return false;
    }
    return true;
}

// Inverse depth is affine on planes. Compare local curvature to its
// neighbourhood as in Aurea's two-scale saliency field, using a box
// surround over 8 x 6 blocks. Brightness cannot nominate a region.
struct Density {
    static constexpr int cols=5,rows=5,bw=8,bh=6;
    static constexpr int count=cols*rows;
    static constexpr unsigned limit=8;
    static_assert(count<=32);
    static bool independent(int x,int y) {
        // Exclude the pose fit (3 x 3) and the coarse check (2 x 2).
        return (x%3 || y%3) && (x%2 || y%2);
    }
    static_assert(cols*bw==W/4 && rows*bh==H/3);
    static unsigned select(const SignalGrid& g,const View& view,int tile) {
        const int left=tile%4*W/4,top=tile/4*H/3;
        float energy[count]{},rank[count]{};
        for(int by=0;by<rows;++by)for(int bx=0;bx<cols;++bx) {
            float score=0;
            for(int y=0;y<bh;y++)for(int x=0;x<bw;x++) {
                const int i=(top+by*bh+y)*W+left+bx*bw+x;
                const float q=view.q(g[i]);
                if(q<=.001f || (g[view.colour(i)].rgb>>24))continue;
                for(int d:{1,W}) {
                    if((d==1 && (i%W==0 || i%W==W-1)) || (d==W && (i<W || i>=W*(H-1))))continue;
                    if((g[view.colour(i-d)].rgb|g[view.colour(i+d)].rgb)>>24)continue;
                    const float a=view.q(g[i-d]),b=view.q(g[i+d]);
                    if(a<=.001f || b<=.001f)continue;
                    const float bend=std::abs(a+b-2*q);
                    if(bend>.012f*q)score+=bend/(a+b+2*q);
                }
            }
            energy[by*cols+bx]=score;
        }
        for(int y=0;y<rows;y++)for(int x=0;x<cols;x++) {
            const int i=y*cols+x;
            float diff=0;
            for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
                int j=std::clamp(y+dy,0,rows-1)*cols+std::clamp(x+dx,0,cols-1);
                diff+=energy[i]-energy[j];
            }
            rank[i]=diff;
        }
        unsigned mask=0;
        for(unsigned n=0;n<limit;n++) {
            auto* p=std::max_element(rank,rank+count);
            if(*p<=0)break;
            mask|=1u<<(p-rank);
            *p=0;
        }
        return mask;
    }
};
inline const SignalPixel* previous_block(const AureaGrid& grid,unsigned key) {
    for(const auto& block:grid)if(block.key==key)return block.pixels.data();
    return nullptr;
}

struct RayEvidence {
    float z[6]{};
    unsigned colour[6]{},n=0;
    bool wins() const {
        if(n<8)return false;
        for(int t=1;t<6;t++)
            if(z[t]<=z[0] || colour[t]<=colour[0])return false;
        return true;
    }
    bool contradicts() const {
        if(n<8)return false;
        for(int t=1;t<6;t++)
            if(z[t]<z[0] || colour[t]<colour[0])return true;
        return false;
    }
    void add(const RayEvidence& cell) {
        n+=cell.n;
        for(int t=0;t<6;t++) {
            z[t]+=cell.z[t];
            colour[t]+=cell.colour[t];
        }
    }
};

// The pose is still fitted exclusively on the global grid. Reproject
// independent rays at half its pitch in pixels, never extrapolating
// outside the shared footprint. Both RGB and Z must win in each block.
inline bool fine_motion(const AureaGrid& old,const AureaGrid& now,const View& view,
                        const Pose& pose,CloudProof& r) {
    constexpr int width=AureaBlock::width,height=AureaBlock::height;
    if(std::popcount(r.aurea.confirmed)<2)return false;
    RayEvidence total;
    unsigned support=0;
    for(unsigned k=0;k<now.size();++k) {
        const auto& b=now[k];
        if(!(r.aurea.confirmed&(1u<<k)) || !b.key || b.key>AureaBlock::cols*AureaBlock::rows ||
           r.opening!=(1u<<b.region()))continue;
        const auto* prior=previous_block(old,b.key);
        if(!prior)return false;
        const int x0=int((b.key-1)%AureaBlock::cols)*width,y0=int((b.key-1)/AureaBlock::cols)*height;
        RayEvidence cell;
        for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
            if(x+x0>=W && (view.flip?2*H-1-y-y0:y+y0)>=8*H/5)continue;
            const int i=y*width+x;
            const auto& sample=b.pixels[i];
            const float q=view.q(sample);
            if(!(sample.z>=0 && sample.z<=1 && q>.001f) || sample.rgb>>24)continue;
            const Point ray{(float(x+x0)+.5f-W)/(2*view.fx),(float(y+y0)+.5f-H)/(2*view.fy),1};
            const Point p=pose.apply(ray*(1/q));
            float u,v;
            if(!view.project(p,u,v))continue;
            const int a=int(2*u+1)-x0,c=int(2*v+1)-y0;
            if(a<1 || c<1 || a>=width-1 || c>=height-1)continue;
            const int j=c*width+a;
            if(j==i)continue;
            const int indices[]={j,j-1,j+1,j-width,j+width,i};
            bool valid=true;
            for(int t:indices) {
                const auto& s=prior[t];
                if(s.rgb>>24 || !(s.z>=0 && s.z<=1 && view.q(s)>.001f))valid=false;
            }
            if(!valid)continue;
            ++cell.n;
            for(int t=0;t<6;t++) {
                const auto& s=prior[indices[t]];
                cell.z[t]+=std::min(.05f,std::abs(view.q(s)*p.z-1));
                cell.colour[t]+=std::min(32,difference(s.rgb,sample.rgb));
            }
        }
        r.aurea.rays+=cell.n;
        if(!cell.wins())return false;
        ++support;
        total.add(cell);
    }
    return support>=2 && total.n>=40 && total.wins();
}

// Additional ray positions for a single unresolved opening. The spatial
// selector has no vote. Z and RGB must each beat rest and four shifts
// on exactly the same support, both pooled and in separate blocks.
inline bool refine(const SignalGrid& old,const SignalGrid& now,const SignalFrame& info,CloudProof& r,
                   const AureaGrid* before=nullptr,const AureaGrid* current=nullptr) {
    if(!std::has_single_bit(r.opening) || r.opening>=1u<<12 || !info.height || !info.width || !(r.scale>0))
        return false;
    const View view{W*.5f,H*.5f*float(info.width)/float(info.height),r.scale,info.source.reversed,info.source.flip};
    const Pose pose=rescaled(r,view);
    const int k=std::countr_zero(r.opening);
    r.dense_tested=r.opening;
    r.rays=r.supported=0;
    r.aurea.rays=0;
    r.aurea.used=false;
    r.blocks=Density::select(now,view,k);
    RayEvidence total;
    bool contradicted=false;
    for(unsigned mask=r.blocks;mask;mask&=mask-1) {
        int b=std::countr_zero(mask);
        RayEvidence cell;
        const int left=k%4*W/4+b%Density::cols*Density::bw;
        const int top=k/4*H/3+b/Density::cols*Density::bh;
        for(int y=std::max(2,top);y<std::min(H-2,top+Density::bh);y++)
            for(int x=std::max(2,left);x<std::min(W-2,left+Density::bw);x++) {
                if(!Density::independent(x,y))continue;
                const int i=y*W+x;
                const float q=view.q(now[i]);
                const auto rgb=now[view.colour(i)].rgb;
                if(q<=.001f || rgb>>24)continue;
                const Point p=pose.apply(view.ray(x,y)*(1/q));
                float u,v;
                if(!view.project(p,u,v))continue;
                const int j=int(v+.5f)*W+int(u+.5f);
                if(j==i)continue;
                const int indices[]={j,j-1,j+1,j-W,j+W,i};
                unsigned masked=0;
                for(int pos:indices)masked|=old[view.colour(pos)].rgb;
                if(masked>>24)continue;
                ++cell.n;
                for(int t=0;t<6;t++) {
                    const int pos=indices[t];
                    cell.z[t]+=std::min(.05f,std::abs(view.q(old[pos])*p.z-1));
                    cell.colour[t]+=std::min(32,difference(old[view.colour(pos)].rgb,rgb));
                }
            }
        total.add(cell);
        if(cell.wins())r.supported|=1u<<b;
        else if(cell.contradicts())contradicted=true;
    }
    r.rays=total.n;
    if(!total.wins())return false;
    // Fine evidence may supply missing support, never reverse the pooled
    // coarse comparison, a temporal veto or a refusal in another region.
    const bool sparse=total.n<40 || std::popcount(r.supported)<2;
    if(sparse && (contradicted || !before || !current || !fine_motion(*before,*current,view,pose,r)))
        return false;
    if(seams(old,now,view,pose).suspect)return false;
    // Check the rest of the image independently. A strong opening
    // cannot compensate for a one-sided freeze in another region.
    for(int t=0;t<12;t++) {
        if(local_motion<true>(old,now,view,pose,t,{},nullptr,true)!=Alignment::Joint)return false;
    }
    r.aurea.used=sparse;
    return true;
}

// Test the composition of two successive camera fits against the actual
// sensor two originals back. No depth is interpolated, reused or displayed.
// Each fit used a different normalisation of inverse distance. Express
// both translations in the current units before applying the older fit.
inline bool temporal_motion(const SignalGrid& old,const SignalGrid& middle,const SignalGrid& now,
                            const SignalFrame& info,const CloudProof& previous,CloudProof& current) {
    const View view{W*.5f,H*.5f*float(info.width)/float(info.height),current.scale,
                    info.source.reversed,info.source.flip};
    const Pose first=rescaled(current,view),second=rescaled(previous,view);
    current.temporal_tested=current.opening;
    for(unsigned mask=current.opening;mask;mask&=mask-1) {
        const unsigned k=std::countr_zero(mask);
        // Both channels must change and beat zero motion over two steps.
        // Test the same interior rays over one and two time steps.
        if(local_motion<true>(middle,now,view,first,k,{},nullptr,true)!=Alignment::Joint ||
           local_motion<true>(old,now,view,first,k,{},&second,true)!=Alignment::Joint)return false;
    }
    current.temporal=current.opening;
    return true;
}

// Measure all regions before deciding which can survive a veto.
// A turn with established support can explain a split silhouette here.
// Otherwise an opening stays blocked until independently registered.
enum class Fit { Invalid, LocalVeto, Verified };
inline Fit fit(const SignalGrid& old,const SignalGrid& now,const SignalFrame& info,
                bool strict_alignment,unsigned established,CloudProof& result,
                const SignalGrid* past=nullptr,const CloudProof* prior=nullptr) {
    result.result=CloudResult::Sparse;
    if (!info.width || !info.height) return Fit::Invalid;
    const bool rev=info.source.reversed;
    float sum=0;
    unsigned count=0;
    for(int y=2;y<H-2;y+=4)for(int x=2;x<W-2;x+=4) {
        const float z=old[y*W+x].z;
        const float q=rev?z:1-z;
        if (q>1.e-7f) {sum+=q;++count;}
    }
    if(count<200 || !(sum>0))return Fit::Invalid;
    const View view{W*.5f,H*.5f*float(info.width)/float(info.height),float(count)/sum,rev,info.source.flip};
    Pose pose{};
    // Fit current points to the preceding view. Hold out the remaining
    // pixels for the independent reprojection test.
    for(int iteration=0;iteration<3;++iteration) {
        Equations eq;
        for(int y=3;y<H-2;y+=3)for(int x=3;x<W-2;x+=3) {
            const int i=y*W+x;
            const float q=view.q(now[i]);
            if (q<=.001f || now[view.colour(i)].rgb>>24)continue;
            const Point p=pose.apply(view.ray(x,y)*(1/q));
            float u,v;
            if(!view.project(p,u,v))continue;
            const int X=int(u+.5f),Y=int(v+.5f);
            Point n;
            if(old[view.colour(Y*W+X)].rgb>>24 || !view.plane(old,X,Y,n)) continue;
            const float r=n.dot(p)-1;
            if(std::abs(r)<.065f)eq.add(p,n,r);
        }
        if(eq.pairs<220)return Fit::Invalid;
        result.result=CloudResult::Singular;
        if(!eq.step(pose))return Fit::Invalid;
    }
    result.scale=view.scale;
    result.dx=pose.translation.x; result.dy=pose.translation.y; result.dz=pose.translation.z;
    result.pitch=pose.rotation.x; result.yaw=pose.rotation.y; result.roll=pose.rotation.z;
    result.result=CloudResult::Pose;
    if(pose.translation.dot(pose.translation)+pose.rotation.dot(pose.rotation)<1.e-6f)return Fit::Invalid;
    struct Tile {
        unsigned points=0,agree=0,hidden=0,confirmed=0,ambiguous=0;
        unsigned warped=0,still=0,matched=0,moved=0;
    };
    Tile tiles[12]{};
    unsigned tested=0;
    // A disappearing foreground may expose new geometry. Such points
    // receive no credit for the camera fit. Look for independent colour
    // changes there, and for regions where RGB is frozen or disagrees.
    for(int y=2;y<H-2;y+=2)for(int x=2;x<W-2;x+=2) {
        if(!(x%3) && !(y%3))continue;
        const int i=y*W+x;
        const auto rgb=now[view.colour(i)].rgb;
        const float q=view.q(now[i]);
        if(q<=.001f || rgb>>24)continue;
        const Point p=pose.apply(view.ray(x,y)*(1/q));
        float u,v;
        if(!view.project(p,u,v))continue;
        const int X=int(u+.5f),Y=int(v+.5f),j=Y*W+X;
        const auto was=old[view.colour(j)].rgb,base=old[view.colour(i)].rgb;
        if((was|base)>>24)continue;
        const unsigned zone=4*(y*3/H)+x*4/W;
        auto& t=tiles[zone];
        ++t.points;
        ++tested;
        const float disparity=view.q(old[j])*p.z-1;
        if(std::abs(disparity)>.13f) {
            // A ray between texels can straddle two surfaces. For the
            // independent map, the alternate sample must explain BOTH
            // channels, without UI, on an established region. This is
            // never an extra geometric vote or a colour witness.
            const int corner=int(v)*W+int(u);
            const auto touches=[&](int k) {
                if(std::abs(view.q(old[k])*p.z-1)>.012f)return false;
                const auto c=old[view.colour(k)].rgb;
                return strict_alignment || (!(c>>24) && difference(rgb,c)<=1);
            };
            const bool confirmed=difference(rgb,was)>1;
            if((strict_alignment || (!confirmed && (established&(1u<<zone)))) &&
               (touches(corner) || touches(corner+1) || touches(corner+W) || touches(corner+W+1))) {
                if(strict_alignment)continue;
                ++t.ambiguous;
            }
            ++result.revealed;
            ++t.hidden;
            if(confirmed)++t.confirmed;
            continue;
        }
        Point n;
        const float error=view.plane(old,X,Y,n)?n.dot(p)-1:disparity;
        if(std::abs(error)>.012f)continue;
        ++t.agree;
        ++result.inliers;
        if(i==j)continue;
        ++t.moved;
        const int a=difference(rgb,was),b=difference(rgb,base);
        if(std::max(a,b)<2)continue;
        t.warped+=unsigned(std::min(a,32));
        t.still+=unsigned(std::min(b,32));
        ++t.matched;
    }
    result.result=CloudResult::Overlap;
    if(result.inliers<700 || 4*result.inliers<3*tested)return Fit::Invalid;
    unsigned warped=0,still=0;
    for(unsigned k=0;k<12;++k) {
        const auto& t=tiles[k];
        if(t.points<40)continue;
        const unsigned bit=1u<<k;
        if(2*t.agree<t.points)result.geometry|=bit;
        const auto unconfirmed=[&](unsigned hidden) {
            return hidden>=12 && 3*t.confirmed<hidden;
        };
        if(unconfirmed(t.hidden)) {
            result.opening|=bit;
            if(!unconfirmed(t.hidden-t.ambiguous))result.bracketed|=bit;
        }
        if(t.agree>=80)result.regions|=bit;
        if(t.moved>=30 && t.matched>=8) {
            if(2*t.warped>3*t.still)result.colour|=bit;
            if(t.warped<t.still)++result.witnesses;
            warped+=t.warped;
            still+=t.still;
        }
    }
    const auto veto=result.veto();
    if(veto)result.result=CloudResult::Conflict;
    if(!distributed(result.regions))return Fit::Invalid;
    if(!veto)result.result=CloudResult::Colour;
    if(result.witnesses<3 || 10*warped>=9*still)return Fit::Invalid;
    const auto motion=common_motion(old,now,view,pose);
    if(motion==Match::Conflict) {
        result.result=CloudResult::Conflict;
        return Fit::Invalid;
    }
    unsigned ambiguous=0;
    Registration evidence{};
    if(!strict_alignment) {
        if(!veto)result.result=CloudResult::Alignment;
        evidence=registration(now,rev,view.flip);
        const unsigned displaced=evidence.displaced[0]|evidence.displaced[1];
        ambiguous=displaced|evidence.weak;
        if(displaced) {
            // A stable texture can favour a neighbouring sample. A change
            // from a dominant centre to a dominant shift on the SAME axis
            // is a local contradiction, even if a quadrant still agrees.
            const auto origin=registration(old,rev,view.flip);
            for(int axis=0;axis<2;++axis)
                result.offset|=origin.centred[axis]&evidence.displaced[axis];
            if(result.offset)result.result=CloudResult::Conflict;
        }
        if(!evidence.local) {
            if(!evidence.axial || motion!=Match::Joint)return Fit::Invalid;
            result.angular=true;
        }
    }
    // Before isolating a single offset, finish looking for additional
    // disagreements, including those invisible to the first axis test.
    if(result.offset && !(info.spatial && info.regional))return Fit::LocalVeto;
    // A shifted patch can erase the local colour peak altogether.
    // Challenge the pose on tiles with at least four unexplained rays,
    // even if the remaining colour evidence never raised a veto.
    // Permit a temporal challenge only when translation at the typical
    // scene depth is subpixel. The original parallax checks still apply.
    const bool turning=pose.translation.dot(pose.translation)*view.fx*view.fx<.25f;
    // Complement the calibration on moving frames only. Seams do
    // not participate in pose estimation or support a new track.
    const auto seams_now=past && turning && !result.colour && !result.geometry ?
        seams(old,now,view,pose) : Seams{};
    if(!strict_alignment)for(unsigned k=0;k<12;++k) {
        const auto& t=tiles[k];
        const unsigned bit=1u<<k;
        // At the outer border there is no second region. Only consider
        // new non-flat repetitions across the dominant rotation, on
        // patches too sparse to trigger the temporal challenge below.
        if((seams_now.broken&bit) || (t.hidden<3 && (seams_now.border&bit))) {
            result.offset|=bit;
            result.result=CloudResult::Conflict;
            continue;
        }
        if(past && prior && turning && (t.hidden>=3 || (prior->opening&bit))) {
            // A sparse disagreement only requests a dense test. Never
            // subsample a recent opening or a full set of revealed rays.
            Disagreement off,confirm,coarse;
            const auto openings=prior->opening|result.opening;
            const bool dense=t.hidden>=12 || (openings&bit);
            if(!dense)local_motion<true>(old,now,view,pose,k,evidence,nullptr,true,&coarse,2);
            if(dense || coarse.directions)
                local_motion<true>(old,now,view,pose,k,evidence,nullptr,true,&off);
            if(off.directions) {
                const auto second=rescaled(*prior,view);
                local_motion<true>(*past,now,view,pose,k,evidence,&second,true,&confirm);
                const auto& shifts=evidence.shift;
                const auto doubtful=shifts[0]|shifts[1]|shifts[2]|shifts[3]|openings;
                // Both baselines share the current ray. If every quadrant
                // favours the fitted pose and the image has no local sign of
                // a shift, check the opposite reprojection as well. A true
                // relative shift reverses sign when the images exchange roles.
                // This does not bypass any direct current-pair veto below.
                if(motion==Match::Joint && !(doubtful&bit) &&
                   off.corroborates(confirm,false)) {
                    Pose inverse{pose.rotation*(-1.f),{}};
                    inverse.translation=inverse.apply(pose.translation*(-1.f));
                    Disagreement reverse;
                    local_motion<true>(now,old,view,inverse,k,evidence,nullptr,true,&reverse);
                    off.directions&=((reverse.directions&5u)<<1)|((reverse.directions&10u)>>1);
                }
                if(off.corroborates(confirm,(evidence.silent&doubtful&bit)!=0)) {
                    result.offset|=bit;
                    result.result=CloudResult::Conflict;
                    continue;
                }
            }
        }

        // In translation, near and far surfaces can move by different
        // amounts. If every Z edge has a visible colour edge, do not
        // challenge that parallax with a rigid one-cell translation.
        const bool opening=(result.opening&bit) && !(ambiguous&bit);
        if(t.hidden<4 || (motion==Match::Parallax && !(evidence.silent&bit) && !opening)) {
            // A one-cell slip of a smooth patch may leave the coarse
            // occlusion count unchanged. Challenge only affected regions.
            // Immediately after private renewal challenge even a stable
            // repeat, but require a matching direction of displacement.
            Disagreement slip;
            if(prior && ((prior->renewed?seams_now.repeated:seams_now.split)&bit) &&
               local_motion<true>(old,now,view,pose,k,{},nullptr,true,&slip)==Alignment::Shifted) {
                unsigned consistent=seams_now.suspect;
                for(int d=0;d<4;++d)if(slip.closer&(1u<<d))consistent|=seams_now.axis[d];
                if(!(consistent&bit))continue;
                result.offset|=bit;
                result.result=CloudResult::Conflict;
            }
            continue;
        }
        const auto& shifts=evidence.shift;
        const bool direction=((shifts[0]|shifts[1]|shifts[2]|shifts[3])&bit)!=0;
        const auto alignment=opening || direction ?
            local_motion<true>(old,now,view,pose,k,evidence) : local_motion<false>(old,now,view,pose,k,evidence);
        if(alignment==Alignment::Shifted) {
            // Finish scanning. Revoke this pair, keeping only the history
            // of regions independently verified away from all bad tiles.
            result.offset|=bit;
            result.result=CloudResult::Conflict;
        }
        if(opening && alignment==Alignment::Joint)result.joint|=bit;
    }
    if(result.offset)return Fit::LocalVeto;
    result.joint_view=motion==Match::Joint;
    if(!veto)return Fit::Verified;
    // Depth and colour must independently prefer the predicted transform
    // to all competitors in every quadrant. No translational reveal,
    // regional depth disagreement or colour conflict can use this path.
    if(!strict_alignment && motion==Match::Joint && !result.geometry && !result.colour &&
       result.opening==result.bracketed && !(veto&(ambiguous|~result.regions))) {
        result.angular=true;
        return Fit::Verified;
    }
    return Fit::LocalVeto;
}
} // namespace sj3d::cloud
