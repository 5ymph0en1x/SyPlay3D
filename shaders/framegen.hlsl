// Estimate motion about the desired instant. A candidate h reads A(p-h) and
// B(p+h). Colour and raw Z always come from the same correspondences.
cbuffer Params : register(b0) {
    int2 size;
    int2 zSize;
    int2 blocks;
    int reversed;
    int pad;
};
Texture2D<float4> B : register(t0);
Texture2D<float> ZB : register(t1);
Texture2D<float4> A : register(t2);
Texture2D<float> ZA : register(t3);
Texture2D<float4> field : register(t4);
Texture2D<float> cut : register(t5);
Texture2D<int2> forward : register(t6);
Texture2D<int2> backward : register(t7);
RWTexture2D<float4> image : register(u0);
RWTexture2D<float> depth : register(u1);
RWTexture2D<float4> flow : register(u2);
RWTexture2D<float> reject : register(u3);
RWTexture2D<float4> lumaA : register(u4);
RWTexture2D<float4> lumaB : register(u5);

float z(int2 p) { return ZB[uint2((2*p+1)*zSize)/uint2(2*size)]; }
float q(float d) { return reversed ? d : 1-d; }
float gap(float a, float b) {
    return abs(a-b)/max(max(a,b),0.0001);
}
float difference(int2 a, int2 b) {
    float3 rgb = abs(A[a].rgb-B[b].rgb);
    return dot(rgb,float3(.25,.5,.25)) + .35*gap(q(ZA[a]),q(z(b)));
}

// An owned copy is necessary: the bridge can recycle the previous slot
// before the next render. Both history surfaces use the colour grid.
[numthreads(8,8,1)]
void Store(uint3 tid : SV_DispatchThreadID) {
    int2 p = tid.xy;
    if (any(p >= size)) return;
    image[p] = B[p];
    depth[p] = z(p);
}

float cost(int2 centre, int2 h) {
    float e = 0;
    [unroll] for (int j=-3;j<=3;j+=3)
    [unroll] for (int i=-3;i<=3;i+=3) {
        int2 p = centre + int2(i,j);
        e += difference(clamp(p-h,0,size-1),clamp(p+h,0,size-1));
    }
    return e/9 + .00035*dot(float2(h),float2(h)) / 12;
}

void writeFlow(int2 tile,int2 best,float score) {
    // Thin foregrounds can move farther than their own width. Keep a bound
    // per tile so the synthesis pass can look for these missing silhouettes.
    float crossing = 0;
    [loop] for (int j=0;j<8;++j)
    [loop] for (int i=0;i<8;++i) {
        int2 s = min(size-1,tile*8+int2(i,j));
        float qa = q(ZA[s]), qb = q(z(s));
        if (gap(qa,qb)>.25) crossing = max(crossing,max(qa,qb));
    }
    flow[tile] = float4(best,score,crossing);
}

[numthreads(8,8,1)]
void Luma(uint3 tid : SV_DispatchThreadID) {
    int2 p=tid.xy;
    if (any(p>=size)) return;
    float3 weights=float3(.2126,.7152,.0722);
    lumaA[p]=float4(dot(A[p].rgb,weights).xxx,1);
    lumaB[p]=float4(dot(B[p].rgb,weights).xxx,1);
}

// NVIDIA returns one S10.5 displacement per 4x4 cell, from each endpoint.
// Convert it to a half displacement about the desired instant. Re-sample
// at the two predicted endpoints to account for motion across cell boundaries.
int2 cell(int2 p) { return clamp(p,0,size-1)>>2; }
[numthreads(8,8,1)]
void NvidiaMotion(uint3 tid : SV_DispatchThreadID) {
    int2 tile = tid.xy;
    if (any(tile >= blocks)) return;
    int2 p = tile*8+4;
    int2 left=int2(round(float2(forward[cell(p)])/64));
    int2 right=int2(round(-float2(backward[cell(p)])/64));
    int2 a=int2(round(float2(forward[cell(p-left)])/64));
    int2 b=int2(round(-float2(backward[cell(p+right)])/64));
    float ea=cost(p,a), eb=cost(p,b);
    int2 h=ea<eb?a:b;
    float score=min(ea,eb);
    if (any(abs(a-b)>2)) {
        float stationary=cost(p,0);
        if (stationary<score) { h=0; score=stationary; }
    }
    writeFlow(tile,h,score);
}

// One group, no CPU read-back. If much of the picture cannot be
// matched, show the newer original instead of dissolving across a cut.
groupshared float errors[256];
[numthreads(16,16,1)]
void CheckCut(uint3 tid : SV_GroupThreadID, uint i : SV_GroupIndex) {
    int2 p = ((int2(tid.xy)*2+1)*blocks)>>5;
    errors[i] = min(.4,field[p].z);
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint step=128;step>0;step>>=1) {
        if (i<step) errors[i]+=errors[i+step];
        GroupMemoryBarrierWithGroupSync();
    }
    if (i==0) reject[int2(0,0)] = errors[0] > .125*256 ? 1 : 0;
}

[numthreads(8,8,1)]
void Synthesize(uint3 tid : SV_DispatchThreadID) {
    int2 p = tid.xy;
    if (any(p >= size)) return;
    float4 c = B[p];
    float d = z(p);
    float still = difference(p,p);
    if (!cut[int2(0,0)]) {
        int2 best = 0;
        float score = still;
        float crossing = 0;
        // Neighbours supply alternatives along silhouettes and across tile seams.
        [loop] for (int j=-1;j<=1;++j)
        [loop] for (int i=-1;i<=1;++i) {
            float4 candidate = field[clamp((p>>3)+int2(i,j),0,blocks-1)];
            crossing = max(crossing,candidate.w);
            int2 h = int2(candidate.xy);
            if (still<=.0001 || all(h==0) || any(p<abs(h)) || any(p+abs(h)>=size)) continue;
            float e = difference(p-h,p+h) + .18*candidate.z + .002*(abs(i)+abs(j));
            if (e<score) { best=h; score=e; }
        }
        int2 a = p-best, b = p+best;
        if (score<.14 && gap(q(ZA[a]),q(z(b))) < .12) {
            c = (A[a]+B[b])*.5;
            d = (ZA[a]+z(b))*.5;
        } else if (q(ZA[p]) < q(d)*.88) {
            // A newly covered patch: keep the visible background from A.
            c = A[p];
            d = ZA[p];
        }
        // A narrow post can occupy neither endpoint at p. Verify a nearer
        // surface on opposite sides, with the background visible in the
        // opposite frames. Do not join two stationary posts into a new one.
        if (crossing > q(d)*1.3) {
            float confidence=.085;
            int2 selected=0;
            [loop] for (int k=-11;k<=11;++k) {
                if (!k) continue;
                [unroll] for (int axis=0;axis<2;++axis) {
                    int2 h = axis ? int2(0,k) : int2(k,0);
                    if (any(p<abs(h)) || any(p+abs(h)>=size)) continue;
                    int2 u=p-h, v=p+h;
                    float qa=q(ZA[u]), qb=q(z(v));
                    if (min(qa,qb) <= q(d)*1.3 || gap(qa,qb)>.05 ||
                        q(z(u)) > qa*.75 || q(ZA[v]) > qb*.75) continue;
                    float e = difference(u,v) + .001*abs(k);
                    if (e<confidence) { selected=h; confidence=e; }
                }
            }
            if (any(selected!=0)) {
                c = (A[p-selected]+B[p+selected])*.5;
                d = (ZA[p-selected]+z(p+selected))*.5;
            }
        }
    }
    image[p] = c;
    depth[p] = d;
}
