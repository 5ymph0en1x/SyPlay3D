// Two eyes into one signal, in a single draw. Each output pixel is the exact
// mean of the part of the picture it covers, in linear light (the eyes are
// read and the target written through sRGB views).
cbuffer PackCB : register(b0) {
    int4 eye_rect[2];     // x, y, width, height of each eye's picture
    int2 source;          // an eye's size
    int anaglyph;         // both eyes on one picture, red / cyan
    int pad;
};

Texture2D<float4> Left : register(t0);
Texture2D<float4> Right : register(t1);

float4 VS(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0);
}

// Native Full-SBS export. UNORM reads preserve the encoded colour values.
// The BGRA8 render target handles channel order, without a second gamma curve.
float4 PS_Katanga(float4 pos : SV_Position) : SV_Target {
    uint w, h;
    Left.GetDimensions(w, h);
    uint2 p = uint2(pos.xy);
    if (p.x < w) return float4(Left[p].rgb, 1.0);
    return float4(Right[p - uint2(w, 0)].rgb, 1.0);
}

// LeiaSR only. Bind encoded UNORM eyes and a UNORM target. Match the
// weaver's 2.2 curve for both eyes, including the final HUD. The CPU
// folds the mid-grey squeeze and subsequent black lift into scale + bias.
cbuffer LeiaCB : register(b1) {
    uint2 slot_size;
    float leia_scale;
    float leia_bias;
};

float4 PS_Leia(float4 pos : SV_Position) : SV_Target {
    uint2 size;
    Left.GetDimensions(size.x, size.y);
    uint2 p = uint2(pos.xy);
    bool right = p.x >= slot_size.x;
    if (right) p.x -= slot_size.x;
    p -= (slot_size - size) / 2;
    if (any(p >= size)) return float4(0, 0, 0, 1);
    float3 encoded = right ? Right[p].rgb : Left[p].rgb;
    float3 light = pow(saturate(encoded), 2.2);
    return float4(pow(saturate(light * leia_scale + leia_bias), 1.0 / 2.2), 1);
}

// Share of source pixel `x` in the output pixel that covers [lo, hi): what it
// covers of it when the picture is reduced, a straight line between neighbours
// when it is enlarged. Each axis on its own: the half formats do both at once.
float share(float x, float lo, float hi) {
    return hi - lo >= 1.0 ? max(0.0, min(hi, x + 1.0) - max(lo, x))
                          : max(0.0, 1.0 - abs(x + 0.5 - 0.5 * (lo + hi)));
}

float3 eye_at(Texture2D<float4> eye, int2 p, int4 rect) {
    float2 scale = float2(source) / float2(rect.zw);
    float2 lo = p * scale, hi = lo + scale;
    float2 margin = scale >= 1.0 ? 0.0 : 1.0;
    int2 first = max(int2(floor(lo - margin)), 0);
    int2 last = min(int2(ceil(hi + margin)) - 1, source - 1);
    float3 sum = 0.0;
    float weight = 0.0;
    [loop] for (int y = first.y; y <= last.y; ++y) {
        float wy = share(float(y), lo.y, hi.y);
        [loop] for (int x = first.x; x <= last.x; ++x) {
            float w = wy * share(float(x), lo.x, hi.x);
            sum += w * eye[int2(x, y)].rgb;
            weight += w;
        }
    }
    return sum / max(weight, 1e-6);
}

float4 PS(float4 pos : SV_Position) : SV_Target {
    int2 p = int2(pos.xy);
    int2 l = p - eye_rect[0].xy, r = p - eye_rect[1].xy;
    bool in_left = all(l >= 0) && all(l < eye_rect[0].zw);
    bool in_right = all(r >= 0) && all(r < eye_rect[1].zw);
    float3 colour = 0.0;                            // the gap stays black
    if (anaglyph) {
        if (in_left)
            colour = float3(eye_at(Left, l, eye_rect[0]).r,
                            eye_at(Right, l, eye_rect[0]).gb);
    } else if (in_left) {
        colour = eye_at(Left, l, eye_rect[0]);
    } else if (in_right) {
        colour = eye_at(Right, r, eye_rect[1]);
    }
    return float4(colour, 1.0);
}
