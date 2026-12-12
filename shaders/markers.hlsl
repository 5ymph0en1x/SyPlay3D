// Cyberpunk navigation. Work on the separate, unbent interface: a yellow
// light in the street cannot pass for an objective. All dimensions below are
// in the 1440-line layer on which the icons were measured.
#include "interface.hlsl"

static const uint kMarkers = 4;
float scale_of_ui() { return size.y / 1440.0; }
float marker_id(uint i) { return (i + 2.0) * 0.125; }  // between HUD and sight

// The game's gold is (245,128,10) at full opacity. Allow for fades and
// antialiasing while keeping red text and neutral highlights out.
float gold(float4 c) {
    return c.g > 0.40 * c.r && c.g < 0.69 * c.r && c.b < 0.22 * c.r
        ? c.r : 0.0;
}

float ink(float2 p) {
    return gold(Alone.SampleLevel(Smooth, (p + 0.5) / size, 0));
}

// Check the rim in eight directions, the empty space on either side of
// the exclamation mark, and its stem. Letters alone are not a marker.
float ring(float2 p, float r) {
    if (ink(p - float2(0, 0.46 * r)) < 0.12 ||
        ink(p + float2(0.52 * r, 0)) + ink(p - float2(0.52 * r, 0)) > 0.28)
        return 0.0;
    const float2 axes[4] = {float2(1,0), float2(0,1),
                            float2(0.707,0.707), float2(0.707,-0.707)};
    float score = 0.0;
    [unroll] for (int i = 0; i < 8; ++i) {
        float2 axis = axes[i & 3] * (i < 4 ? 1.0 : -1.0);
        float2 at = p + r * axis;
        float rim = max(ink(at), max(ink(at - axis), ink(at + axis)));
        score += saturate(rim * 2.5);
    }
    return score;
}

StructuredBuffer<uint> Cover : register(t0);
RWStructuredBuffer<uint> CandidatesOut : register(u0);

[numthreads(8, 8, 1)]
void CS_Find(uint3 id : SV_DispatchThreadID) {
    // At 720p the stem may be just one pixel wide. Skipping odd pixels
    // would send the label back to the HUD whenever the camera moves.
    int2 p = int2(id.xy);
    if (any(p >= size) || Cover[0] * 16 > uint(size.x * size.y) / 10u * 9u) return;
    // At the edge the symbol is a direction and belongs on the glass.
    float2 edge = min(float2(p), float2(size - p)) / size;
    if (edge.x < 0.04 || edge.y < 0.06) return;
    float scale = scale_of_ui();
    float4 centre = Alone[p];
    // At the sight a small white dot can hide the middle of the stem.
    // Keep checking the rim and the distance while the two cross.
    if (gold(centre) < 0.20 && (centre.a < 0.25 || far_from_sight(p) > 16 * scale)) return;
    float score = ring(p, 10.1 * scale);
    if (score < 6.4) score = ring(p, 14.5 * scale);
    if (score < 6.4) return;
    // A letter in the quest title can pass the ring test. An objective
    // has open space on both sides, even when its distance is quite long.
    uint neighbours = 0;
    [loop] for (int j = -9; j <= 9; j += 3)
        [unroll] for (int i = 19; i <= 31; i += 3) {
            neighbours += ink(p + float2(-i, j) * scale) > 0.12 ? 1u : 0u;
            neighbours += ink(p + float2( i, j) * scale) > 0.12 ? 1u : 0u;
        }
    if (neighbours > 5) return;
    // A centred distance below the symbol, independent of units and locale.
    uint left = 0, right = 0;
    [loop] for (int y = 31; y <= 44; y += 3)
        [unroll] for (int x = 2; x <= 26; x += 4) {
            left += ink(p + float2(-x, y) * scale) > 0.12 ? 1u : 0u;
            right += ink(p + float2(x, y) * scale) > 0.12 ? 1u : 0u;
        }
    if (min(left, right) < 3 || left + right < 12) return;
    // One vote per tile. The score comes first, then two 13-bit coordinates.
    uint2 tile = id.xy * uint2(16, 8) / uint2(size);
    uint vote = (uint(score * 7.875) << 26) | (id.y << 13) | id.x;
    InterlockedMax(CandidatesOut[tile.y * 16 + tile.x], vote);
}

// Invert layer_place to use the depth where the game actually put the icon.
float2 on_screen(uint vote) {
    float2 uv = float2(vote & 8191u, (vote >> 13) & 8191u);
    float2 pos = (uv + 0.5) / size * 2.0 - 1.0, s = pos;
    [unroll] for (int i = 0; i < 4; ++i) s = pos / (1.0 - curve * s.yx * s.yx);
    return round((s + 1.0) * 0.5 * size - 0.5);
}

StructuredBuffer<uint> Candidates : register(t0);
// xy = current position, z = filtered disparity, w = transition from HUD to scene.
RWStructuredBuffer<float4> Tracks : register(u0);
groupshared float4 previous[kMarkers];
groupshared uint best, bins[kBins];

// A single group elects up to four distinct markers. Sample a neighbourhood,
// not the pixel hidden by the exclamation mark. A wire across the icon should
// not bring the whole label forward. A wall filling the view should.
[numthreads(16, 8, 1)]
void CS_Track(uint index : SV_GroupIndex, uint3 id : SV_GroupThreadID) {
    uint vote = Candidates[index];
    if (index < kMarkers) previous[index] = first_markers ? 0.0 : Tracks[index];
    float scale = scale_of_ui();
    [loop] for (uint slot = 0; slot < kMarkers; ++slot) {
        if (index == 0) best = 0;
        if (index < uint(kBins)) bins[index] = 0;
        GroupMemoryBarrierWithGroupSync();
        InterlockedMax(best, vote);
        GroupMemoryBarrierWithGroupSync();
        uint winner = best;
        float2 centre = on_screen(winner);
        if (winner) {
            // Suppress duplicate votes at tile boundaries and overlapping masks.
            if (all(abs(on_screen(vote) - centre) < 96.0 * scale + 12.0)) vote = 0;
            float2 offset = (float2(id.xy) + 0.5) / float2(16,8);
            int2 at = int2(centre + (offset * float2(72,72) - float2(36,20)) * scale);
            at = clamp(at, 0, size - 1);
            if (Held[at] < 0.5) InterlockedAdd(bins[bin_of(Disp[at])], 1);
        }
        GroupMemoryBarrierWithGroupSync();
        if (index == 0) {
            float4 state = 0.0;
            if (winner) {
                uint total = 0, sum = 0;
                [loop] for (int b = 0; b < kBins; ++b) total += bins[b];
                float d = base_px;
                [loop] for (int k = 0; k < kBins && total >= 16; ++k) {
                    sum += bins[k];
                    if (sum * 5 >= total * 4) {
                        d = of_bin(k) + 0.5 * margin_px;
                        break;
                    }
                }
                d = clamp(d, -min(limit_px, 0.012 * size.x), limit_px);
                // Follow position instantly. Follow only depth over time,
                // matching by proximity even when the ranking interchanges.
                float nearest = size.y * 0.18;
                int match = -1;
                [unroll] for (int m = 0; m < 4; ++m) {
                    float dist = distance(previous[m].xy, centre);
                    if (previous[m].w > 0 && dist < nearest) {
                        nearest = dist;
                        match = m;
                    }
                }
                if (match >= 0) {
                    float was = previous[match].z;
                    previous[match].w = 0;
                    if (total < 16) d = was;
                    d = lerp(was, d, d > was ? settle_marker_near : settle_marker_far);
                }
                float2 edge = min(centre, size - centre) / size;
                float weight = smoothstep(0.04, 0.10, edge.x) * smoothstep(0.06, 0.13, edge.y);
                state = float4(centre, d, weight);
            }
            Tracks[slot] = state;
        }
        GroupMemoryBarrierWithGroupSync();
    }
}

// Mark only the strokes and their small glow. Moving a whole rectangle
// could take a subtitle, a crosshair or another label along for the ride.
StructuredBuffer<float4> Selected : register(t2);
[numthreads(8, 8, 1)]
void CS_Mask(uint3 id : SV_DispatchThreadID) {
    float4 track = Selected[id.z];
    if (track.w <= 0.0) return;
    float scale = scale_of_ui();
    int2 p = int2(track.xy) + int2(id.xy) - int2(ceil(float2(44,23) * scale)) - 5;
    if (any(p < 0) || any(p >= size) || Layer[p].a <= 0) return;
    float2 delta = abs(float2(p) - track.xy);
    if (delta.x > 44 * scale + 5 || p.y - track.y > 55 * scale + 5) return;
    float4 here = Alone.SampleLevel(Smooth, layer_place(p), 0);
    // The disk under the gold rim is almost opaque black. If left on the
    // HUD it appears as a dark spot several pixels away from the icon.
    if (length(delta) < 17 * scale + 2 && max(here.r, max(here.g, here.b)) < 0.075) {
        SightOut[p] = marker_id(id.z);
        return;
    }
    if (max(here.a, max(here.r, max(here.g, here.b))) > 0.075 && gold(here) == 0.0) return;
    float mark = 0.0;
    [unroll] for (int y = -2; y <= 2; ++y)
        [unroll] for (int x = -2; x <= 2; ++x)
            mark = max(mark, gold(Alone.SampleLevel(Smooth, layer_place(p + int2(x,y)), 0)));
    if (mark > 0.055) SightOut[p] = marker_id(id.z);
}

StructuredBuffer<float4> Markers : register(t4);
[numthreads(8, 8, 1)]
void CS_LayMarked(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float4 ink_layer = 0.0;
    [loop] for (uint i = 0; i < kMarkers; ++i) {
        float4 m = Markers[i];
        if (m.x == 0) break;
        if (m.w <= 0) continue;
        if (abs(p.y - m.y) > 56 * scale_of_ui() + 6) continue;
        float x = p.x - 0.5 * eye_sign * lerp(Chosen[0].x, m.z, m.w);
        if (abs(x - m.x) > 44 * scale_of_ui() + 7) continue;
        ink_layer += (1.0 - ink_layer.a) * layer_at(x, p.y, marker_id(i));
    }
    lay_over(p, ink_layer);
}
