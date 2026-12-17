#include <cuda_runtime.h>

namespace sj3d {
namespace {
constexpr unsigned Step = 1u << 24, Protected = 16u << 24;
constexpr unsigned Empty = 0x80000000u, Candidate = 0x40000000u;

__device__ float3 rgb(unsigned u) {
    return make_float3(float(u & 255), float((u >> 8) & 255), float((u >> 16) & 255));
}
__device__ float3 operator+(float3 a, float3 b) { return make_float3(a.x+b.x,a.y+b.y,a.z+b.z); }
__device__ float3 operator-(float3 a, float3 b) { return make_float3(a.x-b.x,a.y-b.y,a.z-b.z); }
__device__ float3 operator*(float3 a, float w) { return make_float3(a.x*w,a.y*w,a.z*w); }
__device__ float norm(float3 a) { return fmaxf(fabsf(a.x),fmaxf(fabsf(a.y),fabsf(a.z))); }
__device__ unsigned channel(float v) { return __float2uint_rn(fminf(255.f,fmaxf(0.f,v))); }
__device__ unsigned pack(float3 c) { return channel(c.x) | (channel(c.y)<<8) | (channel(c.z)<<16); }
__device__ float depth(uint2 a) { return __uint_as_float(a.y); }

// dir points from the background toward the occluder. Work in the same
// epipolar coordinates as CS_Eye. A target must lie between the two
// projections of an actual depth step, with an unambiguous far endpoint.
__device__ unsigned predict(const uint2* row, int width, int height, int x, int y, int dir, int reach, unsigned base) {
    int anchor = -1;
    float distance = 0;
    const int first = max(0, x-reach), last = min(width-2, x+reach);
    for (int j=first; j<=last; ++j) {
        if (!(row[j].x & Step)) continue;
        const int a = j + (dir < 0);
        const float gap = .5f * (depth(row[a+dir])-depth(row[a]));
        const float t = float(dir*(x-a)) - .5f*depth(row[a]);
        if (t <= .5f || t > gap + 1.f) continue;
        if (anchor >= 0 || ((row[a].x|row[a+dir].x)&Protected)) return 0;
        anchor = a;
        distance = t;
    }
    // Keep a comparable angular support as resolution increases.
    const int stride = min(3,max(1,(width+800)/1600));
    if (anchor < 0 || distance > 32.f*stride || unsigned(anchor-10*dir*stride) >= unsigned(width)) return 0;
    // Fit a colour ramp from the clean background behind the matte.
    // Even taps fit the ramp, odd taps independently challenge its shape.
    const float d = depth(row[anchor]);
    float3 c[4];
    for (int k=1; k<=10*stride; ++k) {
        const int q = anchor-dir*k;
        const uint2 sample = row[q];
        if ((sample.x & Protected) || (row[min(q,q+dir)].x & Step) ||
            !(fabsf(depth(sample)-d) <= .75f)) return 0;
        if (k >= 4*stride && k%(2*stride)==0) c[k/(2*stride)-2] = rgb(sample.x);
    }
    const float3 slope = ((c[0]-c[3])*3.f+c[1]-c[2])*.05f;
    const float3 origin = (c[0]+c[1]+c[2]+c[3])*.25f + slope*7.f;
    float error = 0;
    float3 test[4];
    #pragma unroll
    for (int k=0; k<4; ++k) {
        const int offset = 3+2*k;
        const float3 held = rgb(row[anchor-offset*dir*stride].x);
        test[k] = held;
        error = fmaxf(error,norm(origin-slope*float(offset)-held));
    }
    if (error > 2.5f || norm(slope)>4.f) return 0;
    // The odd taps must independently support the same trend. Fade the
    // gain as the slope approaches the uncertainty of quantised samples.
    const float3 check = ((test[0]-test[3])*3.f+test[1]-test[2])*.05f;
    const float coherent = .5f*(norm(slope+check)-norm(slope-check));
    const float weight = fminf(1.f,(coherent-.35f)*2.5f);
    if (weight<=0) return 0;

    // Prefer a second observation beyond a narrow occluder. Continue only
    // through one foreground layer and only into the same background.
    float3 proposed = origin + slope * (distance*8.f/(distance+8.f*stride));
    const int limit = min(48, dir>0 ? width-anchor-1 : anchor);
    for (int k=2; k<=limit; ++k) {
        const int q = anchor+dir*k;
        if (row[q].x & Protected) return 0;
        if (!(row[min(q,q-dir)].x & Step)) continue;
        if (fabsf(depth(row[q])-d) > .75f || distance>float(k) || k+7>limit) return 0;
        #pragma unroll
        for (int i=1; i<=7; ++i) {
            const uint2 sample = row[q+dir*i];
            if ((sample.x & Protected) || fabsf(depth(sample)-d) > .75f ||
                (row[min(q+dir*i,q+dir*(i-1))].x & Step)) return 0;
        }
        const float3 far = rgb(row[q+3*dir].x);
        const float3 tail = rgb(row[q+7*dir].x);
        if (norm((far+tail)*.5f-rgb(row[q+5*dir].x))>2.5f) return 0;
        const float3 end = far + (far-tail)*.75f;
        if (norm(end-origin)>40.f || norm(far-tail)>16.f) return 0;
        proposed = origin + (end-origin)*(distance/float(k));
        break;
    }
    // The occluder can hide a corner. Seek a visible cross-section of
    // the same background above and below it. A large colour jump or a
    // second depth boundary vetoes extending one wall across the other.
    const int column = anchor + dir*__float2int_rn(distance);
    if (unsigned(column) >= unsigned(width)) return 0;
    for (int sign=-1; sign<=1; sign+=2) {
        for (int offset=2; offset<=min(height/3,512); offset*=2) {
            if (unsigned(y+sign*offset) >= unsigned(height)) break;
            const uint2* line = row + sign*offset*width;
            const uint2 here = line[anchor-4*dir];
            if (fabsf(depth(here)-d)>.75f || (here.x&Protected)) break;
            const uint2 there = line[column];
            if (there.x&Protected) break;
            if (depth(there)>d+.75f) continue;
            if (depth(there)<d-.75f || norm(rgb(there.x)-rgb(here.x))>48.f) return 0;
            break;
        }
    }
    const float3 old = rgb(base);
    const float change = norm(proposed-old);
    if (change < 1.f || change > 48.f) return 0;
    return Candidate | pack(old + (proposed-old)*(weight*fminf(.65f,12.f/change)));
}

}  // namespace

// One writer per target. Neighbours come only from the immutable centre
// view, so neither eye can recursively copy a reconstruction into the other.
__global__ void stereo_backgrounds(const uint2* source, uint2* eyes, int width, int height, int reach) {
    int i = int(blockIdx.x * blockDim.x + threadIdx.x);
    if (i>=width*height) return;
    uint2 pair = eyes[i];
    if (!((pair.x|pair.y) & Empty)) return;
    const int y = i/width, x = i-y*width;
    const uint2* row = source + (i-x);
    if (pair.x & Empty) pair.x = predict(row,width,height,x,y,1,reach,pair.x);
    if (pair.y & Empty) pair.y = predict(row,width,height,x,y,-1,reach,pair.y);
    eyes[i] = pair;
}

cudaError_t refine_gaps(void* data, int width, int height, int reach, cudaStream_t stream) {
    const int n = width*height;
    auto* p = static_cast<uint2*>(data);
    stereo_backgrounds<<<(n+255)/256,256,0,stream>>>(p,p+n,width,height,reach);
    return cudaGetLastError();
}
}  // namespace sj3d
