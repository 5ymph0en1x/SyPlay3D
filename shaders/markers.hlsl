// What a game pins on its world: an objective, a shop, a name over a head. Each goes on
// what it covers, and the fixed interface stays one sheet (interface.hlsl). No drawing
// and no colour is known here.
//
// The game's own layer is read where the game shows it on the screen, on a coarse grid
// of cells. Cells of solid ink that touch make a piece; a piece that is wide, high or
// in the band along the border is the fixed interface. What is left is gathered into
// groups (a symbol and its caption) and the small ones are followed from one picture to
// the next. A group is taken for a thing of the world once it has been seen to move, and
// sent back to the sheet when it sits exactly still, for a time, while the view changes.
//
// CS_MarkerCells, CS_MarkerLink, CS_MarkerSizes, CS_MarkerFree and CS_MarkerVotes find
// the islands; CS_MarkerView and CS_MarkerKeep say whether the view changed;
// CS_MarkerFollow decides; CS_MarkerProbe and CS_MarkerDepth measure what each covers;
// CS_MarkerMask tells every pixel its kind; CS_LayMarkers puts them over one eye.
#include "interface.hlsl"

cbuffer MarkersCB : register(b1) {
    int2 grid;              // cells across and down
    int cell;               // pixels on a side
    int reach;              // how many cells apart two may be and still go together
    float min_ink;          // fewer solid pixels than this: a speck
    float move_px;          // further than this from where it rested: it moves
    float shown_step;       // share of the way between sheet and scene made in this picture
    int at_once;            // one picture alone: every small island is in the scene
    float scene_relief_px;  // the relief's disparity of infinity
    int no_depth;           // this picture has no depth: nothing says whether the view changed
    int2 tiles;             // of four cells by four
    float elapsed_ms;       // since the picture before
};

// Mirrors Marker in src/relief/markers.h.
struct Marker {
    float2 at;          // the centre of its ink on the screen
    float disparity;    // its own, settled
    float shown;        // 0 on the sheet ... 1 in the scene
    float2 rest;        // where it was first seen, last came to rest, or (moving) last moved from
    float ink;          // solid pixels
    float still;        // changes of view it sat through without moving
    float4 box;         // left, top, right, bottom; the last two excluded
    uint group;         // its label; 0 = nothing here
    uint moving;        // 1 = taken for a thing of the world
    float edge;         // 0 at the border or on a shade of the interface ... 1 clear of both
    uint known;         // 1 = its disparity comes from the picture before
    float waited;       // milliseconds it has sat where it rests
};

static const uint kMarkers = 24;
// Sitting exactly still through four changes of view says the interface, but not at
// once: someone who runs changes the view four times in a tenth of a second, and the
// objective dead ahead moves a pixel in a second.
static const float kStillMs = 2000.0;
static const uint kStats = 8;
static const int kMarkerBins = 128;
static const uint kPoints = 64 * 36;
// What the card keeps between pictures (InterfaceMarkers::kState numbers): 1 changes of
// view so far, 2 the view changed in this picture, 3 sent back to the sheet so far,
// 4 records to lay (they come first), 5 small islands on the sheet, 6 in the scene.

float kind_of(uint record) { return (record + 1.0) / 32.0; }
int2 cell_of(uint label) { return int2((label - 1u) % uint(grid.x), (label - 1u) / uint(grid.x)); }
uint label_of(int2 c) { return uint(c.y * grid.x + c.x) + 1u; }

// ---- islands -----------------------------------------------------------------------
StructuredBuffer<uint> Cover : register(t5);            // CS_Share's
RWTexture2D<uint4> CellsOut : register(u1);             // solid pixels, the sums of their x and y, shaded pixels
RWTexture2D<uint> Labels : register(u2);                // 0 = no ink, or the fixed interface

// Solid: half opaque at least in the game's own layer, which does not depend on what is
// behind it. A soft shadow, a glow, a veil are not, and tie nothing together.
[numthreads(8, 8, 1)]
void CS_MarkerCells(uint3 id : SV_DispatchThreadID) {
    int2 c = int2(id.xy);
    if (any(c >= grid)) return;
    uint4 sum = 0;
    // All one sees is the interface: a menu has no world to pin anything on.
    if (Cover[0] * 16 <= uint(size.x * size.y) / 10u * 9u) {
        [loop] for (int j = 0; j < cell; ++j)
            [loop] for (int i = 0; i < cell; ++i) {
                int2 p = c * cell + int2(i, j);
                if (any(p >= size) || Sight[p] > 0.9) continue;
                float4 l = Alone.SampleLevel(Smooth, layer_place(p), 0);
                if (l.a >= 0.5) sum += uint4(1, p, 0);
                // A shade: not solid, yet too much for the world behind it to be told from it
                // (kFaint and kThere in interface.hlsl). The sheet carries that world.
                else if (max(l.a, max(l.r, max(l.g, l.b))) >= 0.5 * (kFaint + kThere)) ++sum.w;
            }
    }
    CellsOut[c] = sum;
    Labels[c] = sum.x ? label_of(c) : 0u;
}

// Every cell is named after itself, then takes the smallest name within reach, and
// tells the cell it was named after. Names only go down, and always to a cell of the
// same island: whatever order the threads run in, an island ends with one name, its
// first cell's. One that has not (see CS_MarkerSizes) is left on the sheet.
[numthreads(8, 8, 1)]
void CS_MarkerLink(uint3 id : SV_DispatchThreadID) {
    int2 c = int2(id.xy);
    if (any(c >= grid)) return;
    uint own = Labels[c];
    if (own == 0u) return;
    uint root = own;
    [unroll] for (int hop = 0; hop < 4; ++hop) {
        uint up = Labels[cell_of(root)];
        if (up == 0u || up >= root) break;
        root = up;
    }
    uint least = root;
    [loop] for (int j = -reach; j <= reach; ++j)
        [loop] for (int i = -reach; i <= reach; ++i) {
            int2 n = c + int2(i, j);
            if (any(n < 0) || any(n >= grid)) continue;
            uint other = Labels[n];
            if (other != 0u && other < least) least = other;
        }
    if (least < root) InterlockedMin(Labels[cell_of(root)], least);
    if (least < own) InterlockedMin(Labels[c], least);
}

Texture2D<uint4> Cells : register(t6);
Texture2D<uint> Labelled : register(t7);
RWStructuredBuffer<uint> StatsOut : register(u1);   // kStats numbers for each cell, cleared

// For each island, under its name: how far it reaches (as largest values: the buffer
// starts at zero), its ink, and whether its name is still in doubt.
[numthreads(8, 8, 1)]
void CS_MarkerSizes(uint3 id : SV_DispatchThreadID) {
    int2 c = int2(id.xy);
    if (any(c >= grid)) return;
    uint label = Labelled[c];
    if (label == 0u) return;
    uint at = (label - 1u) * kStats;
    InterlockedMax(StatsOut[at + 0], uint(grid.x - c.x));
    InterlockedMax(StatsOut[at + 1], uint(grid.y - c.y));
    InterlockedMax(StatsOut[at + 2], uint(c.x + 1));
    InterlockedMax(StatsOut[at + 3], uint(c.y + 1));
    uint4 ink = Cells[c];
    InterlockedAdd(StatsOut[at + 4], ink.x);
    InterlockedAdd(StatsOut[at + 5], ink.y);
    InterlockedAdd(StatsOut[at + 6], ink.z);
    bool doubt = Labelled[cell_of(label)] != label;
    [loop] for (int j = -reach; j <= reach; ++j)
        [loop] for (int i = -reach; i <= reach; ++i) {
            int2 n = c + int2(i, j);
            if (any(n < 0) || any(n >= grid)) continue;
            uint other = Labelled[n];
            if (other != 0u && other != label) doubt = true;
        }
    if (doubt) InterlockedMax(StatsOut[at + 7], 1u);
}

StructuredBuffer<uint> Stats : register(t8);

struct Extent {
    float2 lo, hi;      // pixels; hi excluded
    uint ink;
    float2 centre;      // of its ink
    bool doubt;
};
Extent extent(uint label) {
    uint at = (label - 1u) * kStats;
    Extent e;
    e.lo = float2(grid.x - int(Stats[at + 0]), grid.y - int(Stats[at + 1])) * cell;
    e.hi = min(float2(Stats[at + 2], Stats[at + 3]) * cell, float2(size));
    e.ink = Stats[at + 4];
    e.centre = float2(Stats[at + 5], Stats[at + 6]) / max(float(e.ink), 1.0);
    e.doubt = Stats[at + 7] != 0u;
    return e;
}
// A sixth of the height wide, an eighth high: beyond that it is a panel, a map, a line
// of text.
bool too_large(Extent e) {
    return e.hi.x - e.lo.x > 0.16 * size.y || e.hi.y - e.lo.y > 0.12 * size.y;
}
// At the border a symbol is a direction, and belongs on the glass.
bool in_band(Extent e) {
    return e.lo.x < 0.04 * size.x || e.hi.x > 0.96 * size.x ||
           e.lo.y < 0.06 * size.y || e.hi.y > 0.94 * size.y;
}

// The pieces of the fixed interface are taken out: they never tie a symbol to a panel.
// What stays is named afresh, to be gathered by nearness.
[numthreads(8, 8, 1)]
void CS_MarkerFree(uint3 id : SV_DispatchThreadID) {
    int2 c = int2(id.xy);
    if (any(c >= grid)) return;
    uint label = Labels[c];
    if (label == 0u) return;
    Extent e = extent(label);
    Labels[c] = e.doubt || too_large(e) || in_band(e) ? 0u : label_of(c);
}

RWStructuredBuffer<uint> VotesOut : register(u1);   // one for each tile

// Two groups are four cells apart at least: a tile of four by four holds one first cell
// at most. Its vote: the ink first, then its name.
[numthreads(8, 8, 1)]
void CS_MarkerVotes(uint3 id : SV_DispatchThreadID) {
    int2 t = int2(id.xy);
    if (any(t >= tiles)) return;
    uint vote = 0;
    [unroll] for (int j = 0; j < 4; ++j)
        [unroll] for (int i = 0; i < 4; ++i) {
            int2 c = t * 4 + int2(i, j);
            if (any(c >= grid) || Labelled[c] != label_of(c)) continue;
            Extent e = extent(label_of(c));
            if (e.doubt || too_large(e) || in_band(e) || float(e.ink) < min_ink) continue;
            vote = max(vote, (min(e.ink, 16383u) << 18) | label_of(c));
        }
    VotesOut[t.y * tiles.x + t.x] = vote;
}

// ---- has the view changed? ---------------------------------------------------------
// A thing of the world moves on the screen when the view does; a part of the interface
// does not. So what sits exactly still while the view changes is the interface. The
// view is watched through the depth itself, not the disparity: the screen's plane
// following the gaze changes every disparity and no distance. And against a reading
// that is kept until the view has changed, not against the picture before: a slow turn
// at 240 pictures a second counts as much as a quick one.
Texture2D<float2> Closed : register(t13);           // ReliefRenderer::closed()
StructuredBuffer<float> ScenePlane : register(t14);
StructuredBuffer<float> Kept : register(t15);
RWStructuredBuffer<float> NowOut : register(u1);
RWStructuredBuffer<uint> ChangedOut : register(u2); // cleared

[numthreads(64, 1, 1)]
void CS_MarkerView(uint3 id : SV_DispatchThreadID) {
    uint i = id.y * 64 + id.x;
    float q = -1.0;     // nothing to say: held by the player, or no depth at all
    if (!no_depth) {
        uint w, h;
        Closed.GetDimensions(w, h);
        float2 d = Closed[int2((float2(id.xy) + 0.5) / float2(64, 36) * float2(w, h))];
        if (d.y < 0.5) q = max(0.0, (d.x / max(scene_relief_px, 1e-3) + 1.0) * ScenePlane[0]);
    }
    NowOut[i] = q;
    float was = Kept[i];
    // The same to within a twelfth; the sky and the far distance are all one.
    if (!first_markers && q >= 0.0 && was >= 0.0 &&
        abs(q - was) > max(0.08 * max(q, was), 0.002 * ScenePlane[0]))
        InterlockedAdd(ChangedOut[0], 1);
}

StructuredBuffer<uint> Changed : register(t16);
StructuredBuffer<float> Now : register(t17);
RWStructuredBuffer<float> KeptOut : register(u1);
RWStructuredBuffer<uint> StateOut : register(u2);

// A fifth of the points: a car that passes is two changes, not four.
[numthreads(64, 1, 1)]
void CS_MarkerKeep(uint3 id : SV_DispatchThreadID) {
    uint i = id.y * 64 + id.x;
    bool changed = !first_markers && Changed[0] * 5 >= kPoints;
    if (first_markers || changed || KeptOut[i] < 0.0) KeptOut[i] = Now[i];
    if (i == 0) {
        StateOut[1] = (first_markers ? 0u : StateOut[1]) + (changed ? 1u : 0u);
        StateOut[2] = changed ? 1u : 0u;
    }
}

// ---- followed ----------------------------------------------------------------------
StructuredBuffer<uint> Votes : register(t9);
StructuredBuffer<Marker> Before : register(t18);    // the records of the picture before
RWStructuredBuffer<Marker> TracksOut : register(u1);
groupshared uint elected[kMarkers];     // one a round: a round's is never written once it is read
groupshared uint given[kMarkers];       // the record each island takes; the first thread's alone

bool overlap(float4 a, float4 b) {
    return a.x < b.z && b.x < a.z && a.y < b.w && b.y < a.w;
}

// How much of a frame of cells is shaded, and how much there is of it.
uint2 shaded(int2 from, int2 to) {
    uint2 sum = 0;
    from = max(from, 0);
    to = min(to, grid);
    [loop] for (int y = from.y; y < to.y; ++y)
        [loop] for (int x = from.x; x < to.x; ++x) sum += uint2(Cells[int2(x, y)].w, uint(cell * cell));
    return sum;
}
// A shade of the interface carries on the sheet the world seen through it: there the
// sheet is what is behind a marker, which stays with it. Asked two and three cells
// around its box, further than its own glow and than what it takes along: it is on the
// sheet before anything of the shade is within its reach, and nothing is ever torn.
float clear_of_shade(Extent e) {
    int2 c0 = int2(uint2(e.lo) / uint(cell)), c1 = int2((uint2(e.hi) + uint(cell) - 1u) / uint(cell));
    uint2 sum = shaded(int2(c0.x - 3, c0.y - 3), int2(c1.x + 3, c0.y - 1)) +
                shaded(int2(c0.x - 3, c1.y + 1), int2(c1.x + 3, c1.y + 3)) +
                shaded(int2(c0.x - 3, c0.y - 1), int2(c0.x - 1, c1.y + 1)) +
                shaded(int2(c1.x + 1, c0.y - 1), int2(c1.x + 3, c1.y + 1));
    return 1.0 - smoothstep(0.05, 0.25, float(sum.x) / max(float(sum.y), 1.0));
}

// One group of threads elects the most inked islands, one a round; its first thread
// then gives each the record that was its own in the picture before.
[numthreads(64, 1, 1)]
void CS_MarkerFollow(uint index : SV_GroupIndex) {
    uint count = uint(tiles.x * tiles.y), bound = 0xffffffffu;
    if (index < kMarkers) elected[index] = 0;
    GroupMemoryBarrierWithGroupSync();
    [loop] for (uint round = 0; round < kMarkers; ++round) {
        uint mine = 0;
        [loop] for (uint i = index; i < count; i += 64) {
            uint vote = Votes[i];
            if (vote < bound && vote > mine) mine = vote;
        }
        InterlockedMax(elected[round], mine);
        GroupMemoryBarrierWithGroupSync();
        bound = elected[round];
    }
    if (index != 0) return;

    bool turned = StateOut[2] != 0u;
    uint before = first_markers ? 0u : kMarkers;    // how many records there are to come from
    uint taken = 0, returned = 0, in_scene = 0, on_sheet = 0, k, j;
    // Whose record is whose. The nearest alone is not enough: a marker that slides past
    // something small lands nearer to it than to where it was itself, and in a quick
    // turn two side by side each land on the other's place. So the surest first: the
    // same shape at the same place, then the same shape, then the same place, and only
    // then whatever is nearest. Two alike that cross half of what parts them in one
    // picture still change places.
    [loop] for (k = 0; k < kMarkers; ++k) given[k] = kMarkers;
    [loop] for (uint rank = 0; rank < 4; ++rank)
        [loop] for (k = 0; k < kMarkers; ++k) {
            uint candidate = elected[k] & 0x3ffffu;
            if (candidate == 0u || given[k] < kMarkers) continue;
            Extent e = extent(candidate);
            uint match = kMarkers;
            float nearest = 0.18 * size.y;
            [loop] for (j = 0; j < before; ++j) {
                Marker o = Before[j];
                if (o.group == 0u || (taken & (1u << j))) continue;
                float d = distance(o.at, e.centre);
                bool placed = d < float(cell);
                bool shaped = abs(float(e.ink) - o.ink) <= 0.15 * max(float(e.ink), o.ink) &&
                              all(abs((e.hi - e.lo) - (o.box.zw - o.box.xy)) <= float(cell));
                if ((rank < 2 && !shaped) || ((rank & 1u) == 0u && !placed) || d >= nearest) continue;
                nearest = d;
                match = j;
            }
            if (match < kMarkers) {
                given[k] = match;
                taken |= 1u << match;
            }
        }
    // Those to lay are written from the front, the others from the back: the mask and the
    // eyes look no further than the first.
    uint head = 0, tail = kMarkers;
    [loop] for (k = 0; k < kMarkers; ++k) {
        Marker m = (Marker)0;
        uint label = elected[k] & 0x3ffffu;
        if (label != 0u) {
            Extent e = extent(label);
            m.group = label;
            m.ink = float(e.ink);
            m.at = e.centre;
            m.rest = m.at;
            m.box = float4(e.lo, e.hi);
            // Towards the border it joins the sheet little by little, and is on it where
            // the band begins: nothing jumps when it slides out of the picture.
            float2 side = min(e.lo, float2(size) - e.hi) / float2(size);
            float border = smoothstep(0.04, 0.10, side.x) * smoothstep(0.06, 0.13, side.y);
            m.edge = border * clear_of_shade(e);
            uint match = given[k];
            if (match < kMarkers) {
                Marker o = Before[match];
                m.rest = o.rest;
                m.moving = o.moving;
                m.shown = o.shown;
                m.disparity = o.disparity;
                m.known = o.known;
                // A shade that comes up around it, or goes, is met in the time anything
                // takes between sheet and scene. The border is where it is: no waiting.
                float step = at_once ? 1.0 : shown_step;
                m.edge = min(border, o.edge + clamp(m.edge - o.edge, -step, step));
                if (!m.moving) {
                    if (distance(m.at, m.rest) >= move_px) {
                        m.moving = 1;
                        m.rest = m.at;
                    }
                } else if (distance(m.at, o.rest) >= 0.05 || abs(m.ink - o.ink) >= 0.01 * o.ink) {
                    // Not exactly where it was: a twentieth of a pixel from where it last
                    // moved from, not from the picture before (a far marker creeps), or a
                    // hundredth of its ink (dead ahead of a car, its distance counts down).
                    m.rest = m.at;
                } else {
                    m.still = o.still + (turned ? 1.0 : 0.0);
                    m.waited = o.waited + elapsed_ms;
                    if (m.still >= 4.0 && m.waited >= kStillMs) {
                        m.moving = 0;
                        m.rest = m.at;
                        m.still = 0.0;
                        m.waited = 0.0;
                        ++returned;
                    }
                }
            }
            // Two markers that part, one that swallows another: what was in the scene
            // stays there.
            [loop] for (j = 0; j < before; ++j) {
                Marker o = Before[j];
                if (m.moving || j == match || o.group == 0u || !o.moving || !overlap(o.box, m.box))
                    continue;
                m.moving = 1;
                m.rest = m.at;
                m.shown = max(m.shown, o.shown);
                if (!m.known) {
                    m.disparity = o.disparity;
                    m.known = o.known;
                }
            }
            if (at_once) {
                m.moving = 1;
                m.shown = 1.0;
            } else {
                m.shown = saturate(m.shown + (m.moving ? shown_step : -shown_step));
            }
            // One at the border or on a shade lies on the sheet, whatever it is taken for:
            // in the scene means a twentieth of the way there at least.
            if (m.moving && m.edge >= 0.05) ++in_scene; else ++on_sheet;
        }
        if (m.group != 0u && m.shown * m.edge > 0.0) TracksOut[head++] = m;
        else TracksOut[--tail] = m;
    }
    StateOut[3] = (first_markers ? 0u : StateOut[3]) + returned;
    StateOut[4] = head;
    StateOut[5] = on_sheet;
    StateOut[6] = in_scene;
}

// ---- what each covers ----------------------------------------------------------------
StructuredBuffer<Marker> Tracks : register(t10);
RWStructuredBuffer<uint> BinsOut : register(u1);    // kMarkerBins for each record, cleared

int marker_bin(float d) {
    return clamp(int((d + limit_px) / (2.0 * limit_px) * kMarkerBins), 0, kMarkerBins - 1);
}
float of_marker_bin(float b) { return (b + 0.5) / kMarkerBins * 2.0 * limit_px - limit_px; }

// The scene under its box, one pixel in sixteen (more of a small one), without what the
// player holds.
[numthreads(8, 8, 1)]
void CS_MarkerProbe(uint3 id : SV_DispatchThreadID) {
    Marker m = Tracks[id.z];
    if (m.group == 0u) return;
    float2 span = m.box.zw - m.box.xy;
    int every = clamp(int(ceil(max(span.x, span.y) / 64.0)), 1, 4);
    int2 p = int2(m.box.xy) + int2(id.xy) * every + (every >> 1);
    if (any(p >= int2(m.box.zw)) || any(p >= size)) return;
    if (Held[p] < 0.5) InterlockedAdd(BinsOut[id.z * kMarkerBins + marker_bin(Disp[p])], 1);
}

StructuredBuffer<uint> MarkerBins : register(t12);

// In front of four fifths of what it covers: a wire across it does not bring it
// forward, a wall that fills its box does. Then half the sheet's margin, the limits of
// the interface, and time: quicker towards the viewer than away.
[numthreads(24, 1, 1)]
void CS_MarkerDepth(uint3 id : SV_DispatchThreadID) {
    Marker m = TracksOut[id.x];
    if (m.group == 0u) return;
    uint total = 0, so_far = 0;
    int b;
    [loop] for (b = 0; b < kMarkerBins; ++b) total += MarkerBins[id.x * kMarkerBins + b];
    if (total < 16u) {
        // Nothing but the weapon there: what it covered is still behind it.
        if (!m.known) TracksOut[id.x].disparity = base_px;
        return;
    }
    float d = base_px;
    [loop] for (b = 0; b < kMarkerBins; ++b) {
        so_far += MarkerBins[id.x * kMarkerBins + b];
        if (so_far * 5 >= total * 4) {
            d = of_marker_bin(b) + 0.5 * margin_px;
            break;
        }
    }
    d = clamp(d, -min(limit_px, 0.012 * size.x), limit_px);
    if (m.known) d = lerp(m.disparity, d, d > m.disparity ? settle_marker_near : settle_marker_far);
    TracksOut[id.x].disparity = d;
    TracksOut[id.x].known = 1;
}

// ---- every pixel its kind --------------------------------------------------------------
StructuredBuffer<uint> State : register(t11);
RWTexture2D<unorm float> KindsOut : register(u1);   // 0 the sheet, 1 the sight, kind_of(record)

float kind_under(uint label) {
    if (label == 0u) return 0.0;
    uint laid = State[4];
    [loop] for (uint i = 0; i < laid; ++i)
        if (Tracks[i].group == label) return kind_of(i);
    return 0.0;
}

[numthreads(8, 8, 1)]
void CS_MarkerMask(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float kind = 0.0;
    if (Sight[p] > 0.9) {
        kind = 1.0;
    } else if (State[4] != 0u && Layer[p].a > 0.0) {
        int2 c = int2(uint2(p) / uint(cell));
        kind = kind_under(Labelled[c]);
        // Its glow, its shadow, the soft rim of its strokes go with it: left on the
        // sheet they show as a stain beside it. Only where no solid ink says otherwise.
        if (kind == 0.0 && Cells[c].x == 0u) {
            [unroll] for (int j = -1; j <= 1; ++j)
                [unroll] for (int i = -1; i <= 1; ++i) {
                    int2 n = c + int2(i, j);
                    if (kind == 0.0 && all(n >= 0) && all(n < grid)) kind = kind_under(Labelled[n]);
                }
        }
    }
    KindsOut[p] = kind;
}

// ---- laid over one eye -------------------------------------------------------------------
[numthreads(8, 8, 1)]
void CS_LayMarkers(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (any(p >= size)) return;
    float4 ink_layer = 0.0;
    uint laid = State[4];
    [loop] for (uint i = 0; i < laid; ++i) {
        Marker m = Tracks[i];
        if (p.y < m.box.y - cell || p.y >= m.box.w + cell) continue;
        float x = p.x - 0.5 * eye_sign * lerp(Chosen[0].x, m.disparity, m.shown * m.edge);
        if (x < m.box.x - cell - 1 || x >= m.box.z + cell + 1) continue;
        ink_layer += (1.0 - ink_layer.a) * layer_at(x, p.y, kind_of(i));
    }
    lay_over(p, ink_layer);
}
