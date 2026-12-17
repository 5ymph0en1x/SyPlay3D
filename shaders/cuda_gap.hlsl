// The CUDA pass sees only this private, linear buffer. No registration of
// the game's depth, swap chain, typeless eyes or externally shared textures.
Texture2D<float4> Own : register(t0);
Texture2D<float> Disp : register(t1);
Texture2D<uint> Info : register(t2);
Texture2D<float> Held : register(t3);
Texture2D<float4> Left : register(t4);
Texture2D<float4> Right : register(t5);
Texture2D<float4> Mask : register(t6);
RWStructuredBuffer<uint2> Samples : register(u0);

uint rgb(float3 c) {
    uint3 u = (uint3)round(255 * saturate(c));
    return u.x | (u.y << 8) | (u.z << 16);
}

[numthreads(16, 8, 1)]
void Gather(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    Disp.GetDimensions(w, h);
    uint2 p = id.xy;
    if (p.x >= w || p.y >= h) return;
    uint i = p.y * w + p.x;
    float4 a = Left[p], b = Right[p];
    // Unbound mask reads zero. Keep the low three contour flags and kLent.
    bool protected_pixel = Mask[p].a > 0 || Held[p] > 0;
    uint flags = (Info[p] & 15u) | (protected_pixel ? 16u : 0u);
    Samples[i] = uint2(rgb(Own[p].rgb) | (flags << 24), asuint(Disp[p]));
    // Only zero coverage qualifies. Bit 31 requests work. Bit 30 will
    // signal a completed proposal. All flags are overwritten every frame.
    Samples[w*h+i] = uint2(!protected_pixel && a.a == 0 ? rgb(a.rgb) | 0x80000000u : 0u,
                           !protected_pixel && b.a == 0 ? rgb(b.rgb) | 0x80000000u : 0u);
}

StructuredBuffer<uint2> Results : register(t0);
RWTexture2D<unorm float4> EyeL : register(u0);
RWTexture2D<unorm float4> EyeR : register(u1);

float4 colour(uint u) {
    return float4(u & 255, (u >> 8) & 255, (u >> 16) & 255, 0) / 255.0;
}

[numthreads(16, 8, 1)]
void Composite(uint3 id : SV_DispatchThreadID) {
    uint w, h;
    EyeL.GetDimensions(w, h);
    uint2 p = id.xy;
    if (p.x >= w || p.y >= h) return;
    uint2 result = Results[w*h+p.y*w+p.x];
    if (result.x & 0x40000000u) EyeL[p] = colour(result.x);
    if (result.y & 0x40000000u) EyeR[p] = colour(result.y);
}
