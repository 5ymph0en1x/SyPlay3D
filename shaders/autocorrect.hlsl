// AutoCorrect operates on the uncomposited pair. Never move a surface or
// paint through a visible pixel. The alpha of each eye is source coverage.
cbuffer RepairCB : register(b0) {
    int2 size;
    int2 depth_size;
    int2 grid;
    int pitch;
    uint mask_present;
    uint slot;
    uint available;
    uint review;
    uint columns;
    uint has_flow;
    uint3 padding;
    uint4 jobs[16]; // tile, four packed (radius, gain) choices, unused, unused
}
Texture2D<float4> Whole : register(t0);
Texture2D<float> Depth : register(t1);
Texture2D<float> Disp : register(t2);
Texture2D<float4> Mask : register(t3);
Texture2D<float4> Left : register(t4);
Texture2D<float4> Right : register(t5);

float4 eye(int2 p, bool right) {
    p = clamp(p, 0, size - 1);
    return right ? Right[p] : Left[p];
}

uint pack(float4 c) {
    uint4 u = uint4(round(saturate(c) * 255));
    return u.x | (u.y << 8) | (u.z << 16) | (u.w << 24);
}
float4 unpack(uint u) {
    return float4(u & 255, (u >> 8) & 255, (u >> 16) & 255, u >> 24) / 255.0;
}
float distance_rgb(float3 a, float3 b) {
    float3 d = abs(a - b);
    return max(d.x, max(d.y, d.z));
}

// References and candidates have disjoint support. A diagonal stencil
// supplies the held-out prediction. Each candidate uses axial taps only.
// Require a consistent background, and never reach across a real contour.
bool support(int2 p, bool right, int2 u, int2 v, out float3 mean) {
    float4 a = eye(p - u, right), b = eye(p + u, right);
    float4 c = eye(p - v, right), d = eye(p + v, right);
    mean = (a.rgb + b.rgb + c.rgb + d.rgb) * 0.25;
    float3 span = max(max(a.rgb, b.rgb), max(c.rgb, d.rgb)) -
                  min(min(a.rgb, b.rgb), min(c.rgb, d.rgb));
    if (mask_present && (Mask[p-u].a || Mask[p+u].a || Mask[p-v].a || Mask[p+v].a))
        return false;
    return max(max(a.a,b.a),max(c.a,d.a)) == 0 && all(span <= 0.09);
}

bool continuous(int2 p, int2 axis, bool right, float3 c) {
    return distance_rgb(eye(p - axis, right).rgb, c) < 0.06 &&
           distance_rgb(eye(p + axis, right).rgb, c) < 0.06 &&
           (distance_rgb(eye(p - 2*axis, right).rgb, c) < 0.06 ||
            distance_rgb(eye(p + 2*axis, right).rgb, c) < 0.06);
}

struct Probe {
    float3 reference;
    float3 narrow;
    float3 wide;
    uint kind;
};
bool probe(int2 p, bool right, float4 pixel, out Probe r) {
    r = (Probe)0;
    if (pixel.a != 0 || any(p < 3) || any(p >= size - 3)) return false;
    if (mask_present && Mask[p].a > 0) return false;
    if (!support(p, right, int2(2,2), int2(2,-2), r.reference)) return false;
    if (distance_rgb(pixel.rgb, r.reference) < 0.10) return false;
    // A real stroke crossing the neighbourhood has no reason to vanish.
    if (continuous(p, int2(1,0), right, pixel.rgb) ||
        continuous(p, int2(0,1), right, pixel.rgb)) return false;
    bool one = support(p, right, int2(1,0), int2(0,1), r.narrow);
    bool three = support(p, right, int2(3,0), int2(0,3), r.wide);
    if (!one && !three) return false;
    if (!one) r.narrow = pixel.rgb;
    if (!three) r.wide = pixel.rgb;
    r.kind = (Disp[p] > 0 ? 2u : 0u) +
             (dot(pixel.rgb - r.reference, float3(0.25,0.5,0.25)) > 0 ? 1u : 0u);
    return true;
}

// One 16-byte sample per grid cell per original. The snapshots are
// unmodified even while a trial is displayed. The CPU sees scores only.
RWStructuredBuffer<uint4> History : register(u0);
RWTexture2D<uint4> Scores : register(u1);
RWTexture2D<uint4> Targets : register(u2);
groupshared uint4 sums[5];
groupshared uint4 tracks[4];
Texture2D<int2> Forward : register(t7);
Texture2D<int2> Backward : register(t8);
RWTexture2D<float4> PreviousLuma : register(u1);
RWTexture2D<float4> CurrentLuma : register(u2);

uint address(int2 p, uint n) {
    return (n * grid.y + p.y) * grid.x + p.x;
}

// NVOF runs on exactly the pair used for the inspection. Pad the last
// 4x4 block by replication, never by reading beyond the history ring.
int2 source_pixel(int2 cell) { return min(cell * pitch + (pitch >> 1), size - 1); }
uint4 previous_cell(int2 cell) { return History[address(cell, (slot + 15) & 15)]; }
[numthreads(8,8,1)]
void MotionInputs(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy >= uint2((grid + 3) & ~3))) return;
    int2 cell = min(int2(tid.xy), grid - 1);
    float3 weights = float3(.2126,.7152,.0722);
    PreviousLuma[tid.xy] = float4(dot(unpack(previous_cell(cell).x).rgb, weights).xxx, 1);
    CurrentLuma[tid.xy] = float4(dot(Whole[source_pixel(cell)].rgb, weights).xxx, 1);
}

// Use a correspondence only when geometry, source colour and the round
// trip agree. Vectors are S10.5 in grid cells, not in full-size pixels.
bool correspondence(int2 cell, uint4 current, out int2 origin) {
    origin = cell;
    float2 back = float2(Backward[cell >> 2]) / 32.0;
    if (any(abs(back) > 24) || (current.x >> 24)) return false;
    origin = cell + int2(round(back));
    if (any(origin < 0) || any(origin >= grid)) return false;
    float2 cycle = back + float2(Forward[origin >> 2]) / 32.0;
    if (dot(cycle, cycle) > 1.0) return false;
    uint4 old = previous_cell(origin);
    if ((old.x >> 24) || distance_rgb(unpack(old.x).rgb, unpack(current.x).rgb) > 0.10 ||
        abs(f16tof32(old.y >> 16) - f16tof32(current.y >> 16)) > 1.5 ||
        abs(f16tof32(old.y & 65535) - f16tof32(current.y & 65535)) > 0.001)
        return false;
    if (all(origin == cell)) return true;
    // Disallow a transfer on a textureless patch or a chance colour match.
    float contrast = 0, error = 0;
    [unroll] for (int i = 0; i < 4; ++i) {
        int2 d = int2((i == 0) - (i == 1), (i == 2) - (i == 3));
        int2 a = origin + d, b = cell + d;
        if (any(a < 0) || any(a >= grid) || any(b < 0) || any(b >= grid)) return false;
        uint pixel = previous_cell(a).x;
        if ((pixel >> 24) || (mask_present && Mask[source_pixel(b)].a)) return false;
        float3 rgb = unpack(pixel).rgb;
        contrast = max(contrast, distance_rgb(rgb, unpack(old.x).rgb));
        error += distance_rgb(rgb, Whole[source_pixel(b)].rgb);
    }
    return contrast >= 0.04 && error <= 0.4;
}

uint packed_position(int2 cell) {
    // At most 128 probes per tile. Coordinate sums each fit in 16 bits.
    return uint(cell.x) | (uint(cell.y) << 16);
}

void measure(int2 p, int2 cell, bool right, uint4 current, float4 c, out uint2 result) {
    result = 0;
    Probe r;
    bool centre = probe(p, right, c, r);
    if (!centre) {
        // A single centre tap can miss a thin streak entirely. In uncovered
        // regions sample a small cross, or a denser square after a report.
        if (pitch < 3) return;
        int radius = review ? 2 : 1;
        int step = max(1, (pitch - 1) >> (review ? 2 : 1));
        bool found = false;
        [loop] for (int y = -radius; y <= radius && !found; ++y) {
            [loop] for (int x = -radius; x <= radius; ++x) {
                if ((!x && !y) || (!review && x && y)) continue;
                int2 q = p + int2(x,y) * step;
                if (any(q < cell * pitch) || any(q >= (cell + 1) * pitch)) continue;
                c = eye(q, right);
                if (probe(q, right, c, r)) { p = q; found = true; break; }
            }
        }
        if (!found) return;
    }

    // A moving camera must not leave a trail. Only compare matching
    // geometry, original colour and opposite eye. A recently uncovered
    // background can veto a spatial estimate that erases a true detail.
    uint k = r.kind;
    int2 origin = cell;
    bool stationary = true;
    InterlockedAdd(tracks[k].x, packed_position(cell));
    [branch] if (has_flow) {
        bool valid = correspondence(cell, current, origin);
        stationary = valid && all(origin == cell);
        if (valid) {
            int2 d = origin - cell;
            InterlockedAdd(tracks[k].y, 1);
            InterlockedAdd(tracks[k].z, packed_position(origin));
            InterlockedAdd(tracks[k].w, uint(dot(d,d)));
        }
    }
    float3 ref = r.reference;
    float3 stable = 0;
    uint agree = 0;
    uint past = centre && stationary ? min(available, review ? 15u : 4u) : 0;
    [loop] for (uint i = 1; i <= past; ++i) {
        uint4 old = History[address(cell, (slot + 16 - i) & 15)];
        if ((old.x >> 24) || distance_rgb(unpack(old.x).rgb, unpack(current.x).rgb) > 0.04 ||
            abs(f16tof32(old.y >> 16) - Disp[p]) > 0.75 ||
            abs(f16tof32(old.y & 65535) - f16tof32(current.y & 65535)) > 0.0005)
            break;
        float3 opposite = unpack(right ? old.z : old.w).rgb;
        if (distance_rgb(opposite, unpack(right ? current.z : current.w).rgb) > 0.05) break;
        float4 prior = unpack(right ? old.w : old.z);
        if (agree && distance_rgb(stable, prior.rgb) > 0.04) break;
        stable = prior.rgb;
        ++agree;
    }
    if (agree >= 2 && distance_rgb(stable, c.rgb) > 0.10) {
        InterlockedAdd(sums[4].z, 1);
        ref = stable;
    }
    InterlockedAdd(sums[k].x, 1);
    InterlockedAdd(sums[k].y, uint(round(255 * distance_rgb(c.rgb, ref))));
    InterlockedAdd(sums[k].z, uint(round(255 * distance_rgb(r.narrow, ref))));
    InterlockedAdd(sums[k].w, uint(round(255 * distance_rgb(r.wide, ref))));
    result = uint2(uint(p.x) | (uint(p.y) << 16), pack(float4(ref,0)) | ((k+1) << 24));
}

[numthreads(8,8,1)]
void Inspect(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    if (lane < 5) sums[lane] = 0;
    if (lane < 4) tracks[lane] = 0;
    GroupMemoryBarrierWithGroupSync();
    int2 cell = int2(tid.xy);
    if (all(cell < grid)) {
        int2 p = source_pixel(cell);
        int2 z = clamp(int2((p + 0.5) * float2(depth_size) / size), 0, depth_size - 1);
        float4 left = Left[p], right = Right[p];
        float mask = mask_present ? Mask[p].a : 0;
        uint4 cur = uint4(pack(float4(Whole[p].rgb, mask)),
                          f32tof16(Depth[z]) | (f32tof16(Disp[p]) << 16),
                          pack(left), pack(right));
        History[address(cell,slot)] = cur;
        InterlockedAdd(sums[4].x, 1);
        [branch] if (available) {
            uint4 old = History[address(cell, (slot + 15) & 15)];
            float change = distance_rgb(unpack(old.x).rgb, unpack(cur.x).rgb);
            if (change > 0.2) InterlockedAdd(sums[4].y, 1);
            if (change < 0.04 && abs(f16tof32(old.y >> 16) - Disp[p]) > 4)
                InterlockedAdd(sums[4].w, 1);
        }
        uint4 checks = 0;
        [branch] if (left.a == 0) measure(p, cell, false, cur, left, checks.xy);
        [branch] if (right.a == 0) measure(p, cell, true, cur, right, checks.zw);
        Targets[cell] = checks;
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane < 5) Scores[uint2(group.x * 10 + lane, group.y)] = sums[lane];
    if (lane == 5) Scores[uint2(group.x * 10 + 5, group.y)] = 0;
    if (lane < 4) Scores[uint2(group.x * 10 + 6 + lane, group.y)] = tracks[lane];
}

// Verify the pixels actually written, including blending, rounding and
// vetoed proposals. The references come from before the trial.
Texture2D<uint4> Checks : register(t6);
groupshared uint residual[4];
void verify_sample(uint2 sample_point, bool right) {
    uint code = sample_point.y >> 24;
    if (code == 0) return;
    int2 p = int2(sample_point.x & 65535, sample_point.x >> 16);
    float error = distance_rgb(eye(p, right).rgb, unpack(sample_point.y).rgb);
    InterlockedAdd(residual[code-1], uint(round(255 * error)));
}
[numthreads(8,8,1)]
void Verify(uint3 t : SV_DispatchThreadID, uint lane : SV_GroupIndex) {
    uint tile = jobs[t.z].x;
    uint2 group = uint2(tile % columns, tile / columns);
    uint2 cell = group * 8 + t.xy;
    if (lane < 4) residual[lane] = 0;
    GroupMemoryBarrierWithGroupSync();
    if (all(cell < uint2(grid))) {
        uint4 pair = Checks[cell];
        verify_sample(pair.xy, false);
        verify_sample(pair.zw, true);
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane == 0)
        Scores[uint2(group.x * 10 + 5,group.y)] =
            uint4(residual[0],residual[1],residual[2],residual[3]);
}

// Record patches before writing either eye. Reading neighbouring texels
// while modifying the same UAV would make the result depend on group order.
RWTexture2D<uint2> Patch : register(u0);
Texture2D<uint2> Pending : register(t0);
RWTexture2D<unorm float4> LeftOut : register(u0);
RWTexture2D<unorm float4> RightOut : register(u1);

int2 target(uint3 t) {
    uint tile = jobs[t.z].x;
    return int2(tile % columns, tile / columns) * (8 * pitch) + int2(t.xy);
}
int2 scratch(uint3 t) {
    return int2(t.x, t.y + t.z * 8 * pitch);
}
uint correct(int2 p, bool right, uint choices) {
    float4 c = eye(p, right);
    Probe r;
    if (!probe(p, right, c, r)) return 0;
    uint mode = (choices >> (8 * r.kind)) & 255;
    if (!mode) return 0;
    float3 candidate = (mode & 15) == 1 ? r.narrow : r.wide;
    if (distance_rgb(candidate, r.reference) >= 0.7 * distance_rgb(c.rgb, r.reference)) return 0;
    // The top byte is a write flag. The invented pixel retains zero coverage.
    return pack(float4(lerp(c.rgb, candidate, (mode >> 4) * 0.25), 1));
}
[numthreads(8,8,1)]
void Prepare(uint3 t : SV_DispatchThreadID) {
    int2 p = target(t);
    if (any(p >= size)) return;
    uint choices = jobs[t.z].y;
    Patch[scratch(t)] = uint2(correct(p, false, choices), correct(p, true, choices));
}
[numthreads(8,8,1)]
void Apply(uint3 t : SV_DispatchThreadID) {
    int2 p = target(t);
    if (any(p >= size)) return;
    uint2 c = Pending[scratch(t)];
    if (c.x) LeftOut[p] = float4(unpack(c.x).rgb, 0);
    if (c.y) RightOut[p] = float4(unpack(c.y).rgb, 0);
}
