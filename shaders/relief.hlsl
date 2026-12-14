// From one picture and its true depth to two eyes.
//
// Conventions (those of SyLC): the disparity D is the distance between the two
// eyes' images of a point, in pixels, positive in front of the screen. The left
// eye (eye_sign +1) sees a point at x + D/2, the right eye (-1) at x - D/2.
cbuffer ReliefCB : register(b0) {
    int2 size;            // the picture, and each eye
    int2 depth_size;      // the depth may be smaller (upscalers)
    float relief_px;      // disparity of infinity, behind the screen
    float plane_q0;       // nearness of the screen plane, or its natural place
    float soft_px;        // in front of the screen: exact up to here ...
    float hard_px;        // ... then compressed, never beyond this
    float eye_sign;
    int reach;            // half width of the search along the row
    int reversed;
    int two_layers;
    float step_px;        // a step is at least this tall
    int matte_reach;      // a soft edge's half width, in pixels
    float own_from;       // the depth range of things held against the camera ...
    float own_scale;      // ... and 1 / its width; 0 = there is none
    float closer;         // what the player wants of the plane that follows
    float settle_near;    // shares of the way made in this picture: towards us ...
    float settle_far;     // ... and away
    int first;            // nothing before this picture to come from
};

// Every read below stays inside the picture by itself.
int in_row(int x) { return clamp(x, 0, size.x - 1); }

// ---- disparity --------------------------------------------------------------
Texture2D<float> HwDepth : register(t0);
RWTexture2D<float2> ClosedOut : register(u0);   // disparity, 1 = held by the player
StructuredBuffer<float> Plane : register(t1);   // nearness of the screen plane

// A perspective depth buffer holds a + b / z: with q = near / z, the true
// disparity of a point is affine in q. Neither the near nor the far plane has
// to be known, and nothing has to be made linear first.
bool held(int2 p) {
    float own = (HwDepth[clamp(p, 0, depth_size - 1)] - own_from) * own_scale;
    return own_scale > 0.0 && own >= 0.0 && own <= 1.0;
}

float nearness(int2 p) {
    float hw = HwDepth[clamp(p, 0, depth_size - 1)];
    // A weapon is drawn in a narrow range of its own, so as never to enter a wall.
    // Taken as it is, it would be glued to the player's eye, and flat.
    if (held(p)) hw = (hw - own_from) * own_scale;
    return saturate(reversed ? hw : 1.0 - hw);
}
float raw_disparity(int2 p) { return relief_px * (nearness(p) / Plane[0] - 1.0); }

// ---- where to put the screen ----------------------------------------------------
// A screen always at four metres suits a room. Against a wall nearly everything comes
// out of it, in a street nothing does, and all of it is far away and flat. It goes
// where the player looks: three quarters of what is seen, the middle counting most,
// are behind it, and what is in front stays comfortable.
RWStructuredBuffer<uint> Gauge : register(u0);      // what is seen, then all of it alike
RWStructuredBuffer<float> PlaneOut : register(u0);
StructuredBuffer<uint> Gauged : register(t0);

static const int kOctaves = 14, kPerOctave = 8, kNears = kOctaves * kPerOctave;
// Nearer than this many times the natural place: in the player's hands.
static const float kInHands = 6.0;
static const float kBehind = 0.75;          // of what is seen
static const float kComesOut = 0.65;        // at most, for all but a twentieth: D / relief
static const float kFarthest = 3.0, kNearest = 20.0;

float near_to_bin(float q) { return (log2(max(q, 1e-6)) + kOctaves) * kPerOctave; }
float bin_to_near(float b) { return exp2(b / kPerOctave - kOctaves); }

[numthreads(8, 8, 1)]
void CS_GaugeClear(uint3 id : SV_DispatchThreadID) {
    uint i = id.y * 8 + id.x;
    if (i < uint(2 * kNears)) Gauge[i] = 0;
}

// One pixel in sixteen is enough.
[numthreads(8, 8, 1)]
void CS_Gauge(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy) * 4;
    if (any(p >= depth_size) || held(p)) return;
    float2 from_middle = float2(p) / float2(depth_size) * 2.0 - 1.0;
    float far_from_it = dot(from_middle, from_middle);
    uint seen = far_from_it < 0.16 ? 4 : far_from_it < 0.5 ? 2 : 1;
    int bin = clamp(int(floor(near_to_bin(nearness(p)))), 0, kNears - 1);
    InterlockedAdd(Gauge[bin], seen);
    InterlockedAdd(Gauge[kNears + bin], 1);
}

// The nearness below which `share` of the first `bins` lie.
float nearer_than(int from, int bins, float share) {
    float all_of_them = 0.0, so_far = 0.0;
    [loop] for (int i = 0; i < bins; ++i) all_of_them += float(Gauged[from + i]);
    float wanted = share * all_of_them;
    [loop] for (int b = 0; b < bins; ++b) {
        float here = float(Gauged[from + b]);
        if (here > 0.0 && so_far + here >= wanted)
            return bin_to_near(b + saturate((wanted - so_far) / here));
        so_far += here;
    }
    return 0.0;
}

[numthreads(1, 1, 1)]
void CS_Aim(uint3 id : SV_DispatchThreadID) {
    // What is held near the eyes does not count, unless one sees little else: then it
    // is a wall.
    int hands = clamp(int(ceil(near_to_bin(kInHands * plane_q0))), 1, kNears);
    uint before = 0, all_of_them = 0;
    [loop] for (int i = 0; i < kNears; ++i) {
        all_of_them += Gauged[i];
        if (i < hands) before += Gauged[i];
    }
    int bins = before * 2 >= all_of_them ? hands : kNears;
    float q0 = max(nearer_than(0, bins, kBehind),
                   nearer_than(kNears, bins, 0.95) / (1.0 + kComesOut));
    q0 = clamp(q0 * closer, plane_q0 / kFarthest, min(plane_q0 * kNearest, 1.0));
    if (!first) {
        // As the eye judges distances: by ratios. A small change is not followed, or the
        // whole scene would never be still.
        float was = log2(PlaneOut[0]), way = log2(q0) - was;
        way = sign(way) * max(abs(way) - 0.1, 0.0);
        float delta = way * (way > 0.0 ? settle_near : settle_far);
        // exp2(log2(q)) can round differently on hardware. Leave the
        // previous convergence untouched inside the dead band.
        if (delta == 0.0) return;
        q0 = exp2(was + delta);
    }
    PlaneOut[0] = q0;
}

// A slit one or two pixels wide in a near surface: the depth looks through it, the
// colour is still the near surface's, for the most part. Taken as it is, it would
// be a scrap of the far side in the wrong colour, and spread into the openings.
// It is closed: it goes with what surrounds it.
[numthreads(8, 8, 1)]
void CS_Close(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= depth_size)) return;
    float d = raw_disparity(p), closed = d;
    [unroll] for (int i = 0; i < 2; ++i) {
        int2 axis = i ? int2(0, 1) : int2(1, 0);
        float b1 = raw_disparity(p - axis), a1 = raw_disparity(p + axis);
        float b2 = raw_disparity(p - 2 * axis), a2 = raw_disparity(p + 2 * axis);
        float shut = max(min(b1, a1), max(min(b1, a2), min(b2, a1)));
        if (shut - d > step_px) closed = max(closed, shut);
    }
    ClosedOut[p] = float2(closed, held(p) ? 1.0 : 0.0);
}

Texture2D<float2> Closed : register(t0);
RWTexture2D<float> DispOut : register(u0);
RWTexture2D<unorm float> HeldOut : register(u1);

float true_disparity(int2 p) { return Closed[clamp(p, 0, depth_size - 1)].x; }

// A surface seen at an angle changes disparity by the same amount from pixel to
// pixel (a plane is affine in q on the screen), and where two surfaces meet, by
// no more than the steeper of the two. Of four pixels in line, a step lies
// between the middle two when the change there goes beyond what the surface on
// either side was already doing, in the same direction. A floor or a wall,
// however steep, is never cut; a bar one pixel wide always is, since there and
// back are two directions.
bool is_step(float a, float b, float c, float d) {
    float way = c > b ? 1.0 : -1.0;
    float slope = max(0.0, max(way * (b - a), way * (d - c)));
    return abs(c - b) - slope > step_px;
}

// Between two depth pixels: along the surface, or on one side of the step.
float between(float a, float b, float c, float d, float t) {
    return is_step(a, b, c, d) ? (t < 0.5 ? b : c) : lerp(b, c, t);
}

float along_row(int2 p, float t) {
    return between(true_disparity(p + int2(-1, 0)), true_disparity(p),
                   true_disparity(p + int2(1, 0)), true_disparity(p + int2(2, 0)), t);
}

// Keep both projections of every surface inside the picture. The falloff
// depends on the local displacement, so surfaces on the screen stay put.
// Linear at the frame, quadratic at the join: |d| never decreases as a
// function of the input |d|, and a flat surface never folds back on itself.
float framed_disparity(float d, int x) {
    float edge = min(x, size.x - 1 - x);
    float band = max(1.25 * abs(d), min(.06 * size.x, 2.4 * abs(d)));
    if (edge >= band) return d;
    float t = edge / max(band, 1e-4);
    float u = max(0.0, t - .5);
    return d * (4.0 / 3.0) * (t - u*u);
}

[numthreads(8, 8, 1)]
void CS_Disparity(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float d;
    if (all(depth_size == size)) {
        d = true_disparity(p);
    } else {
        // A smaller depth repeated would turn every slope into stairs.
        float2 at = (p + 0.5) * float2(depth_size) / float2(size) - 0.5;
        int2 c = int2(floor(at));
        float2 t = at - c;
        d = between(along_row(c + int2(0, -1), t.x), along_row(c, t.x),
                    along_row(c + int2(0, 1), t.x), along_row(c + int2(0, 2), t.x), t.y);
    }
    // SyLC's comfort knee, on the side that can grow without bound: exact up
    // to soft_px, then approaching hard_px without ever reaching it.
    float span = hard_px - soft_px;
    if (d > soft_px)
        d = span > 1e-3 ? soft_px + (d - soft_px) / (1.0 + (d - soft_px) / span)
                        : soft_px;
    DispOut[p] = framed_disparity(d, p.x);
    int2 there = int2((p + 0.5) * float2(depth_size) / float2(size));
    HeldOut[p] = Closed[clamp(there, 0, depth_size - 1)].y;
}

// ---- steps and matte ----------------------------------------------------------
Texture2D<float> Disp : register(t0);
Texture2D<float4> Colour : register(t1);
RWTexture2D<unorm float4> NearOut : register(u0);   // near layer, its cover
RWTexture2D<unorm float4> OwnOut : register(u1);    // the pixel's own layer, background slope code
RWTexture2D<uint> InfoOut : register(u2);
RWTexture2D<float> LentOut : register(u3);          // see kLent

static const uint kStep = 1;       // a step lies between this pixel and the next
static const uint kNearEdge = 2;   // near side of a step: partly transparent
static const uint kFarEdge = 4;    // far side: carries some of the near colour
static const uint kLent = 8;       // the same, from a surface above or below: it
                                   // goes where that surface goes (its disparity)

static const int2 kRow = int2(1, 0), kColumn = int2(0, 1);

bool outside(int2 p) { return any(p < 0) || any(p >= size); }
float disp(int2 p) { return Disp[clamp(p, 0, size - 1)]; }

// Between p and the next pixel along `axis`.
bool step_after(int2 p, int2 axis) {
    int2 next = p + axis;
    if (outside(p) || outside(next)) return false;
    float b = disp(p), c = disp(next);
    return is_step(outside(p - axis) ? b : disp(p - axis), b, c,
                   outside(next + axis) ? c : disp(next + axis));
}
bool step_towards(int2 p, int2 way) {
    return any(way < 0) ? step_after(p + way, -way) : step_after(p, way);
}

// The nearest step along an axis: `way` leads across it, `k` pixels of this side
// lie between it and the pixel. way = 0 when there is none within reach.
void find_step(int2 p, int2 axis, out int2 way, out int k) {
    way = 0;
    k = 0;
    [loop] for (int i = 0; i < matte_reach && !any(way); ++i) {
        bool after = step_after(p + axis * i, axis);
        bool before = step_after(p - axis * (i + 1), axis);
        if (after && before)   // a thin bar: the taller side
            after = abs(disp(p + axis * (i + 1)) - disp(p + axis * i)) >=
                    abs(disp(p - axis * (i + 1)) - disp(p - axis * i));
        if (after || before) {
            way = after ? axis : -axis;
            k = i;
        }
    }
}

// Mean colour of a side, taken where the edge no longer mixes the two: from
// matte_reach pixels on, without crossing another step.
float3 side_colour(int2 p, int2 way) {
    float3 last = Colour[clamp(p, 0, size - 1)].rgb, sum = 0.0;
    float count = 0.0;
    [loop] for (int k = 1; k <= matte_reach + 2; ++k) {
        int2 to = p + way * k;
        if (outside(to) || step_towards(to - way, way)) break;
        last = Colour[to].rgb;
        if (k >= matte_reach) { sum += last; count += 1.0; }
    }
    return count > 0.0 ? sum / max(count, 1.0) : last;
}

// A single stroke still has good references on its two sides. Reserve
// the wider estimate for a cluster whose antialiased edges can overlap.
int opening_width(int2 p, int2 way) {
    float d = disp(p);
    [loop] for (int i = 1; i <= 4 * matte_reach; ++i) {
        if (disp(p - i * way) - d > 4 * matte_reach) return i;
        if (abs(disp(p - i * way) - d) > step_px) break;
    }
    return 0;
}

// Between fine strokes there may be no clean reference on this row. Take
// a trimmed mean around the opening, rejecting other surfaces and outliers.
float3 background_colour(int2 p, float3 fallback) {
    float d = disp(p);
    float3 sum = 0.0, lo = 1.0, hi = 0.0;
    float count = 0.0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 t = p + int2(i, j) * matte_reach;
            if ((i || j) && !outside(t) && abs(disp(t) - d) <= step_px) {
                float3 c = Colour[clamp(t, 0, size - 1)].rgb;
                sum += c;
                lo = min(lo, c);
                hi = max(hi, c);
                count += 1.0;
            }
        }
    }
    return count > 2.0 ? (sum - lo - hi) / max(count - 2.0, 1.0) : fallback;
}

// Measure the direction of lines entering a broad occlusion. Match two
// vertical strips of the background, once at the edge for both eyes. Ignore
// other surfaces and require a clear improvement over a horizontal copy.
float background_luma(int2 p, float d) {
    if (outside(p) || abs(disp(p) - d) > step_px) return -1.0;
    return dot(Colour[clamp(p, 0, size - 1)].rgb, float3(0.25, 0.5, 0.25));
}

float background_slope(int2 p, int dir) {
    float d = disp(p);
    int stride = clamp(int(round(size.x / 900.0)), 1, 4);
    int2 first = p + int2(dir * (matte_reach + 1), 0);
    int2 second = first + int2(6 * dir * stride, 0);
    if (outside(second)) return 0.0;

    // Nine candidate slopes (-4/6 .. 4/6). Slide the second strip by a
    // single tap per row, so each of the 17 + 25 samples is read only once.
    float2 cost[9];
    float window[9];
    [unroll] for (int i = 0; i < 9; ++i) {
        cost[i] = 0.0;
        window[i] = 0.0;
    }
    [loop] for (int row = -16; row <= 8; ++row) {
        [unroll] for (int s = 0; s < 8; ++s) window[s] = window[s + 1];
        window[8] = background_luma(second + int2(0, (row + 4) * stride), d);
        if (row < -8) continue;
        float a = background_luma(first + int2(0, row * stride), d);
        [unroll] for (int j = 0; j < 9; ++j) {
            if (a >= 0.0 && window[j] >= 0.0)
                cost[j] += float2(min(0.25, abs(window[j] - a)), 1);
        }
    }
    float best = 1.0, code = 0.0;
    [unroll] for (int k = 0; k < 9; ++k) {
        float error = cost[k].x / max(1.0, cost[k].y);
        if (cost[k].y >= 8.0 && error < best) {
            best = error;
            code = (k + 1.0) / 255.0;
        }
    }
    float straight = cost[4].x / max(1.0, cost[4].y);
    if (cost[4].y < 8.0) return 0.0;
    if (best + 0.004 < 0.6 * straight) return code;
    // On a uniform patch, a reflection can pull in a line from beyond
    // the measured region. Continue horizontally instead.
    return straight < 0.025 ? 5.0 / 255.0 : 0.0;
}

// The pixels next to a contour mix both sides: picture = cover * near +
// (1 - cover) * far. Both parts are told apart here, so that each can move with
// its own layer (SyLC's two layers, with a true depth to say where).
//
// A game that smooths its edges over time spreads them over three or four pixels,
// and takes its depth up to half a pixel away from there: the pixel next to the
// contour may well belong to the other side for the most part.
[numthreads(8, 8, 1)]
void CS_Matte(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float3 c = Colour[p].rgb;
    uint info = step_after(p, kRow) ? kStep : 0;
    float4 near_layer = float4(c, 1.0);
    float3 own_layer = c;
    float lent = 0.0;

    int2 way = 0;
    int k = 0;
    if (two_layers) {
        int2 column_way;
        int column_k;
        find_step(p, kRow, way, k);
        find_step(p, kColumn, column_way, column_k);
        // Only the far side is read along a column. The near one keeps what it has
        // of the far colour: above and below it nothing moves away, and to take
        // that back would make it a row thicker.
        int2 at = p + column_way * column_k;
        if (any(column_way) && disp(at) < disp(at + column_way)) {
            // An edge closer to the horizontal is sharp along the column.
            bool level = !any(way) || (step_towards(at + 2 * kRow, column_way) &&
                                       step_towards(at - 2 * kRow, column_way));
            if (level) { way = column_way; k = column_k; }
        }
    }
    if (any(way)) {
        bool along_row = way.y == 0;
        int2 own = p + way * k, other = own + way;
        bool is_near = disp(own) > disp(other);
        float3 own_ref = side_colour(own, -way);
        float3 other_ref = side_colour(other, way);
        float3 near_ref = is_near ? own_ref : other_ref;
        float3 far_ref = is_near ? other_ref : own_ref;
        int opening = 0;
        [branch] if (disp(other) - disp(own) > 4 * matte_reach)
            opening = opening_width(own, way);
        [branch] if (opening > 0) {
            int2 mid = own - way * ((opening - 1) >> 1);
            float3 centre = Colour[clamp(mid, 0, size - 1)].rgb;
            float3 estimate = background_colour(p, centre);
            // In a wider opening the middle also gives a direct, local
            // observation away from the soft sides of both strokes.
            float confidence = 1.0 - smoothstep(0.20, 0.35, length(centre - estimate));
            far_ref = lerp(estimate, centre, confidence * smoothstep(2.0, 5.0, opening) / 3.0);
        }

        float3 contrast = near_ref - far_ref;
        float energy = dot(contrast, contrast);
        // The other side's share can only fade with the distance to it: what does
        // not is this side's own texture.
        float share = 1.0, cover = 0.0;
        [loop] for (int i = 0; i <= k; ++i) {
            float3 at = Colour[clamp(own - way * i, 0, size - 1)].rgb;
            cover = saturate(dot(at - far_ref, contrast) / max(energy, 1.5e-5));
            share = min(share, is_near ? 1.0 - cover : cover);
        }
        // Alike colours say nothing, and nothing shows either: 10..30 codes.
        float trust = smoothstep(0.039, 0.118, sqrt(energy));
        float allow = trust * (1.0 - smoothstep(1.0, float(matte_reach), k + 0.5));
        share *= allow;
        // What the other side lent is taken back. What is left is the pixel's
        // own texture, but also the other side's, in proportion to its cover:
        // that part fades with it.
        float a = is_near ? 1.0 - share : share;
        float3 grain = c - far_ref - cover * contrast;
        own_layer = (is_near ? near_ref : far_ref) + (cover - a) * contrast +
                    grain * saturate(1.0 - 2.0 * share);
        if (is_near) {
            near_layer = float4(own_layer, a);
            info |= kNearEdge;
        } else {
            if (opening > 0) own_layer = far_ref;
            near_layer = float4(near_ref, a);
            info |= along_row ? kFarEdge : kLent;
            if (!along_row) lent = disp(other);
        }
    }
    NearOut[p] = near_layer;
    float slope = 0.0;
    [branch] if ((info & kFarEdge) && k == 0 &&
        disp(p + way) - disp(p) > 4 * matte_reach &&
        disp(p + 3 * matte_reach * way) - disp(p) > 4 * matte_reach)
        slope = background_slope(p, -way.x);
    OwnOut[p] = float4(own_layer, slope);
    InfoOut[p] = info;
    LentOut[p] = lent;
}

// ---- one eye --------------------------------------------------------------------
Texture2D<uint> Info : register(t1);
Texture2D<float4> Near : register(t2);
Texture2D<float4> Own : register(t3);
Texture2D<float> Lent : register(t4);
RWTexture2D<unorm float4> EyeOut : register(u0);   // a = 1 - share of invention

static const float kNone = -1e9;

// How much of the near layer is left `k` pixels outwards from its edge pixel
// `n`: its own cover first, then what the far pixels carry of it.
float cover_outwards(int n, int dir, int k, int y) {
    int x = n + dir * k;
    if (x < 0 || x >= size.x || k > matte_reach) return 0.0;
    uint info = Info[int2(x, y)];
    float a = Near[int2(x, y)].a;
    if (k == 0) return (info & kNearEdge) ? a : 1.0;
    return (info & kFarEdge) ? a : 0.0;
}

// Follow a measured line into a large opening. Both vertical taps must
// belong to the background, even where the foreground curves across it.
float3 extend_background(int2 p, int dir, float along, float slope, float3 fallback) {
    float d = disp(p);
    [loop] for (int i = 3; i <= 4 * reach; i *= 2) {
        float y = p.y + slope * (along + i);
        int2 t = int2(p.x + dir * i, int(floor(y)));
        if (outside(t) || outside(t + kColumn)) break;
        if (abs(disp(t) - d) <= step_px && abs(disp(t + kColumn) - d) <= step_px &&
            abs(disp(t - dir * matte_reach * kRow) - d) <= step_px)
            return lerp(Own[t].rgb, Own[t + kColumn].rgb, frac(y));
    }
    return fallback;
}

// Continue a surface past its last pixel n (dir leads into it). Keep the
// texture of the original reflection for short gaps.
float3 reflected(int n, int dir, float along, int y) {
    int run = 0, wanted = min(int(ceil(along)), 2 * reach);
    bool whole = true;
    [loop] for (; run < wanted && whole; ++run) {
        int gap = dir > 0 ? n + run : n - run - 1;
        whole = gap >= 0 && gap < size.x - 1 && (Info[int2(in_row(gap), y)] & kStep) == 0;
    }
    if (!whole) --run;
    float at = 0.0;
    if (run > 0) {
        at = fmod(along, 2.0 * run);
        if (at > run) at = 2.0 * run - at;
    }
    at = n + dir * at;
    int m = int(floor(at));
    return lerp(Own[int2(in_row(m), y)].rgb, Own[int2(in_row(m + 1), y)].rgb,
                saturate(at - m));
}

float3 beyond(int n, int dir, float along, int y) {
    float3 c = reflected(n, dir, along, y);
    int2 p = int2(n, y);
    float code = Own[p].a;
    [branch] if (code > 0.0) {
        float slope = (round(255.0 * code) - 5.0) / 6.0;
        float3 extension = extend_background(p, dir, along, slope, c);
        c = lerp(c, extension, smoothstep(0.5, 3.0, along));
    }
    return c;
}

[numthreads(8, 8, 1)]
void CS_Eye(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    const float x = float(p.x), half_eye = 0.5 * eye_sign;

    // The nearest solid surface, the nearest see-through edge, and the hidden
    // surfaces' last seen pixels on the left (x) and on the right (y), in case
    // nothing is here.
    float solid_d = kNone, solid_u = 0.0, edge_d = kNone, edge_a = 0.0;
    int solid_j = 0;
    float3 edge_c = 0.0;
    // What surfaces above or below left in this row.
    float lent_d = kNone, lent_a = 0.0;
    float3 lent_c = 0.0;
    float2 gap = 1e9;
    int2 gap_px = p.x;

    const int first = max(p.x - reach, 0), last = min(p.x + reach, size.x - 2);
    float d0 = Disp[int2(first, p.y)];
    uint i0 = Info[int2(first, p.y)];
    // The first and last column now project onto themselves. Only an
    // occlusion *inside* the picture can request background reconstruction.
    [loop] for (int j = first; j <= last; ++j) {
        float d1 = Disp[int2(j + 1, p.y)];
        uint i1 = Info[int2(j + 1, p.y)];
        float x0 = j + half_eye * d0, x1 = j + 1 + half_eye * d1;
        if (i0 & kLent) {
            float d = Lent[int2(j, p.y)];
            float weight = saturate(1.0 - abs(x - (j + half_eye * d)));
            if (weight > 0.0) {
                float4 layer = Near[int2(j, p.y)];
                lent_a += layer.a * weight;
                lent_c += layer.rgb * layer.a * weight;
                lent_d = max(lent_d, d);
            }
        }
        if ((i0 & kStep) == 0) {
            // One surface from a pixel to the next. Seen from behind (x1 <= x0)
            // it is not seen at all.
            if (x0 <= x && x <= x1 && x1 > x0) {
                float u = (x - x0) / (x1 - x0), d = lerp(d0, d1, u);
                float a0 = (i0 & kNearEdge) ? Near[int2(j, p.y)].a : 1.0;
                float a1 = (i1 & kNearEdge) ? Near[int2(j + 1, p.y)].a : 1.0;
                float a = lerp(a0, a1, u);
                if (a >= 0.999) {
                    if (d > solid_d) { solid_d = d; solid_j = j; solid_u = u; }
                } else if (d > edge_d) {
                    edge_d = d;
                    edge_a = a;
                    edge_c = lerp(Near[int2(j, p.y)].rgb * a0,
                                  Near[int2(j + 1, p.y)].rgb * a1, u) / max(a, 1e-3);
                }
            }
        } else {
            bool near_left = d0 > d1;
            int n = near_left ? j : j + 1, f = near_left ? j + 1 : j;
            int dir = near_left ? 1 : -1;            // from near to far
            float dn = near_left ? d0 : d1, df = near_left ? d1 : d0;
            // The near side goes on a little beyond its last pixel's centre.
            float o = (x - (n + half_eye * dn)) * dir;
            if (two_layers) {
                if (o >= 0.0 && o < matte_reach + 1 && dn > edge_d) {
                    int k = int(o);
                    float a0 = cover_outwards(n, dir, k, p.y);
                    float a1 = cover_outwards(n, dir, k + 1, p.y);
                    float a = lerp(a0, a1, o - k);
                    if (a > 0.004) {
                        float3 c0 = Near[int2(in_row(n + dir * k), p.y)].rgb;
                        float3 c1 = Near[int2(in_row(n + dir * (k + 1)), p.y)].rgb;
                        edge_d = dn;
                        edge_a = a;
                        edge_c = lerp(c0 * a0, c1 * a1, o - k) / max(a, 1e-3);
                    }
                }
            } else if (o >= 0.0 && o <= 0.5 && dn > solid_d) {
                solid_d = dn; solid_j = n; solid_u = 0.0;
            }
            // The far side: half a pixel seen, then hidden until now.
            o = ((f + half_eye * df) - x) * dir;
            if (o >= 0.0 && o <= 0.5) {
                if (df > solid_d) { solid_d = df; solid_j = f; solid_u = 0.0; }
            } else if (o > 0.5) {
                if (dir > 0 && o < gap.y) { gap.y = o; gap_px.y = f; }
                if (dir < 0 && o < gap.x) { gap.x = o; gap_px.x = f; }
            }
        }
        d0 = d1;
        i0 = i1;
    }
    float3 colour;
    float invented = 0.0;
    if (solid_d > kNone) {
        colour = lerp(Own[int2(solid_j, p.y)].rgb,
                      Own[int2(in_row(solid_j + 1), p.y)].rgb, solid_u);
    } else {
        // Nothing the game drew is here: the near layer moved away from what it
        // hid. An eye sees that opening on one known side, next to a surface
        // that goes on underneath. When the surface on the other side is the
        // same one, the two ends are joined.
        invented = 1.0;
        bool2 known = gap < 1e8;
        bool from_left = eye_sign > 0.0 ? known.x : !known.y;
        float3 left = known.x ? beyond(gap_px.x, -1, gap.x, p.y) : 0.0;
        float3 right = known.y ? beyond(gap_px.y, 1, gap.y, p.y) : 0.0;
        colour = from_left ? left : right;
        if (all(known)) {
            float between = abs(Disp[int2(gap_px.x, p.y)] - Disp[int2(gap_px.y, p.y)]);
            float same = 1.0 - smoothstep(1.0, 3.0, between);
            float t = smoothstep(0.0, 1.0, gap.x / (gap.x + gap.y));
            colour = lerp(colour, lerp(left, right, t), same);
        } else if (!any(known)) {
            colour = Own[p].rgb;
        }
    }
    lent_c /= max(lent_a, 1e-3);
    lent_a = saturate(lent_a);
    if (lent_d > solid_d && lent_d <= edge_d) colour = lerp(colour, lent_c, lent_a);
    if (edge_d > solid_d) {
        colour = lerp(colour, edge_c, edge_a);
        invented *= 1.0 - edge_a;
    }
    if (lent_d > solid_d && lent_d > edge_d) colour = lerp(colour, lent_c, lent_a);
    // A soft edge from an adjacent row is real coverage too. In particular
    // the repair pass must not overwrite it as an empty disocclusion.
    if (lent_d > solid_d) invented *= 1.0 - lent_a;
    EyeOut[p] = float4(colour, 1.0 - invented);
}

// ---- for comparison only: SyLC's three fixed-point iterations ------------------
[numthreads(8, 8, 1)]
void CS_EyeFixedPoint(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float x = float(p.x);
    [unroll] for (int k = 0; k < 3; ++k) {
        int f = in_row(int(floor(x)));
        float d = lerp(Disp[int2(f, p.y)], Disp[int2(in_row(f + 1), p.y)],
                       saturate(x - f));
        x = clamp(p.x - 0.5 * eye_sign * d, 0.0, size.x - 1.0);
    }
    int g = in_row(int(floor(x)));
    EyeOut[p] = float4(lerp(Own[int2(g, p.y)].rgb, Own[int2(in_row(g + 1), p.y)].rgb,
                            saturate(x - g)), 1.0);
}
