// The test game: a scene computed ray by ray, seen by a real camera that can
// be moved sideways. It gives what a game gives (colour and depth) and what no
// game gives: the two true eyes, to judge the relief against.
//
// x to the right, y down, z forward. Lengths in metres.
cbuffer SceneCB : register(b0) {
    float2 size;          // pixels
    float focal;          // image widths
    float near_plane;
    float eye_offset;     // camera's x
    float screen_depth;   // z that keeps its place in every eye
    float time;
    int reversed;
    int hud;
    int weapon;           // an object held against the camera
    int only_floor;       // the fleeing floor alone, for the step test
    float spread;         // width of a pixel's colour, in pixels
    float2 jitter;        // where in the pixel the depth is taken, from its centre
    float2 pad;
};

float4 VS(uint id : SV_VertexID) : SV_Position {
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? -3.0 : 1.0, 0.0, 1.0);
}

static const float kFar = 1e9;

struct Hit { float z; float3 colour; };

void keep(inout Hit h, float z, float3 colour) {
    if (z > 0.0 && z < h.z) { h.z = z; h.colour = colour; }
}

float wave(float a) { return 0.5 + 0.5 * sin(a); }

float3 brick(float2 p, float3 a, float3 b) {
    float m = wave(p.x * 9.0 + 2.0 * sin(p.y * 3.1)) * wave(p.y * 7.0 + p.x);
    return lerp(a, b, m);
}

void sphere(inout Hit h, float3 o, float3 d, float3 c, float r, float3 a,
            float3 b) {
    float3 oc = o - c;
    float k = dot(d, d), m = dot(oc, d), q = dot(oc, oc) - r * r;
    float disc = m * m - k * q;
    if (disc <= 0.0) return;
    float z = (-m - sqrt(disc)) / k;
    float3 n = (o + d * z - c) / r;
    float light = 0.35 + 0.65 * saturate(dot(n, normalize(float3(-0.5, -0.8, -0.6))));
    keep(h, z, light * brick(float2(atan2(n.x, -n.z) * 1.5, n.y * 2.5), a, b));
}

void box(inout Hit h, float3 o, float3 d, float3 lo, float3 hi, float3 a,
         float3 b) {
    float3 inv = 1.0 / (abs(d) < 1e-7 ? 1e-7 : d);
    float3 t0 = (lo - o) * inv, t1 = (hi - o) * inv;
    float3 enter = min(t0, t1), leave = max(t0, t1);
    float z = max(enter.x, max(enter.y, enter.z));
    if (z >= min(leave.x, min(leave.y, leave.z))) return;
    float3 p = o + d * z;
    float light = z == enter.z ? 1.0 : (z == enter.x ? 0.7 : 0.85);
    keep(h, z, light * brick(p.xy * 1.7 + p.z, a, b));
}

Hit trace(float3 o, float3 d) {
    Hit h;
    h.z = kFar;
    h.colour = lerp(float3(0.75, 0.84, 0.95), float3(0.25, 0.45, 0.80),
                    saturate(0.5 - 1.2 * d.y));
    // the floor, fleeing to the horizon
    if (d.y > 1e-6) {
        float z = 1.2 / d.y;
        float3 p = o + d * z;
        float fade = saturate(8.0 / z);
        float tile = wave(p.x * 5.0) * wave(p.z * 4.0);
        keep(h, z, lerp(float3(0.40, 0.38, 0.35),
                        lerp(float3(0.24, 0.20, 0.17), float3(0.62, 0.56, 0.47), tile),
                        fade));
    }
    if (only_floor) return h;

    // the back wall, open to the sky on the right
    {
        float3 p = o + d * 14.0;
        if (p.x < 3.0 && p.y > -4.0)
            keep(h, 14.0, brick(p.xy * 0.45, float3(0.55, 0.30, 0.22),
                                float3(0.80, 0.62, 0.48)));
    }
    // a wall on the left, seen at a low angle
    if (d.x < -1e-6) {
        float z = (-3.2 - o.x) / d.x;
        float3 p = o + d * z;
        if (z > 3.0 && z < 14.0 && p.y > -1.6)
            keep(h, z, brick(float2(p.z * 0.5, p.y), float3(0.20, 0.34, 0.30),
                             float3(0.52, 0.68, 0.55)));
    }
    sphere(h, o, d, float3(-0.9 + 0.5 * sin(time), 0.35, 3.5), 0.55,
           float3(0.85, 0.25, 0.15), float3(1.0, 0.75, 0.35));
    sphere(h, o, d, float3(1.6, -0.2, 6.5), 0.9, float3(0.15, 0.30, 0.70),
           float3(0.55, 0.80, 0.95));
    box(h, o, d, float3(0.25, 0.55, 4.2), float3(0.95, 1.2, 4.9),
        float3(0.35, 0.22, 0.10), float3(0.75, 0.55, 0.30));
    // three thin bars: the hard case of every contour
    [unroll] for (int i = 0; i < 3; ++i) {
        float x = -0.15 + 0.22 * i, w = 0.004 + 0.006 * i;
        box(h, o, d, float3(x - w, -1.3, 2.6), float3(x + w, 0.2, 2.6 + 2.0 * w),
            float3(0.06, 0.06, 0.07), float3(0.20, 0.20, 0.22));
    }
    if (weapon)
        box(h, o, d, float3(0.10, 0.10, 0.45), float3(0.20, 0.24, 1.0),
            float3(0.18, 0.20, 0.22), float3(0.45, 0.48, 0.50));
    return h;
}

float3 ray(float2 pixel) {
    float2 p = float2(pixel.x / size.x - 0.5,
                      (pixel.y - 0.5 * size.y) / size.x);
    p.x -= focal * eye_offset / screen_depth;
    return float3(p / focal, 1.0);
}

float hud_cover(float2 pixel) {
    float2 c = abs(pixel - 0.5 * size);
    float arm = size.y * 0.02, half_w = max(1.0, size.y / 720.0);
    if (min(c.x, c.y) < half_w && max(c.x, c.y) < arm) return 1.0;
    float2 p = pixel / size;
    return p.x > 0.05 && p.x < 0.25 && p.y > 0.90 && p.y < 0.925 ? 0.85 : 0.0;
}

struct Out { float4 colour : SV_Target0; float depth : SV_Target1; };

Out PS(float4 pos : SV_Position) {
    float3 o = float3(eye_offset, 0.0, 0.0);
    float3 colour = 0.0;
    // Sixteen rays for the colour, one for the depth: a soft picture over a hard
    // depth, as a game delivers them. One that smooths its edges over time also
    // spreads them over more than a pixel, and takes each picture's depth a little
    // to the side.
    [loop] for (int i = 0; i < 16; ++i) {
        float2 s = ((float2(i & 3, i >> 2) + 0.5) / 4.0 - 0.5) * spread;
        float3 c = trace(o, ray(pos.xy + s)).colour;
        if (hud) c = lerp(c, float3(0.35, 1.0, 0.55), hud_cover(pos.xy + s));
        colour += c;
    }
    float z = trace(o, ray(pos.xy + jitter)).z;
    float q = z < kFar ? near_plane / z : 0.0;
    Out r;
    r.colour = float4(colour / 16.0, 1.0);
    r.depth = reversed ? q : 1.0 - q;
    return r;
}

// ---- a game that keeps its card busy ------------------------------------------------
cbuffer BurnCB : register(b1) { uint burn_rounds; uint3 burn_pad; };
RWStructuredBuffer<float> Ashes : register(u0);
[numthreads(64, 1, 1)]
void CS_Burn(uint3 id : SV_DispatchThreadID) {
    float v = id.x * 1e-4;
    [loop] for (uint i = 0; i < burn_rounds; ++i) v = sin(v * 1.37 + 0.11) + cos(v * 0.71);
    Ashes[id.x & 65535] = v;
}
