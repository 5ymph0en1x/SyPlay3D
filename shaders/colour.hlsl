// HDR pictures brought to what an SDR projector shows. The curves are SyLC's
// (yuv_framepack.frag.hlsl): ST 2084, BT.2020 to BT.709, and the BT.2390 knee; what
// is the game's own white comes out as the projector's white.
cbuffer ColourCB : register(b0) {
    int2 size;
    int space;            // 1 = scRGB, 2 = PQ
    float white;          // cd/m2 the game gives to paper white
    float peak;           // cd/m2 of its brightest light
    float3 pad;
};

Texture2D<float4> Hdr : register(t0);
RWTexture2D<float4> ScRgbOut : register(u0);
RWTexture2D<unorm float4> SdrOut : register(u0);

static const float kM1 = 0.1593017578125, kM2 = 78.84375, kC1 = 0.8359375,
                   kC2 = 18.8515625, kC3 = 18.6875;

float3 pq_to_nits(float3 e) {
    float3 p = pow(max(e, 0.0), 1.0 / kM2);
    return 10000.0 * pow(max(p - kC1, 0.0) / max(kC2 - kC3 * p, 1e-4), 1.0 / kM1);
}
float nits_to_pq(float nits) {
    float y = pow(saturate(nits / 10000.0), kM1);
    return pow((kC1 + kC2 * y) / (1.0 + kC3 * y), kM2);
}

static const float3x3 kBt2020to709 = {1.6605, -0.5876, -0.0728,
                                      -0.1246, 1.1329, -0.0083,
                                      -0.0182, -0.1006, 1.1187};

// ITU-R BT.2390: untouched below a knee, then the source's peak brought to the
// display's without ever going beyond it.
float bt2390(float nits, float from, float to) {
    float src = nits_to_pq(max(from, to)), dst = nits_to_pq(to);
    float e = min(nits_to_pq(nits) / src, 1.0), top = dst / src;
    float knee = 1.5 * top - 0.5;
    if (knee < 1.0 && e > knee) {
        float t = (e - knee) / (1.0 - knee), t2 = t * t, t3 = t2 * t;
        e = (2.0 * t3 - 3.0 * t2 + 1.0) * knee + (t3 - 2.0 * t2 + t) * (1.0 - knee) +
            (-2.0 * t3 + 3.0 * t2) * top;
    }
    return pq_to_nits(e * src).x;
}

float3 srgb_encode(float3 l) {
    return l <= 0.0031308 ? 12.92 * l : 1.055 * pow(max(l, 1e-6), 1.0 / 2.4) - 0.055;
}

// Ten bits into eight: the rest is spread over neighbours, always the same way at the
// same place, so that two pictures that are equal stay equal.
float spread(int2 p) {
    return frac(52.9829189 * frac(dot(float2(p), float2(0.06711056, 0.00583715)))) - 0.5;
}

[numthreads(8, 8, 1)]
void CS_ToSdr(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float3 c = Hdr[p].rgb;
    float3 light = space == 2 ? mul(kBt2020to709, pq_to_nits(c)) : c * 80.0;
    light = max(light, 0.0);
    // The three channels by one ratio: the hue stays.
    float most = max(light.r, max(light.g, light.b));
    if (most > 0.0) light *= bt2390(most, peak, white) / most;
    SdrOut[p] = float4(saturate(srgb_encode(saturate(light / white)) + spread(p) / 255.0), 1.0);
}

[numthreads(8, 8, 1)]
void CS_ToScRgb(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(size))) return;
    float3 c = Hdr[id.xy].rgb;
    // An SDR eye is already decoded by its sRGB view. PQ uses absolute nits.
    float3 nits = space == 2 ? mul(kBt2020to709, pq_to_nits(c)) : c * white;
    ScRgbOut[id.xy] = float4(nits / 80.0, 1.0);
}
