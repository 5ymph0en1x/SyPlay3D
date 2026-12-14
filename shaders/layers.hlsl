// Sample the layers before any stereo displacement or generated frame.
Texture2D<float4> Picture : register(t0);
Texture2D<float> RawDepth : register(t1);
Texture2D<float4> Extra : register(t2);
RWTexture2D<uint4> Samples : register(u0);

uint packed(float4 c) {
    uint4 b=uint4(round(saturate(c)*255));
    return b.x|(b.y<<8)|(b.z<<16)|(b.w<<24);
}

[numthreads(8,8,1)]
void SampleLayers(uint3 id : SV_DispatchThreadID) {
    uint2 size, grid, zSize;
    Samples.GetDimensions(grid.x,grid.y);
    if (any(id.xy>=grid)) return;
    Picture.GetDimensions(size.x,size.y);
    RawDepth.GetDimensions(zSize.x,zSize.y);
    uint2 p=(id.xy*2+1)*size/(2*grid), q=(id.xy*2+1)*zSize/(2*grid);
    Samples[id.xy]=uint4(packed(Picture[p]),packed(Extra[p]),asuint(RawDepth[q]),0);
}

// A row permutation only. This never changes the hardware depth convention.
RWTexture2D<float> Aligned : register(u0);
[numthreads(8,8,1)]
void AlignDepth(uint3 id : SV_DispatchThreadID) {
    uint2 size;
    Aligned.GetDimensions(size.x,size.y);
    if (all(id.xy<size)) Aligned[id.xy]=RawDepth[uint2(id.x,size.y-1-id.y)];
}
