// The only colour sent to either eye is from the current picture. Reference
// RGB is a bounded comparison guide, never a source of displayed pixels.
#include "guide.hlsl"
cbuffer Inertia : register(b0) {
    int2 size, grid;
    float age, hold, credit;
    uint hudMode, hdr, fresh, mode, picture;
};

Texture2D<float4> Now : register(t0);
Texture2D<float4> Scene : register(t1);
Texture2D<uint> State : register(t2);
RWTexture2D<float4> Saved : register(u0);
RWTexture2D<float> Disparity : register(u1);

float3 guide(float3 rgb) { return hdr ? scrgb_guide(rgb) : saturate(rgb); }
float error3(float3 a, float3 b) {
    float3 d=abs(a-b);
    return dot(d,float3(.3,.5,.2));
}
// The sentinel is far above the maximum displacement at D3D11 sizes.
static const float kHud = 4096.;
[numthreads(8,8,1)]
void CS_Save(uint3 tid : SV_DispatchThreadID) {
    int2 p=int2(tid.xy);
    if (any(p>=size)) return;
    float3 original=guide(Now[p].rgb);
    float4 clean=Scene[p];
    bool screen=(hudMode==1 && clean.a>=.5) ||
                (hudMode==2 && error3(original,guide(clean.rgb))>.018);
    float d=Disparity[p];
    Saved[p]=float4(original,screen ? kHud : d);
    // Keep the real reference even while acquiring. The presentation gate
    // never modifies the depth, convergence or user's strength setting.
    Disparity[p]=State[int2(0,0)] ? d : 0.;
}

Texture2D<float4> Reference : register(t1);
RWTexture2D<float4> MotionOut : register(u0);
RWTexture2D<uint> VotesOut : register(u1);

// Search back to the last measured original. Tracking a tracked picture
// would accumulate drift and keep a stale scene alive indefinitely.
static const int2 taps[12]={
    int2(-6,-6),int2(-1,-7),int2(5,-6),int2(-7,-2),
    int2(1,-2),int2(6,-1),int2(-5,2),int2(-1,1),
    int2(5,3),int2(-6,6),int2(1,6),int2(6,7)
};
float cost(int2 centre, int2 shift, float3 patch[12]) {
    int2 loc=centre+shift;
    if (any(loc<7) || any(loc+7>=size)) return 1.;
    float sum=0;
    [unroll] for (int i=0;i<12;i++)
        sum+=error3(Reference[loc+taps[i]].rgb,patch[i]);
    return sum/12.;
}

// A pan can move by any number of pixels between originals. Share an
// integer search over a 128x128 neighbourhood, then check it separately
// on each tile. A foreground object is free to move another way.
RWTexture2D<uint> CameraOut : register(u0);
Texture2D<uint> Camera : register(t2);
groupshared uint minimum;
[numthreads(8,8,1)]
void CS_Camera(uint3 group : SV_GroupID, uint3 lane : SV_GroupThreadID, uint index : SV_GroupIndex) {
    if (index==0u) minimum=0xffffffffu;
    GroupMemoryBarrierWithGroupSync();
    int2 centre=clamp(int2(group.xy)*128+64,7,max(7,size-8));
    float3 patch[12];
    [unroll] for (int i=0;i<12;i++)
        patch[i]=guide(Now[min(centre+taps[i],size-1)].rgb);
    uint best=0xffffffffu;
    [loop] for (int y=0;y<64;y+=8)
    [loop] for (int x=0;x<64;x+=8) {
        int2 off=int2(lane.xy)+int2(x,y);
        int2 delta=off-32;
        float score=cost(centre,delta,patch);
        uint penalty=min(63u,uint(abs(delta.x)+abs(delta.y)));
        uint key=(uint(round(16383.*saturate(score)))<<18) + (penalty<<12) + uint(off.y*64+off.x);
        best=min(best,key);
    }
    InterlockedMin(minimum,best);
    GroupMemoryBarrierWithGroupSync();
    if (index==0u) CameraOut[group.xy]=minimum&4095u;
}

[numthreads(8,8,1)]
void CS_Match(uint3 tid : SV_DispatchThreadID) {
    int2 tile=int2(tid.xy);
    if (any(tile>=grid)) return;
    int2 centre=clamp(tile*16+8,7,max(7,size-8));
    float3 patch[12];
    float3 lo=1.,hi=0.;
    [unroll] for (int i=0;i<12;i++) {
        patch[i]=guide(Now[min(centre+taps[i],size-1)].rgb);
        lo=min(lo,patch[i]); hi=max(hi,patch[i]);
    }
    int2 best=0;
    float err=cost(centre,best,patch);
    uint hint=Camera[tid.xy>>3];
    int2 pan=int2(hint&63u,hint>>6)-32;
    float panError=cost(centre,pan,patch);
    if (panError+.0006<err) { best=pan; err=panError; }
    if (err>.006) {
        // Coarse grid followed by integer refinement, at most 47 pixels.
        [loop] for (int step=16;step>=1;step=step>>1) {
            int2 at=step==16 ? int2(0,0) : best;
            int radius=step==16 ? 2 : 1;
            [loop] for (int y=-radius;y<=radius;y++)
            [loop] for (int x=-radius;x<=radius;x++) {
                if (x==0 && y==0) continue;
                int2 trial=at+int2(x,y)*step;
                float score=cost(centre,trial,patch);
                if (score+.0006 < err) { best=trial; err=score; }
            }
            if (err<.002) break;
        }
    }
    // Independent validation samples prevent a chance match among the
    // search candidates from authorising an unrelated scene.
    float verify=0.;
    [unroll] for (int j=0;j<6;j++) {
        int2 p=min(centre-taps[j],size-1);
        verify+=error3(guide(Now[p].rgb),Reference[clamp(p+best,0,size-1)].rgb);
    }
    err=max(err,verify/6.);
    float confidence=1.-smoothstep(.032,.096,err);
    MotionOut[tile]=float4(best,confidence,err);
    InterlockedAdd(VotesOut[int2(0,0)],uint(round(1024.*confidence)));
    // A blank loading screen, fade to black or featureless menu has too
    // few spatial anchors, even when the average colour happens to agree.
    if (err<.055 && error3(hi,lo)>.045) InterlockedAdd(VotesOut[int2(1,0)],1u);
}

Texture2D<uint> Votes : register(t0);
RWTexture2D<uint> Next : register(u0);
[numthreads(1,1,1)]
void CS_Decide(uint3 tid : SV_DispatchThreadID) {
    // The only owner of the latch. This runs before projection on both
    // real and relayed pictures. No readback is needed to switch eyes.
    bool wasLocked=Next[int2(0,0)]!=0u;
    bool locked=wasLocked;
    uint evidence=Next[int2(8,0)]; // tenths of ms of measured originals
    uint confirmations=Next[int2(9,0)];
    if (mode==1u) { // measured original
        if (fresh) locked=false;
        if (!locked) {
            if (fresh || credit<=0.) { evidence=0; confirmations=0; }
            evidence+=uint(round(10.*credit));
            confirmations++;
            // Require at least four distinct measurements. Re-acquiring
            // after a loss requires more evidence than the first start.
            uint target=Next[int2(10,0)]==0u ? 600u : 1000u;
            locked=confirmations>=4u && evidence>=target;
        }
        int counter=locked ? 2 : 14;
        Next[int2(counter,0)]=Next[int2(counter,0)]+1u;
    } else if (mode==2u) { // current colour, no new measurement
        float count=float(grid.x*grid.y);
        float agreement=Votes[int2(0,0)]/(1024.*count);
        bool anchors=float(Votes[int2(1,0)])>=.05*count;
        // A missing frame can sustain an existing lock, never acquire one.
        // Old maps need broad support. Reject a scene cut immediately.
        bool valid=anchors && agreement>=(age>100. ? .78 : .68);
        if (!valid) {
            if (locked) Next[int2(12,0)]=Next[int2(12,0)]+1u;
            locked=false;
        }
        if (!locked && (!anchors || agreement<.82 || age>70.)) {
            evidence=0;
            confirmations=0;
        }
        int counter=locked ? 1 : 3;
        Next[int2(counter,0)]=Next[int2(counter,0)]+1u;
        Next[int2(4,0)]=max(1u,uint(round(age*10.)));
        Next[int2(5,0)]=uint(round(hold*10.));
        Next[int2(6,0)]=locked ? 10000u : 0u;
        Next[int2(7,0)]=picture;
    } else { // first colour beyond the frozen age limit
        if (locked) Next[int2(13,0)]=Next[int2(13,0)]+1u;
        locked=false;
        evidence=0;
        confirmations=0;
    }
    if (wasLocked!=locked) {
        int counter=locked ? 10 : 11;
        Next[int2(counter,0)]=Next[int2(counter,0)]+1u;
        Next[int2(15,0)]=picture;
    }
    Next[int2(0,0)]=locked ? 1u : 0u;
    Next[int2(8,0)]=locked ? 0u : evidence;
    Next[int2(9,0)]=locked ? 0u : confirmations;
    Next[int2(16,0)]=picture;
}

Texture2D<float4> Motion : register(t3);
RWTexture2D<float> Tracked : register(u0);
RWTexture2D<unorm float> Pin : register(u1);
// Compare overlapping motion hypotheses on the current contour. The
// confidence and the residual choose a correspondence, never a depth
// multiplier. Do not mix the disparities on opposite sides of a step.
float patchError(int2 p,int2 q,float centre) {
    float sum=0.,worst=0.;
    [unroll] for (int i=0;i<4;i++) {
        int2 d=i==0 ? int2(1,0) : i==1 ? int2(-1,0) : i==2 ? int2(0,1) : int2(0,-1);
        float e=min(.18,error3(guide(Now[clamp(p+d,0,size-1)].rgb),
                               Reference[clamp(q+d,0,size-1)].rgb));
        worst=max(worst,e);
        sum+=e;
    }
    // At a silhouette one of the four neighbours belongs to another
    // surface. Require support on the other three sides.
    return .5*centre+(sum-worst)/6.;
}
static const int2 neighbours[9]={
    int2(0,0),int2(1,0),int2(0,1),int2(1,1),int2(-1,0),int2(0,-1),
    int2(-1,1),int2(1,-1),int2(-1,-1)
};
[numthreads(8,8,1)]
void CS_Move(uint3 tid : SV_DispatchThreadID) {
    int2 p=int2(tid.xy);
    if (any(p>=size)) return;
    if (!State[int2(0,0)] || Reference[p].w==kHud) {
        Tracked[p]=kHud; return;
    }
    int2 tile=p>>4;
    int2 towards=int2((p.x&15)<8 ? -1 : 1,(p.y&15)<8 ? -1 : 1);
    float3 now=guide(Now[p].rgb);
    float4 primary=Motion[tile];
    float best=.085, displacement=0.;
    bool found=false;
    // Try the closest tiles first, then the opposite side of a mixed
    // tile. A moving contour may cross either half of the 16-pixel cell.
    [loop] for (int i=0;i<9;i++) {
        int2 at=tile+neighbours[i]*towards;
        if (any(at<0) || any(at>=grid)) continue;
        float4 v=Motion[at];
        if (v.z<.55 || (i && primary.z>=.55 && all(v.xy==primary.xy))) continue;
        int2 q=p+int2(v.xy);
        if (any(q<0) || any(q>=size)) continue;
        float4 ref=Reference[q];
        if (ref.w==kHud) continue;
        float centre=error3(now,ref.rgb);
        if (centre>.17) continue;
        float score=patchError(p,q,centre);
        if (score<best) {
            found=true;
            best=score;
            displacement=ref.w;
            if (best<.002) break;
        }
    }
    // Keep an unmatched pixel distinct from protected text and from
    // a successful match on the convergence plane.
    Tracked[p]=found ? displacement : -kHud;
}

Texture2D<float> Proposal : register(t1);
// Only an isolated tracking failure completely surrounded by one
// surface can inherit motion. Read immutable proposals so a recovered
// pixel can never grow into a newly visible region or through the HUD.
[numthreads(8,8,1)]
void CS_Resolve(uint3 tid : SV_DispatchThreadID) {
    int2 p=int2(tid.xy);
    if (any(p>=size)) return;
    float d=Proposal[p];
    [branch] if (d==-kHud && all(p>0) && all(p<size-1)) {
        float3 c=guide(Now[p].rgb);
        float lo=kHud,hi=-kHud,nearest=1.,choice=0.;
        int support=0;
        [loop] for (int i=1;i<9;i++) {
            int2 t=p+neighbours[i];
            float v=Proposal[t];
            lo=min(lo,v);
            hi=max(hi,v);
            if (abs(v)>=kHud || hi-lo>.75) break;
            float e=error3(c,guide(Now[t].rgb));
            if (e<nearest) { nearest=e; choice=v; }
            if (e<.16) ++support;
            if (i==8 && support>=3 && nearest<.10) d=choice;
        }
    }
    bool known=abs(d)<kHud;
    float limit=2.*min(p.x,size.x-1-p.x);
    Tracked[p]=known ? clamp(d,-limit,limit) : 0.;
    Pin[p]=known ? 0. : 1.;
}

Texture2D<float> Pinned : register(t1);
RWTexture2D<float4> Left : register(u0);
RWTexture2D<float4> Right : register(u1);
[numthreads(8,8,1)]
void CS_Protect(uint3 tid : SV_DispatchThreadID) {
    int2 p=int2(tid.xy);
    if (any(p>=size) || Pinned[p]<.5) return;
    float4 current=float4(Now[p].rgb,1.);
    Left[p]=current;
    Right[p]=current;
}
