// A game that draws its own two views side by side in one picture: each view, cut to
// what both see, becomes an eye. Nothing is moved by a depth and nothing is invented.
cbuffer SideBySideCB : register(b0) {
    int2 size;          // the whole picture: both views
    int2 eye_size;      // each eye
    float2 x0;          // the first column kept: left eye, right eye
    float width;        // how many columns are kept
    float y0;           // the first row kept
    int2 first, last;   // the columns of the view each eye reads
    float4 box;         // left, top, right, bottom of the picture in the eye
    float height;       // how many rows are kept
    float over_white;   // the interface's white, in the eyes' own light; 0: the eyes
                        // hold plain encoded numbers, as the interface does
    float over_shift;   // how far each eye sees the interface from its place, as a
                        // share of the picture's width: right for the left eye
    int over_on;        // the game's interface came apart, and is laid over each eye
    int2 over_size;     // its layer
    int last_row;       // the views' last row: under it, nothing of theirs
    int pad;
};

Texture2D<float4> Whole : register(t0);
// The game's interface alone, as the game drew it across both views at once: colour
// already weighed by its opacity, encoded as on an ordinary screen.
Texture2D<float4> Over : register(t1);
RWTexture2D<float4> Left : register(u0);
RWTexture2D<float4> Right : register(u1);

// Catmull-Rom: passes through the pixels, keeps a slope, and a little sharper than
// a straight line between two of them.
float weight(float d) {
    d = abs(d);
    float d2 = d * d;
    if (d < 1.0) return 1.5 * d2 * d - 2.5 * d2 + 1.0;
    if (d < 2.0) return -0.5 * d2 * d + 2.5 * d2 - 4.0 * d + 2.0;
    return 0.0;
}

// `grain`: how many pixels of the view one pixel of the eye covers, each way. One or
// less: the picture is enlarged, between four pixels by four. More: it is reduced,
// and every pixel it covers counts, or fine detail would flicker.
float3 view_at(float2 at, int lo, int hi, float2 grain) {
    float2 spread = clamp(grain, 1.0, 3.0);
    int2 from = int2(floor(at - 2.0 * spread)) + 1, to = int2(floor(at + 2.0 * spread));
    float3 sum = 0, least = 1e30, most = -1e30;
    float total = 0;
    for (int y = from.y; y <= to.y; ++y) {
        float dy = float(y) - at.y, wy = weight(dy / spread.y);
        int row = clamp(y, 0, last_row);
        for (int x = from.x; x <= to.x; ++x) {
            float dx = float(x) - at.x, w = wy * weight(dx / spread.x);
            // The view's own last column past its edge: never the other view's.
            float3 c = Whole[int2(clamp(x, lo, hi), row)].rgb;
            sum += w * c;
            total += w;
            if (abs(dx) < spread.x && abs(dy) < spread.y) {
                least = min(least, c);
                most = max(most, c);
            }
        }
    }
    // No ring of light or dark beside a contour: within the pixels it covers.
    return clamp(sum / total, least, most);
}

// The interface at `at`, in its layer's pixels; `grain` as for a view. Empty past its
// edges.
float4 over_at(float2 at, float2 grain) {
    float2 spread = clamp(grain, 1.0, 3.0);
    int2 from = int2(floor(at - 2.0 * spread)) + 1, to = int2(floor(at + 2.0 * spread));
    float4 sum = 0, least = 1e30, most = -1e30;
    float total = 0;
    for (int y = from.y; y <= to.y; ++y) {
        float dy = float(y) - at.y, wy = weight(dy / spread.y);
        for (int x = from.x; x <= to.x; ++x) {
            float dx = float(x) - at.x, w = wy * weight(dx / spread.x);
            float4 c = x < 0 || y < 0 || x >= over_size.x || y >= over_size.y
                           ? float4(0, 0, 0, 0) : Over[int2(x, y)];
            sum += w * c;
            total += w;
            if (abs(dx) < spread.x && abs(dy) < spread.y) {
                least = min(least, c);
                most = max(most, c);
            }
        }
    }
    return clamp(sum / total, least, most);
}

float3 screen_to_light(float3 c) {
    return float3(c.r <= 0.04045 ? c.r / 12.92 : pow((c.r + 0.055) / 1.055, 2.4),
                  c.g <= 0.04045 ? c.g / 12.92 : pow((c.g + 0.055) / 1.055, 2.4),
                  c.b <= 0.04045 ? c.b / 12.92 : pow((c.b + 0.055) / 1.055, 2.4));
}

// The interface over what an eye sees. In plain numbers: as the game lays it on an
// ordinary screen. In light: as Unreal lays its own on an HDR screen, so that it looks
// as it does in the game: what is behind, less what covers it, and the layer's colour
// as it is (already weighed by its opacity) turned into light, `over_white` for white.
float3 laid(float3 under, float4 over) {
    float a = saturate(over.a);
    if (a <= 0.0 && all(over.rgb <= 0.0)) return under;
    if (over_white <= 0.0) return under * (1.0 - a) + over.rgb;
    return under * (1.0 - a) + screen_to_light(saturate(over.rgb)) * over_white;
}

// Where an eye's pixel falls in the interface's layer: `u` across the picture shown.
float4 over_for(float2 u, float2 grain) {
    if (u.x < 0.0 || u.x >= 1.0) return float4(0, 0, 0, 0);
    return over_at(u * float2(over_size) - 0.5, grain);
}

[numthreads(8, 8, 1)]
void CS_Halves(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(eye_size))) return;
    float2 middle = float2(id.xy) + 0.5;
    if (middle.x < box.x || middle.x >= box.z || middle.y < box.y || middle.y >= box.w) {
        Left[id.xy] = float4(0, 0, 0, 1);
        Right[id.xy] = float4(0, 0, 0, 1);
        return;
    }
    float2 kept = float2(width, height), shown = box.zw - box.xy;
    float2 at = (middle - box.xy) / shown * kept - 0.5;
    float2 grain = kept / shown;
    float3 left = view_at(float2(x0.x, y0) + at, first.x, last.x, grain);
    float3 right = view_at(float2(x0.y, y0) + at, first.y, last.y, grain);
    if (over_on) {
        // The whole interface on each eye, across the picture shown: where it would be
        // on an ordinary screen. At the screen's own distance when nothing shifts it.
        float2 u = (middle - box.xy) / shown;
        float2 fine = float2(over_size) / shown;
        float4 for_left = over_for(float2(u.x - over_shift, u.y), fine);
        float4 for_right = over_shift == 0.0 ? for_left
                                             : over_for(float2(u.x + over_shift, u.y), fine);
        left = laid(left, for_left);
        right = laid(right, for_right);
    }
    Left[id.xy] = float4(left, 1);
    Right[id.xy] = float4(right, 1);
}

// A picture that came without its interface, with it: for whoever shows the picture
// as it is, both views side by side.
RWTexture2D<float4> Laid : register(u0);

[numthreads(8, 8, 1)]
void CS_Laid(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(size))) return;
    float4 over = all(int2(id.xy) < over_size) ? Over[id.xy] : float4(0, 0, 0, 0);
    Laid[id.xy] = float4(laid(Whole[id.xy].rgb, over), 1);
}

// The whole picture, small: 256 cells across, the light of each. For the measure of
// how far apart the two views are: read back, never shown. The upper 48 rows are the
// views, `width` x `height` pixels from the upper left corner of each half. The lower
// 48 are what lies under them in the same half, or beside them; nothing when they
// fill their halves.
RWTexture2D<float> Small : register(u2);

[numthreads(8, 8, 1)]
void CS_Small(uint3 id : SV_DispatchThreadID) {
    const float2 cells = float2(128, 48);
    const float2 room = float2(floor(size.x * 0.5), size.y), used = float2(width, height);
    const bool under = id.y >= 48, right = id.x >= 128;
    float2 from = 0, extent = used;
    if (under) {
        // A little further than the edge: what filters spill over it says nothing.
        if (room.y - used.y >= 16) { from.y = used.y + 8; extent.y = room.y - from.y; }
        else if (room.x - used.x >= 16) { from.x = used.x + 8; extent.x = room.x - from.x; }
        else { Small[id.xy] = 0; return; }
    }
    float sum = 0;
    for (int j = 0; j < 4; ++j) for (int i = 0; i < 4; ++i) {
        float2 cell = float2(id.x % 128, id.y % 48);
        float2 at = from + (cell + (float2(i, j) + 0.5) / 4.0) / cells * extent;
        at.x += right ? room.x : 0;
        float3 c = Whole[min(int2(at), size - 1)].rgb;
        // A lamp of an HDR picture must not outweigh everything else.
        sum += log2(1.0 + 8.0 * max(dot(c, float3(0.2126, 0.7152, 0.0722)), 0.0));
    }
    Small[id.xy] = sum / 16.0;
}
