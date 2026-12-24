// The game's interface, laid over the relief like the subtitles of a film: lifted
// off the picture and put back flat. The sight and what the game pins on its world
// (markers.hlsl) each get their own depth.
//
// CS_Lift takes it off, CS_Sort tells the sight from the rest, CS_Measure and
// CS_Settle choose how deep each goes, CS_Lay puts them over one eye. Disparities as in
// relief.hlsl (pixels, positive in front of the screen).
cbuffer InterfaceCB : register(b0) {
    int2 size;
    float base_px;        // where the interface is when nothing is in its way
    float margin_px;      // how far in front of what it covers
    float limit_px;       // never further out than this
    float eye_sign;
    float settle;         // share of the way to the new depth made in this picture
    int first;            // nothing before this picture to come from
    int2 sight;           // where the sight is, doubled: its two sides add up to this
    float settle_sight;   // the same as settle, for the sight: faster
    int first_markers;
    float2 curve;         // see layer_place()
    float settle_marker_near, settle_marker_far;
    int linear_hud, hdr;
};

// ---- lifted off -----------------------------------------------------------------
Texture2D<float4> Whole : register(t0);    // the picture as the game shows it
Texture2D<float4> Clean : register(t1);    // the same without its interface
RWTexture2D<float4> LayerOut : register(u0);   // rgb times alpha, alpha

float3 decode_hud(float3 x) {
    return x<=.04045 ? x/12.92 : pow(saturate((x+.055)/1.055),2.4);
}
float3 encode_hud(float3 x) {
    return x<=.0031308 ? 12.92*x : 1.055*pow(saturate(x),1.0/2.4)-.055;
}

// whole = layer.rgb + clean * (1 - layer.a). Many layers satisfy it; the one taken
// is the most transparent whose colour exists.
[numthreads(8, 8, 1)]
void CS_Lift(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float3 whole = Whole[p].rgb, clean = Clean[p].rgb;
    if (all(whole==clean)) { LayerOut[p]=0; return; }
    if (linear_hud) {
        whole=decode_hud(whole);
        clean=decode_hud(clean);
    }
    float3 change = whole - clean;
    float3 room = change > 0.0 ? 1.0 - clean : clean;
    float3 needed = abs(change) < (linear_hud ? .0001 : 0.5 / 255.0) ? 0.0 : abs(change) / max(room, 1e-4);
    float a = saturate(max(needed.r, max(needed.g, needed.b)));
    // scRGB includes negative primaries and highlights above reference white.
    float3 ink = whole - clean * (1.0 - a);
    LayerOut[p] = float4(hdr ? ink : saturate(ink), a);
}

// ---- when the game only gives the interface alone -----------------------------------
// What the interface hides is then made up from what is around it, and CS_Lift goes on
// as if the game had given it. The eyes only see of it the thin edges that the
// interface uncovers when it moves sideways; a pane of glass takes along what is seen
// through it.
Texture2D<float4> Alone : register(t1);
RWStructuredBuffer<uint> Share : register(u0);
SamplerState Smooth : register(s0);
RWTexture2D<float4> KnownOut : register(u0);   // rgb times what is known, what is known

// How much of it is solid, seen on one pixel in sixteen. A film or a menu that hides
// everything: whatever world goes on behind it has nothing to say (see CS_Settle).
[numthreads(8, 8, 1)]
void CS_Share(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy) * 4;
    if (all(p < size) && Alone[p].a > 0.98) InterlockedAdd(Share[0], 1);
}

// Where in the layer the game takes what it shows at a pixel. Some bend their interface
// like the glass of an old television: rows move apart towards the sides, columns
// towards the top and the bottom.
float2 layer_place(float2 pixel) {
    float2 from_middle = (pixel + 0.5) / size * 2.0 - 1.0;
    float2 there = from_middle * (1.0 - curve * from_middle.yx * from_middle.yx);
    return there * 0.5 + 0.5;
}

// A little around it too: the game may smear it when it lays it over the picture.
static const int kAround = 2;
// Fainter than this, it is a veil over the scene, and goes with it.
static const float kFaint = 0.08, kThere = 0.16;

[numthreads(8, 8, 1)]
void CS_Known(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float there = 0.0;
    [unroll] for (int y = -kAround; y <= kAround; ++y)
        [unroll] for (int x = -kAround; x <= kAround; ++x) {
            float4 l = Alone.SampleLevel(Smooth, layer_place(p + int2(x, y)), 0);
            there = max(there, max(l.a, max(l.r, max(l.g, l.b))));
        }
    float known = 1.0 - smoothstep(kFaint, kThere, there);
    KnownOut[p] = float4(Whole[p].rgb * known, known);
}

// Known, with its smaller and smaller copies: each the mean of what is known there.
Texture2D<float4> Known : register(t1);
RWTexture2D<float4> UnderOut : register(u0);

[numthreads(8, 8, 1)]
void CS_Under(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float known = Known[p].a;
    float3 whole = Whole[p].rgb;
    float4 found = 0.0;
    // Each coarser texel spans four times the area. Once a neighbourhood
    // contains background, downweight broader footprints accordingly. This
    // keeps distant colours from bleeding through newly uncovered HUD edges.
    float weight = 1.0;
    if (known < 1.0) {
        [loop] for (int level = 1; level < 12; ++level) {
            found += weight * Known.SampleLevel(Smooth, (p + 0.5) / size, level);
            if (found.a > 0.0) weight *= 0.25;
            if (weight <= found.a * 0.001) break;
        }
    }
    UnderOut[p] = float4(lerp(found.rgb / max(found.a, 1e-4), whole, known), 1.0);
}

// ---- the sight and the rest -------------------------------------------------------
// The sight is aimed, not read: it belongs where the thing aimed at is. Every game
// draws it the same from left to right and from top to bottom, around a point that
// never moves (not always the middle of the picture). Nothing else is: a marker or
// a name that comes near it is missing on the other side.
Texture2D<float4> Layer : register(t0);
RWTexture2D<unorm float> SightOut : register(u0);   // 1 = part of the sight

// The sight opens when one shoots or runs: room is left for it.
int sight_half() { return int(uint(size.y) * 22u / 100u); }
int far_from_sight(int2 p) {
    int2 d = abs(2 * p - sight);
    return max(d.x, d.y) >> 1;
}

// The most opaque around p: the sides may differ by a pixel.
float most_around(int2 p) {
    float most = 0.0;
    [unroll] for (int i = 0; i < 9; ++i) {
        int2 at = p + int2(i % 3u, uint(i) / 3u) - 1;
        if (all(at >= 0) && all(at < size)) most = max(most, Layer[at].a);
    }
    return most;
}

[numthreads(8, 8, 1)]
void CS_Sort(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float a = Layer[p].a, part = 0.0;
    if (a > 0.0 && far_from_sight(p) <= sight_half()) {
        int2 across = sight - p;
        float other = min(most_around(int2(across.x, p.y)),
                          min(most_around(int2(p.x, across.y)), most_around(across)));
        part = other >= 0.35 * a ? 1.0 : 0.0;
    }
    SightOut[p] = part;
}

// ---- how deep ---------------------------------------------------------------------
// The interface goes just in front of what it covers, or the eyes would see it
// through the thing in front of it. The sight goes where the thing aimed at is.
Texture2D<float> Disp : register(t1);
Texture2D<float> Sight : register(t2);
Texture2D<float> Held : register(t3);
RWStructuredBuffer<uint> Count : register(u0);

static const int kBins = 64;
static const int kSightSize = 2 * kBins;       // pixels of the sight
static const int kCounts = kSightSize + 1;

int bin_of(float d) {
    return clamp(int((d + limit_px) / (2.0 * limit_px) * kBins), 0, kBins - 1);
}
float of_bin(float b) { return (b + 0.5) / kBins * 2.0 * limit_px - limit_px; }

[numthreads(8, 8, 1)]
void CS_Clear(uint3 id : SV_DispatchThreadID) {
    uint i = id.y * 8 + id.x;
    if (i < uint(kCounts)) Count[i] = 0;
}

// One pixel in four is enough.
[numthreads(8, 8, 1)]
void CS_Measure(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy) * 2;
    if (any(p >= size)) return;
    // What is aimed at: the very middle, whatever the sight draws there. The weapon
    // is not: its barrel passes there each time it shakes.
    if (far_from_sight(p) <= max(int(uint(size.y) / 57u), 2) && Held[p] < 0.5)
        InterlockedAdd(Count[kBins + bin_of(Disp[p])], 1);
    if (Layer[p].a <= 0.12) return;
    // The codes in between belong to what is pinned on the world (markers.hlsl): each has
    // its own depth, and the sheet does not count it.
    if (Sight[p] > 0.9) InterlockedAdd(Count[kSightSize], 1);
    else if (Sight[p] < 1.0 / 64.0) InterlockedAdd(Count[bin_of(Disp[p])], 1);
}

// Disparities: x the interface's, y the sight's.
StructuredBuffer<uint> Counted : register(t0);
StructuredBuffer<uint> Solid : register(t1);   // CS_Share's
RWStructuredBuffer<float2> Depth : register(u0);

static const float kNothing = -1e9;

// The disparity below which `share` of the pixels are; `none` without any.
float below(int from, float share, float none) {
    uint all_of_them = 0, so_far = 0;
    [loop] for (int i = 0; i < kBins; ++i) all_of_them += Counted[from + i];
    if (all_of_them == 0) return none;
    uint wanted = uint(ceil(share * all_of_them));
    [loop] for (int b = 0; b < kBins; ++b) {
        so_far += Counted[from + b];
        if (so_far >= wanted) return of_bin(b);
    }
    return none;
}

[numthreads(1, 1, 1)]
void CS_Settle(uint3 id : SV_DispatchThreadID) {
    float2 now;
    // Nine tenths: a corner of it over a rifle does not pull it all forward.
    now.x = min(max(base_px, below(0, 0.9, -limit_px) + margin_px), limit_px);
    // A sight is a few lines. What fills a quarter of its place is a menu, which
    // happens to be the same on all sides.
    uint place = uint(sight_half() * sight_half());        // a quarter of its pixels
    now.y = Counted[kSightSize] * 4 > place
                ? now.x
                : clamp(below(kBins, 0.5, kNothing), -limit_px, limit_px);
    // Nothing but the weapon there: what was aimed at is still behind it.
    if (Counted[kSightSize] * 4 <= place && below(kBins, 0.5, kNothing) == kNothing)
        now.y = first ? now.x : Depth[0].y;
    // All one sees is the interface: a flat picture, on the screen, at once.
    if (Solid[0] * 16 > uint(size.x * size.y) / 10u * 9u) {
        Depth[0] = 0.0;
        return;
    }
    if (!first) {
        now.x = lerp(Depth[0].x, now.x, settle);
        now.y = lerp(Depth[0].y, now.y, settle_sight);
    }
    Depth[0] = now;
}

// ---- laid over one eye --------------------------------------------------------------
Texture2D<float4> Eye : register(t1);
StructuredBuffer<float2> Chosen : register(t3);
RWTexture2D<float4> Out : register(u0);

// The layer moved sideways by whole and parts of a pixel. Outside the picture there
// is no interface.
float4 layer_at(float x, int y, float kind) {
    int at = int(floor(x));
    float t = x - at;
    float4 sum = 0.0;
    [unroll] for (int i = 0; i < 2; ++i) {
        int2 p = int2(at + i, y);
        if (p.x < 0 || p.x >= size.x) continue;
        if (abs(Sight[p] - kind) > 0.01) continue;
        sum += Layer[p] * (i ? t : 1.0 - t);
    }
    return sum;
}

void lay_over(int2 p, float4 markers) {
    float4 eye = Eye[p];
    float4 l = layer_at(p.x - 0.5 * eye_sign * Chosen[0].x, p.y, 0.0);
    float4 s = layer_at(p.x - 0.5 * eye_sign * Chosen[0].y, p.y, 1.0);
    l += markers * (1.0 - l.a);
    l = s + l * (1.0 - s.a);
    float3 rgb=l.rgb + eye.rgb * (1.0 - l.a);
    if (linear_hud && l.a>0)
        rgb=encode_hud(l.rgb+decode_hud(eye.rgb)*(1.0-l.a));
    Out[p] = float4(rgb, lerp(eye.a, 1.0, l.a));
}

[numthreads(8, 8, 1)]
void CS_Lay(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (all(p < size)) lay_over(p, 0.0);
}
