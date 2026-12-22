// The interface of a game that blends it straight over its two views, taken back from
// the picture: full = colour * alpha + under * (1 - alpha), where `under` is the same
// picture before the interface. Many pairs of colour and alpha give the same pixel, and
// the layer is laid over another place of the scene than the one it was taken from: a
// solid panel taken for a thin one would show the scene through.
//
// One pixel gives the least opacity it can have. The pixels around it give the rest: under
// a solid panel the scene varies and the picture does not; under one of half, the picture
// varies half as much. So how much of the scene's variations comes through is measured,
// near each pixel, then further away where the scene is too plain to tell.
//
// Everything is in the numbers the game's picture is made of, encoded as for an ordinary
// screen, for that is where the game blended: turned into light first, a panel of half
// would come back as something else.
cbuffer InterfaceLiftCB : register(b0) {
    int2 size;
    float noise;            // a channel that differs by less has not changed
    int tile;               // pixels each way in one place of the measures
};

Texture2D<float4> Full : register(t0);      // the picture as the game shows it
Texture2D<float4> Under : register(t1);     // the same before its interface
SamplerState Smooth : register(s0);

static const float3 kGrey = float3(0.299, 0.587, 0.114);

// ---- what changed, place by place ------------------------------------------------
// Of the pixels that became brighter, and apart from them of those that became darker:
// white letters on a dark panel are two things, each with its own opacity. Means over a
// place of c (1 for such a pixel, 0 for any other), cu, cf, cuu, cuf and cff, for the
// scene u and the picture f.
RWTexture2D<float4> BrighterOut : register(u0);   // c, cu, cf, cuu
RWTexture2D<float4> DarkerOut : register(u1);
RWTexture2D<float4> BothOut : register(u2);       // cuf, cff of the first, of the second

[numthreads(4, 4, 1)]
void CS_LiftMeasure(uint3 id : SV_DispatchThreadID) {
    int2 from = int2(id.xy) * tile, to = min(from + tile, size);
    if (any(from >= size)) return;
    float4 sum[2] = {float4(0, 0, 0, 0), float4(0, 0, 0, 0)};
    float4 both = 0.0;
    for (int y = from.y; y < to.y; ++y) {
        for (int x = from.x; x < to.x; ++x) {
            float3 full = saturate(Full[int2(x, y)].rgb), under = saturate(Under[int2(x, y)].rgb);
            if (all(abs(full - under) < noise)) continue;
            float u = dot(under, kGrey), f = dot(full, kGrey);
            float4 one = float4(1.0, u, f, u * u);
            if (f >= u) sum[0] += one, both.xy += float2(u * f, f * f);
            else sum[1] += one, both.zw += float2(u * f, f * f);
        }
    }
    float count = float((to.x - from.x) * (to.y - from.y));
    BrighterOut[id.xy] = sum[0] / count;
    DarkerOut[id.xy] = sum[1] / count;
    BothOut[id.xy] = both / count;
}

// ---- the layer -------------------------------------------------------------------
Texture2D<float4> Brighter : register(t2);
Texture2D<float4> Darker : register(t3);
Texture2D<float4> Both : register(t4);
// What side_by_side.hlsl lays: the colour already weighed by its opacity, the opacity.
RWTexture2D<unorm float4> LayerOut : register(u0);

// The levels looked at: around the pixel, further away.
static const float kNear = 2.0, kFar = 4.0;
// `before` is what is thought of the share of the scene that comes through, from further
// away, and counts for as much as a scene that varies by kPlain. Nothing told from any
// distance: none does, a panel is solid. Not the whole picture's own measure, which is
// that of other panels.
static const float kPlain = 0.0001;

float changed(float2 at, float level) {
    return Brighter.SampleLevel(Smooth, at, level).r + Darker.SampleLevel(Smooth, at, level).r;
}
struct Pixels {
    float share, mean;      // how many of the place, and what the picture is there
    float scene, both, picture;     // how much they vary, and together
};
Pixels pixels(float4 a, float2 b) {
    Pixels p;
    float each = 1.0 / max(a.r, 1e-4), u = a.g * each, f = a.b * each;
    p.share = a.r, p.mean = f;
    p.scene = max(a.a * each - u * u, 0.0);
    p.both = b.x * each - u * f;
    p.picture = max(b.y * each - f * f, 0.0);
    return p;
}
float slope(Pixels p, float before) {
    return saturate((p.both + kPlain * before) / (p.scene + kPlain));
}
// How much of the picture's variations are the scene's: 1 when it follows to the letter.
float follows(Pixels p) { return p.both * abs(p.both) / (p.scene * p.picture + 1e-8); }

// `things`: how many separate things there may be in such a place, to weigh chance.
float through(float2 at, float level, bool brighter, float things, float before) {
    float4 a = Brighter.SampleLevel(Smooth, at, level), b = Darker.SampleLevel(Smooth, at, level);
    float4 c = Both.SampleLevel(Smooth, at, level);
    if (a.r + b.r < 0.004) return before;
    // Letters on a solid panel vary by themselves, and seem to follow the scene by
    // chance: the less a place tells, the more what is further away is believed.
    Pixels all_of_them = pixels(a + b, c.xy + c.zw);
    float chance = all_of_them.picture * (1.0 - saturate(follows(all_of_them))) /
                   ((all_of_them.scene + kPlain) * things);
    float whole = lerp(before, slope(all_of_them, before), 0.01 / (0.01 + chance));
    if ((brighter ? a.r : b.r) < 0.004) return whole;
    // By themselves, where the picture there follows the scene to the letter. Not
    // otherwise: to be brighter than the scene is already to depend on it, a little.
    Pixels own = pixels(brighter ? a : b, brighter ? c.xy : c.zw);
    return lerp(whole, slope(own, before), smoothstep(0.8, 0.95, follows(own)));
}
// A plain panel around, of the very colour `light`.
bool of_a_panel(float4 a, float2 b, float light) {
    Pixels p = pixels(a, b);
    return p.share > 0.06 && p.picture < 0.0004 && abs(light - p.mean) < 0.02;
}

[numthreads(8, 8, 1)]
void CS_InterfaceLift(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(size))) return;
    float3 full = saturate(Full[id.xy].rgb), under = saturate(Under[id.xy].rgb);
    float3 change = full - under;
    // Brighter: at least what brings `under` to one; darker: to nothing. A channel that
    // only rounding moved must not count: next to white, one step would be a solid spot.
    float3 room = change > 0.0 ? 1.0 - under : under;
    float3 least = abs(change) < noise ? 0.0 : abs(change) / max(room, 1e-6);
    float alpha = saturate(max(least.r, max(least.g, least.b)));

    float2 at = (float2(id.xy) + 0.5) / float2(size);
    float2 step_near = exp2(kNear) * float(tile) / float2(size);
    float2 step_far = exp2(kFar) * float(tile) / float2(size);
    float here = changed(at, kNear);
    if (alpha <= 0.0 && here <= 0.0 && changed(at, kFar) <= 0.0) {
        LayerOut[id.xy] = 0.0;
        return;
    }
    // At the edge of a panel, what is measured is its inside.
    float2 inside = at;
    float most = here;
    [unroll] for (int i = 0; i < 4; ++i) {
        float2 there = at + float2(i & 1 ? 1.0 : -1.0, i & 2 ? 1.0 : -1.0) * step_near;
        float share = all(there > 0.0) && all(there < 1.0) ? changed(there, kNear) : 0.0;
        if (share > most + 0.02) most = share, inside = there;
    }
    float light = dot(full, kGrey);
    bool brighter = alpha > 0.0 ? light >= dot(under, kGrey)
                                : Brighter.SampleLevel(Smooth, at, kNear).r >= Darker.SampleLevel(Smooth, at, kNear).r;
    float solid = 1.0 - through(inside, kNear, brighter, 8.0,
                        through(inside, kFar, brighter, 24.0, 0.0));
    if (alpha > 0.0) {
        // Only in a panel, where all changed: around a letter over the bare scene, what is
        // half covered is a letter's edge, and the least is what it is.
        alpha = max(alpha, lerp(alpha, solid, smoothstep(0.7, 0.9, most)));
    } else {
        // Nothing changed here: no interface; or, in the middle of one, the scene had its
        // very colour. In a dark scene under a dark menu, that is a good part of it: known
        // by the menu's colour, with the menu on both sides.
        float in_it = smoothstep(0.85, 0.97, here);
        float4 c = Both.SampleLevel(Smooth, at, kFar);
        if (solid > 0.9 && (of_a_panel(Brighter.SampleLevel(Smooth, at, kFar), c.xy, light) ||
                            of_a_panel(Darker.SampleLevel(Smooth, at, kFar), c.zw, light))) {
            float2 x = float2(step_far.x, 0.0), y = float2(0.0, step_far.y);
            float sides = max(min(changed(at - x, kFar), changed(at + x, kFar)),
                              min(changed(at - y, kFar), changed(at + y, kFar)));
            in_it = max(in_it, smoothstep(0.35, 0.5, sides));
        }
        alpha = solid * in_it;
    }
    if (alpha <= 0.0) {
        LayerOut[id.xy] = 0.0;
        return;
    }
    float3 colour = saturate(under + change / alpha);
    LayerOut[id.xy] = float4(colour * alpha, alpha);
}
