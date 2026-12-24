// The steps of a game whose weapon Nanite draws, as small as they can be: each says where
// the tables have the pieces when it runs. What counts is what they are called, and what is
// bound where: that is how they are known. Made into fake_nanite_shaders.h by
//   python tests/fake_nanite.py
struct PackedView { float4 row[59]; };
StructuredBuffer<float4> InstanceSceneData : register(t0);
StructuredBuffer<uint> Payload : register(t1);
StructuredBuffer<float4> PrimitiveData : register(t2);
#if BEHIND
Texture2D<float> Before : register(t3);
StructuredBuffer<PackedView> Views : register(t4);
#elif SHADOW
ByteAddressBuffer Pages : register(t3);
#else
StructuredBuffer<PackedView> Views : register(t3);
#endif
RWStructuredBuffer<float4> Out : register(u0);
cbuffer Globals : register(b0) { uint4 how_many; };
cbuffer Scene : register(b1) { uint4 none[2]; uint2 nothing; uint stride; };
cbuffer View : register(b2) { float4 v[100]; };
cbuffer Where : register(b3) { uint where, said_once; };

float3 place(uint i) { return InstanceSceneData[Payload[i] + 2 * stride].xyz; }
float3 owner(uint i) { return PrimitiveData[(asuint(InstanceSceneData[Payload[i]].x) & 0xFFFFF) * 51 + 1].xyz; }

[numthreads(64, 1, 1)]
void InstanceCull(uint i : SV_DispatchThreadID) {
    if (i >= how_many.x) return;
#if BEHIND
    const float3 eye = Views[0].row[43].xyz + Before.Load(0);
#elif SHADOW
    const float3 eye = asfloat(Pages.Load(0));
#else
    const float3 eye = Views[0].row[43].xyz;
#endif
    Out[where - said_once + i] = float4(place(i), length(owner(i) + eye));
}
[numthreads(64, 1, 1)]
void InstanceCullVSM(uint i : SV_DispatchThreadID) { InstanceCull(i); }
[numthreads(64, 1, 1)]
void MainCS(uint i : SV_DispatchThreadID) {
    if (i < how_many.x) Out[where - said_once + i] = float4(place(i), v[74].x);
}
