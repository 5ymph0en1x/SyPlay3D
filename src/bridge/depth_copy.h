// Shared by the two capture backends. The bridge still exports one raw R32_FLOAT
// value per pixel, regardless of the game's sample count.
#pragma once

namespace sj3d {

constexpr bool depth_samples(unsigned n) {
    return n == 1 || n == 2 || n == 4 || n == 8;
}

// Embedded: the add-on that links this has no shader folder.
constexpr char kCopyDepth[] = R"(
Texture2D<float> src : register(t0);
RWTexture2D<float> dst : register(u0);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) { dst[id.xy] = src[id.xy]; }
)";

// A depth average would put a fictitious surface between the scene and the
// foreground. Keep the nearest covered sample, ignoring clear values by construction.
constexpr char kResolveDepth[] = R"(
Texture2DMS<float> src : register(t0);
RWTexture2D<float> dst : register(u0);
void resolve(uint2 p, bool reversed) {
    uint w, h, count;
    src.GetDimensions(w, h, count);
    if (p.x >= w || p.y >= h) return;
    float z = src.Load(p, 0);
    [loop] for (uint i = 1; i < count; ++i) {
        float s = src.Load(p, i);
        z = reversed ? max(z, s) : min(z, s);
    }
    dst[p] = z;
}
[numthreads(8, 8, 1)]
void normalZ(uint3 id : SV_DispatchThreadID) { resolve(id.xy, false); }
[numthreads(8, 8, 1)]
void reversedZ(uint3 id : SV_DispatchThreadID) { resolve(id.xy, true); }
)";

}  // namespace sj3d
