// A still picture over a depth that is not still.
//
// A game that smooths its edges over time moves its camera by a fraction of a
// pixel in every picture. Its colour is the mean of them; its depth is the last one
// alone. Where a thin bar covers half a pixel, the depth is now the bar's, now the
// wall's behind it, under a colour that does not change: taken as it is, the pixel
// jumps from one plane to the other.
//
// An eye trembles too, without end, and what it sees stands still: it is the mean of
// what came back. So here. One change of plane is an event, and is followed at once.
// A pixel that keeps coming back to the same two planes, under the same colour, is at
// their edge. It belongs to the one that covers most of it: the one found there
// in most of the pictures of a whole tremble.
//
// Where the picture moves, its own colour tells which side of the edge a pixel is on
// (drawn_edge).
//
// No earlier picture is ever shown for this one: a plane is only kept where the
// depth of THIS picture has just found the other one of the pair.
#include "guide.hlsl"
cbuffer SteadyCB : register(b0) {
    int2 size;            // the depth
    int2 colour_size;
    int reversed;
    int first;            // nothing before this picture
    uint excluded;        // tiles whose depth is not the picture's
    int hdr;
};
Texture2D<float> Depth : register(t0);
Texture2D<float4> Colour : register(t1);
Texture2D<uint2> Before : register(t2);
RWTexture2D<float> DepthOut : register(u0);
RWTexture2D<uint2> After : register(u1);
Texture2D<uint> SidesBefore : register(t3);    // one bit to a picture: 1 = the nearer plane
RWTexture2D<uint> SidesAfter : register(u2);

static const float kSame = 0.015;      // of the nearness: one plane
static const uint kReturns = 3;        // changes of plane that make a tremble
static const uint kAbsent = 0xFFF;     // twelve pictures without it: it has gone
// Of the last eight pictures: the majority. Between the two, the choice made stands.
static const uint kJoins = 5, kLeaves = 3;
static const uint kNearHeld = 1u << 24;

bool same(float a, float b) { return abs(a - b) <= kSame * max(a, b); }

uint3 colour_at(int2 p) {
    p = clamp(p, 0, size - 1);
    int2 c = min(int2((p + 0.5) * float2(colour_size) / float2(size)), colour_size - 1);
    float3 rgb = Colour[c].rgb;
    return uint3(round((hdr ? scrgb_guide(rgb) : saturate(rgb)) * 255.0));
}

// The game's noise is under one code; a surface that moves changes the pixel or
// the ones beside it.
bool still(int2 p) {
    const int2 way[5] = {int2(0, 0), int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
    [unroll] for (int i = 0; i < 5; ++i) {
        int2 t = clamp(p + way[i], 0, size - 1);
        uint was = Before[t].y;
        int3 a = int3(colour_at(t)), b = int3(was & 255, (was >> 8) & 255, (was >> 16) & 255);
        if (any(abs(a - b) > 3 + int3(uint3(max(a, b)) / 20u))) return false;
    }
    return true;
}

// In a picture that moves, nothing from before says where an edge is. The colour of
// THIS picture does: the game has smoothed its tremble away. Between two planes,
// a pixel goes to the one whose colour is its own, and takes a depth this picture has
// there. Where the two sides look alike there is no line to follow, and no contour
// to see either: the depth stays as it is.
static const float kStep = 0.03;       // of the nearness: two planes
static const float kDrawn = 16.0;      // (4 codes)^2 between the colours of the two sides
static const float kAtTheEdge = 0.08;  // what a pixel beside the other side says of its own

float nearness(int2 p) {
    float hw = Depth[clamp(p, 0, size - 1)];
    return reversed ? hw : 1.0 - hw;
}

float drawn_edge(int2 p, float q) {
    float near = q, far = q;
    [unroll] for (int j = -1; j <= 1; ++j) [unroll] for (int i = -1; i <= 1; ++i) {
        float s = nearness(p + int2(i, j));
        near = max(near, s);
        far = min(far, s);
    }
    if (far <= 0.0 || near - far <= kStep * near) return q;
    float depths[49];
    bool sides[49];
    [unroll] for (int k = 0; k < 49; ++k) {
        depths[k] = nearness(p + int2(k % 7 - 3, k / 7 - 3));
        sides[k] = near - depths[k] < depths[k] - far;
    }
    // Of each side, what is well inside it counts most: the edge itself is a mixture.
    float3 near_colour = 0, far_colour = 0;
    float2 colours = 0, weights = 0, planes = 0;     // of the near side, of the far side
    [unroll] for (int y = -2; y <= 2; ++y) [unroll] for (int x = -2; x <= 2; ++x) {
        int n = (y + 3) * 7 + x + 3;
        bool side = sides[n];
        bool inside = sides[n - 1] == side && sides[n + 1] == side &&
                      sides[n - 7] == side && sides[n + 7] == side;
        float share = inside ? 1.0 : kAtTheEdge;
        float3 c = share * float3(colour_at(p + int2(x, y)));
        float w = 1.0 / (1.0 + x * x + y * y);
        if (side) {
            near_colour += c; colours.x += share; planes.x += w * depths[n]; weights.x += w;
        } else {
            far_colour += c; colours.y += share; planes.y += w * depths[n]; weights.y += w;
        }
    }
    if (min(weights.x, weights.y) <= 0.0) return q;
    near_colour /= colours.x;
    far_colour /= colours.y;
    float3 way = near_colour - far_colour;
    float drawn = dot(way, way);
    if (drawn < kDrawn) return q;
    bool belongs = dot(float3(colour_at(p)) - far_colour, way) > 0.5 * drawn;
    bool is_near = near - q < q - far;
    return belongs == is_near ? q : belongs ? planes.x / weights.x : planes.y / weights.y;
}

[numthreads(8, 8, 1)]
void CS_Steady(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float hw = Depth[p];
    uint3 c = colour_at(p);
    uint code = c.x | (c.y << 8) | (c.z << 16);
    uint2 tile = min(uint2(3, 2), uint2(p) * uint2(4, 3) / uint2(size));
    float q = reversed ? hw : 1.0 - hw;
    DepthOut[p] = hw;
    // 0 = nothing known of this pixel.
    After[p] = uint2(0, code);
    SidesAfter[p] = 0;
    if ((excluded & (1u << (tile.x + 4 * tile.y))) || !(q > 0.0 && q <= 1.0)) return;

    uint2 was = first ? 0 : Before[p];
    float near = f16tof32(was.x >> 16), far = f16tof32(was.x & 0xFFFF);
    uint sides = SidesBefore[p], held = was.y & kNearHeld;
    bool is_near = same(q, near), is_far = same(q, far);
    if (near <= 0.0 || !still(p)) {
        if (near > 0.0) {
            float edge = drawn_edge(p, q);
            if (edge != q) DepthOut[p] = reversed ? edge : 1.0 - edge;
        }
        near = far = q;
        sides = held = 0;
    } else if (same(near, far) && is_near) {
        near = far = q;
        sides = held = 0;
    } else if (!is_near && !is_far) {
        // A plane not known yet, with the last one seen: an event.
        float last = (sides & 1) ? near : far;
        near = max(last, q);
        far = min(last, q);
        sides = q > last ? 1 : 0xFFFE;
        held = 0;
    } else {
        uint now = is_near && (!is_far || abs(q - near) <= abs(q - far));
        sides = ((sides << 1) | now) & 0xFFFF;
        if (now) near = q; else far = q;
        if ((sides & kAbsent) == 0 || (sides & kAbsent) == kAbsent) {
            near = far = q;
            sides = held = 0;
        } else if (countbits((sides ^ (sides >> 1)) & 0x7FFF) >= kReturns) {
            uint share = countbits(sides & 0xFF);
            held = share >= kJoins ? kNearHeld : share <= kLeaves ? 0 : held;
            float plane = held ? near : far;
            DepthOut[p] = reversed ? plane : 1.0 - plane;
        } else {
            held = 0;
        }
    }
    After[p] = uint2((f32tof16(near) << 16) | f32tof16(far), code | held);
    SidesAfter[p] = sides;
}
