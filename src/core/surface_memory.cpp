#include "core/surface_memory.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace sj3d {
namespace {
using namespace cloud;
using Hints=SurfaceHints;
static_assert(W==Hints::cols*5 && H==Hints::rows*5);
bool neighbour(const SignalFrame& a,const SignalFrame& b) {
    return a.picture && a.picture+1==b.picture && a.generation==b.generation &&
        a.stamp<b.stamp && b.tick>=a.tick && b.tick-a.tick<=100 &&
        a.source.writer==b.source.writer && a.source.token==b.source.token &&
        a.source.resource==b.source.resource && a.source.epoch==b.source.epoch &&
        a.source.reversed==b.source.reversed && a.width==b.width && a.height==b.height &&
        a.dw==b.dw && a.dh==b.dh && a.format==b.format && a.space==b.space;
}
float raw(const SignalPixel& p,bool rev) { return rev?p.z:1.f-p.z; }

// A gap in inverse depth is evidence of two scales, never evidence of
// identity. Estimate it on the fixed 32x18 lattice, not a full-image sort.
float separation(const SignalGrid& g,bool rev,unsigned& near_count) {
    std::array<float,Hints::count> q;
    unsigned n=0;
    for(int y=2;y<H;y+=5)for(int x=2;x<W;x+=5) {
        const float z=raw(g[y*W+x],rev);
        if(z>1.e-7f)q[n++]=z;
    }
    std::sort(q.begin(),q.begin()+n);
    float best=2.5f,cut=2;
    for(unsigned i=6;i+6<=n;++i) {
        if(q[i]<=best*q[i-1])continue;
        best=q[i]/q[i-1];
        cut=std::sqrt(q[i]*q[i-1]);
        near_count=n-i;
    }
    return cut;
}
bool camera(const SignalGrid& a,const SignalGrid& b,View& v,float before,float now,Pose& pose) {
    unsigned count=0;
    float sum=0;
    for(int y=2;y<H-2;y+=4)for(int x=2;x<W-2;x+=4) {
        const float z=raw(a[y*W+x],v.reversed);
        // Condition the translation block in the same units as its
        // inliers. A large close occluder must not rescale the room.
        if(z>1.e-7f && z<=before && !(a[y*W+x].rgb>>24)){sum+=z;++count;}
    }
    if(count<200)return false;
    v.scale=float(count)/sum;
    for(int pass=0;pass<3;++pass) {
        Equations eq;
        unsigned sectors=0;
        for(int y=3;y<H-2;y+=3)for(int x=3;x<W-2;x+=3) {
            const auto& s=b[y*W+x];
            const float q=v.q(s);
            if(q<=.001f || raw(s,v.reversed)>now || s.rgb>>24)continue;
            const auto p=pose.apply(v.ray(x,y)*(1/q));
            float u,w;
            if(!v.project(p,u,w))continue;
            const int X=int(u+.5f),Y=int(w+.5f);
            const auto& t=a[Y*W+X];
            Point n;
            if(t.rgb>>24 || raw(t,v.reversed)>before || !v.plane(a,X,Y,n))continue;
            const float r=n.dot(p)-1;
            if(std::abs(r)>=.065f)continue;
            eq.add(p,n,r);
            sectors|=1u<<((y/30)*4+x/40);
        }
        if(eq.pairs<220 || std::popcount(sectors)<6 || !eq.step(pose))return false;
    }
    // Return to the unscaled inverse-depth units before composing poses.
    pose.translation=pose.translation*v.scale;
    return true;
}
Point unit(Point v) { return v*(1.f/std::sqrt(std::max(1.e-20f,v.dot(v)))); }
Point rotate_back(Point v,Point w) {
    const auto d=v.cross(w);
    return v+d+d.cross(w)*.5f;
}
} // namespace

// Compare the velocity of edges with the previous colour interval as a
// competing explanation. Ties and featureless tiles cannot add support.
unsigned SurfaceMemory::synchrony(const SignalGrid& g,bool rev) {
    struct Score { float dot=0,lag=0,now=0,past=0; } score[12];
    int runs[W]{};
    unsigned frozen=0;
    static const auto contrast=[]{
        std::array<float,256> c{};
        for(int i=1;i<256;++i)c[i]=std::log1p(float(i));
        return c;
    }();
    for(int y=0;y<H;++y)for(int x=0;x<W;++x) {
        const int i=y*W+x;
        const float q=raw(g[i],rev);
        auto& s=score[4*(y/30)+x/40];
        if(samples_>=2) {
            const float previous=raw(previous_[i],rev);
            const bool same=q>0 && std::abs(previous-q)<=4.77e-7f*std::max(previous,q);
            runs[x]=same ? (y%30==0?1:runs[x]+1) : 0;
            if(x%40>=3 && runs[x]>=4 && runs[x-1]>=4 && runs[x-2]>=4 && runs[x-3]>=4)
                frozen|=1u<<((y/30)*4+x/40);
        }
        for(int k=0;k<2;++k) {
            auto& e=edges_[i*2+k];
            if(k ? y%30==29 : x%40==39)continue;
            const auto& p=g[i+(k?W:1)];
            if(((p.rgb|g[i].rgb)>>24) || q<=1.e-7f || raw(p,rev)<=1.e-7f) {
                e={-1,0,0};
                continue;
            }
            const float z=std::log1p(std::abs(p.z-g[i].z)/q);
            const float c=contrast[difference(p.rgb,g[i].rgb)];
            const float dz=z-e.z,dc=c-e.rgb;
            if(samples_>=2 && e.z>=0) {
                s.dot+=dz*dc; s.now+=dc*dc;
                s.lag+=dz*e.change; s.past+=e.change*e.change;
            }
            e={z,c,samples_ && e.z>=0?dc:0.f};
        }
    }
    unsigned mask=0;
    for(int k=0;k<12;++k) {
        const auto& s=score[k];
        if(s.dot>0 && s.now>0 && (s.lag<=0 || s.dot*std::sqrt(s.past)>s.lag*std::sqrt(s.now)))
            mask|=1u<<k;
    }
    return mask&~frozen;
}

// Compare the physical lifetime, not a COM address. A gap is allowed
// exclusively for privately seeding a DIFFERENT survey token. Ordinary
// tracking still requires strictly adjacent originals.
unsigned SurfaceMemory::candidates(const SignalFrame& f) const {
    if(!anchor_tick_ || !last_.spatial || !f.spatial || !f.regional ||
       !last_.source.writer || !f.source.token || f.source.token<=last_.source.token ||
       f.source.flip || !f.stamp || f.stamp<=last_.stamp ||
       f.picture<=last_.picture || f.picture-last_.picture>12 ||
       f.tick<last_.tick || f.tick-last_.tick>100 || f.tick-anchor_tick_>220 ||
       (f.follow!=FollowMode::Watch && f.follow!=FollowMode::Search &&
        !(f.follow==FollowMode::Off && f.sampled)))return 0;
    auto physical=last_;
    physical.source.token=f.source.token;
    physical.picture=f.picture-1;
    auto current=f;
    // A first probe may not know the writer yet. It can only wait for
    // the next receipt, never contribute points, matches, or a request.
    if(!current.source.writer)current.source.writer=last_.source.writer;
    if(!neighbour(physical,current))return 0;
    unsigned mask=0;
    for(unsigned j=0;j<visible_.size();++j) {
        const auto& l=visible_[j];
        if(l.anchored && l.confirmations>=2 && l.seen==last_.tick)
            mask|=1u<<(j%32/8+4*(j/32/6));
    }
    return mask;
}

void SurfaceMemory::promote(unsigned mask,SurfaceHints& out) {
    for(unsigned j=0;j<visible_.size();++j) {
        auto& l=visible_[j];
        const unsigned bit=1u<<(j%32/8+4*(j/32/6));
        if(!l.transferred || !(mask&bit) || !proposed_[j].support)continue;
        // No re-anchoring here. Only a normal admission can end probation.
        out.patches[j]=proposed_[j];
        ++out.tag.usable;
    }
}

void SurfaceMemory::update(const SignalFrame& f,const SignalGrid& g,const MotionProof& proof,SurfaceHints& out) {
    out={};
    const auto& src=f.source;
    const bool linked=support_!=0;
    support_=0;
    crossing_=false;
    if(!f.regional || !f.stamp || !src.token || !src.epoch || !src.resource ||
       !f.picture || !f.generation || !f.dw || !f.dh || !f.width || !f.height || src.flip) {
        reset();return;
    }
    for(const auto& p:g)if(!(p.z>=0 && p.z<=1)) {reset();return;}
    const auto spread=[](unsigned m){
        return std::popcount(m)>=6 && (m&0xf) && (m&0xf00) && (m&0x111) && (m&0x888);
    };
    bool transfer=spread(candidates(f)) && proof.result!=FollowResult::Conflict &&
                  !proof.cloud.veto() && !proof.cloud.excluded;
    if(!src.writer) {
        if(transfer && !pending_.picture && f.sampled && f.follow==FollowMode::Off)pending_=f;
        else reset();
        return;
    }
    if(pending_.picture) {
        auto p=pending_;p.source.writer=src.writer;
        transfer=transfer && neighbour(p,f);
        pending_={};
    }
    if(transfer) {
        hidden_={};
        for(auto& l:visible_) {
            if(!l.anchored || l.confirmations<2 || l.seen!=last_.tick) { l={}; continue; }
            l.transferred=true;
            l.anchored=false;
            l.confirmations=0;
            l.age=0;
        }
        // Supply a lag competitor, never a confirmation across the cut.
        samples_=1;
    } else if(!neighbour(last_,f))reset();
    out.lab.config=config_;
    const bool experiment=config_.enabled();
    if(experiment)observations_={};
    auto& t=out.tag;
    t.picture=f.picture;t.stamp=f.stamp;t.token=src.token;t.generation=f.generation;
    t.width=f.width;t.height=f.height;t.dw=f.dw;t.dh=f.dh;t.reversed=src.reversed;
    const auto split=separation(g,src.reversed,t.near_count);
    View view{W*.5f,H*.5f*float(f.width)/float(f.height),1,src.reversed,false};
    Pose pose{};
    const bool paired=samples_ && camera(previous_,g,view,split_,split,pose);
    if(!paired)samples_=0;
    t.sync=synchrony(g,src.reversed);
    const unsigned blocked=proof.cloud.veto()|proof.cloud.excluded;
    const bool conflict=proof.result==FollowResult::Conflict ||
                        (proof.cloud.result==CloudResult::Conflict && !blocked);
    if(conflict)t.sync=0;
    const bool anchor=(f.follow==FollowMode::Admitted || proof.maintained) && !conflict;
    // The visibility test uses the CURRENT surface only. A nearer occluder
    // may hide a landmark briefly. A farther observation invalidates it.
    if(anchor)anchor_tick_=f.tick;
    const bool carry=(linked || transfer) && f.spatial && !anchor && !blocked && !conflict &&
                     anchor_tick_ && f.tick>=anchor_tick_ && f.tick-anchor_tick_<=220;
    unsigned votes[12]{};
    if(carry)proposed_={};
    Map next{},occluded{};
    if(paired) {
        const float dt=float(f.tick-last_.tick);
        const auto project=[&](Landmark l,bool returning) {
            if(!l.id || f.tick-l.seen>220)return;
            if(l.transferred && !carry) {
                if(!anchor)return;
                l.transferred=false;
            }
            l.position=rotate_back(l.position+pose.translation*(-1),pose.rotation);
            l.normal=unit(rotate_back(l.normal,pose.rotation));
            float u,v;
            if(!view.project(l.position,u,v))return;
            const int x=int(u+.5f),y=int(v+.5f),cell=(y/5)*Hints::cols+x/5;
            const auto& p=g[y*W+x];
            const float q=raw(p,src.reversed);
            if(p.rgb>>24 || q<=1.e-7f)return;
            const float residual=q*l.position.z-1;
            if(residual>.06f) {
                if(l.anchored && l.confirmations>=2 && l.age>occluded[cell].age)
                    occluded[cell]=l;
                return;
            }
            Point n;
            if(std::abs(residual)>.06f || q>split || !view.plane(g,x,y,n) ||
               std::abs(n.dot(l.position)/view.scale-1)>.012f ||
               unit(n).dot(l.normal)<.9925f)return;
            const unsigned bit=1u<<((y/30)*4+x/40);
            const bool reliable=(t.sync&bit) && !(blocked&bit);
            if(l.transferred && !transfer && !reliable)return;
            if(returning) {
                // A reappearance needs a second observation before use.
                l.age*=std::exp(-float(f.tick-l.seen)/220.f);
                l.confirmations=0;
            }
            if(reliable) {
                l.age=1.f-(1.f-l.age)*std::exp(-dt/74.f);
                l.confirmations=std::min(l.confirmations+1,3u);
            } else {
                l.age*=std::exp(-dt/110.f);
                l.confirmations=0;
            }
            l.seen=f.tick;
            l.anchored|=anchor && !(blocked&bit);
            // Keep the subpixel point on the observed tangent plane. Do
            // not snap to the cell centre and lose fractional motion.
            l.position=l.position*(view.scale/n.dot(l.position));
            l.normal=unit(n);
            auto& dest=next[cell];
            if(!dest.id || l.age>dest.age) {
                dest=l;
                if(returning)++t.restored;
            }
        };
        for(auto& l:visible_)project(l,false);
        for(auto& l:hidden_)project(l,true);
    }
    for(int y=2;y<H;y+=5)for(int x=2;x<W;x+=5) {
        const int cell=(y/5)*Hints::cols+x/5;
        const unsigned bit=1u<<((y/30)*4+x/40);
        auto& l=next[cell];
        if(occluded[cell].id)++t.hidden;
        const auto& s=g[y*W+x];
        Point n;
        const float q=raw(s,src.reversed);
        if(s.rgb>>24 || q>split || !view.plane(g,x,y,n))continue;
        const auto normal=unit(n);
        if(std::abs(normal.y)<.30f)++t.walls;
        if(normal.y>.85f)++t.lower;
        if(normal.y<-.85f)++t.upper;
        if(!l.id) {
            l={view.ray(x,y)*(1/q),normal,++serial_,f.tick,0,0,anchor && !(blocked&bit)};
            continue;
        }
        ++t.tracked;
        if(normal.dot(l.normal)<.9925f ||
           std::abs(n.dot(l.position)/view.scale-1)>.012f)continue;
        // A private observation still needs a fresh reprojection, normal,
        // two consecutive confirmations and this sector's synchrony.
        if(experiment && !l.transferred && (t.sync&bit) && !(blocked&bit) &&
           l.confirmations>=2 && l.age>0 && !conflict) {
            const float own=1-std::pow(1-l.age,74.f/config_.value[BubbleConfig::Inertia]);
            observations_[cell]={q,n.x/(view.scale*view.fx),n.y/(view.scale*view.fy),own};
        }
        if(!l.anchored && !l.transferred)continue;
        if(l.transferred && transfer) {
            ++votes[std::countr_zero(bit)];
            continue;
        }
        if(!(t.sync&bit) || blocked&bit)continue;
        if(l.transferred && l.confirmations)++votes[std::countr_zero(bit)];
        if(l.confirmations<2 || l.age<=0)continue;
        const Hints::Patch patch{q,n.x/(view.scale*view.fx),n.y/(view.scale*view.fy),l.age};
        if(l.transferred) { proposed_[cell]=patch;continue; }
        out.patches[cell]=patch;
        ++t.usable;
    }
    if(experiment) {
        collective::measure(observations_,out.lab);
        if(!spread(out.lab.proposals))out.lab.proposals=0;
    }
    for(unsigned k=0;k<12;++k)if(votes[k]>=3)support_|=1u<<k;
    crossing_=transfer;
    if((carry || transfer) && !spread(support_)) {
        support_=0;
        for(auto& l:next)if(l.transferred)l={};
    }
    visible_=next;hidden_=occluded;
    previous_=g;split_=split;last_=f;
    samples_=std::min(2u,samples_+1);
}
} // namespace sj3d
