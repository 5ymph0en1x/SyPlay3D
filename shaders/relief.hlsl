// From one picture and its true depth to two eyes.
#include "guide.hlsl"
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
    int2 bubble_grid;
    int bubble_pitch;
    int bubble_enabled;
    float bubble_acquire;
    int bubble_previous;
    float bubble_ceiling;
    uint bubble_options; // bits 0..11 exclusion, 12 progressive, 13 meter, 14..25 return
    float4 return_limit[3];
    float scanner_damping;
    uint use_surfaces;
    float bubble_sharing, bubble_split;
};

// Every read below stays inside the picture by itself.
int in_row(int x) { return clamp(x, 0, size.x - 1); }

// An upscaler's depth is smaller than the picture, and taken at a point that moves
// inside its pixel from one picture to the next, under a colour that does not. Its
// contour falls up to one of ITS pixels away from the colour's: that many pixels of
// the picture more, on either side, may belong to the other side of a step.
int edge_slack() {
    float2 ratio = float2(size) / float2(max(depth_size, 1));
    float larger = max(ratio.x, ratio.y);
    return larger > 1.01 ? int(ceil(larger)) : 0;
}
// How far from a step a pixel may still mix the two sides.
int soft_reach() { return matte_reach + edge_slack(); }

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
int tile_index(int2 p,int2 dims) {
    uint2 tile=min(uint2(3,2),uint2(p)*uint2(4,3)/uint2(dims));
    return int(tile.x+4*tile.y);
}
bool excluded(int2 p,int2 dims) {
    return (bubble_options & (1u<<tile_index(clamp(p,0,dims-1),dims)))!=0;
}
float raw_disparity(int2 p) {
    return excluded(p,depth_size) ? 0 : relief_px * (nearness(p) / Plane[0] - 1.0);
}
// Smooth the valid side of the border. No excluded pixel is displaced.
// The guard exceeds the maximum eye shift including matte support.
float border_ramp(int2 p,int k) {
    uint2 cell=uint2(k&3,k>>2);
    uint2 grid=uint2(4,3);
    int2 lo=int2((cell*uint2(size)+grid-1)/grid);
    int2 hi=int2(((cell+1)*uint2(size)+grid-1)/grid)-1;
    int2 delta=max(max(lo-p,p-hi),0);
    return smoothstep(2.0,2.0+2.0*float(reach),float(max(delta.x,delta.y)));
}

// Each newly visible tile can reduce support, never amplify it. Extend
// its limit into a narrow rim outside the tile to avoid a step in disparity.
float returning_power(int2 p,float power) {
    uint mask=bubble_options>>14;
    [loop] while(mask) {
        int k=firstbitlow(mask);
        power=min(power,lerp(return_limit[k>>2][k&3],1.0,border_ramp(p,k)));
        mask&=mask-1;
    }
    return power;
}

// ---- Temporal surface support ------------------------------------------------
// Only the current accepted map feeds CS_Close. History contains a sparse
// matching descriptor and a scalar, never an old disparity to project.
Texture2D<float4> BubbleColour : register(t1);
RWTexture2D<float4> SampleOut : register(u0);
bool in_grid(int2 p) { return all(p >= 0) && all(p < bubble_grid); }

[numthreads(8,8,1)]
void CS_BubbleSample(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (!in_grid(p)) return;
    int2 c = min(p * bubble_pitch + (bubble_pitch >> 1), size - 1);
    int2 z = min(int2((c + .5) * float2(depth_size) / float2(size)), depth_size - 1);
    float q = nearness(z);
    SampleOut[p] = excluded(c,size) || excluded(z,depth_size) || held(z) || !isfinite(HwDepth[z]) || !(q > 0) ? 0 :
                   float4(q, saturate(BubbleColour[c].rgb));
}

Texture2D<float4> CurrentSamples : register(t0);
Texture2D<float4> EarlierSamples : register(t1);
RWTexture2D<float2> PairOut : register(u0);

float relative_q(float a, float b) { return abs(a-b) / max(max(a,b),1e-8); }
float rgb_distance(float3 a, float3 b) {
    float3 d = abs(a-b);
    return max(d.x,max(d.y,d.z));
}
float4 descriptor(int2 p, bool earlier) {
    if (!in_grid(p)) return 0;
    return earlier ? EarlierSamples[p] : CurrentSamples[p];
}
int sample_number(int2 p) { return 1 + p.x + bubble_grid.x * p.y; }

// Search the other original. A translated match must be unambiguous in
// BOTH directions. An unchanged, featureless patch may stand still.
// Compare neighbours as relative relief so an approaching slope can match.
int find_sample(int2 p, bool earlier) {
    float4 a = descriptor(p,earlier);
    if (a.x <= 0) return 0;
    float4 same = descriptor(p,!earlier);
    if (relative_q(a.x,same.x)<.001 && rgb_distance(a.yzw,same.yzw)<.002)
        return sample_number(p);
    float best = 1, second = 1;
    int index = 0;
    [loop] for (int y=-2;y<=2;++y) [loop] for (int x=-2;x<=2;++x) {
        int2 t = p + int2(x,y);
        float4 b = descriptor(t,!earlier);
        float geometry = relative_q(a.x,b.x);
        float colour = rgb_distance(a.yzw,b.yzw);
        if (geometry > .08 || colour > .18) continue;
        float cost = geometry * 2 + colour;
        [unroll] for (int k=0;k<4;++k) {
            int2 v = int2(k==0 ? 1 : k==1 ? -1 : 0, k==2 ? 1 : k==3 ? -1 : 0);
            float4 aa = descriptor(p+v,earlier), bb = descriptor(t+v,!earlier);
            cost += .12 * (min(.5,abs(relative_q(aa.x,a.x)-relative_q(bb.x,b.x))) +
                           min(.5,rgb_distance(aa.yzw,bb.yzw)));
        }
        // Prefer staying put on flat, textureless surfaces.
        if (x==0 && y==0) cost *= .8;
        if (cost < best) {
            second = best; best = cost; index = sample_number(t);
        } else second = min(second,cost);
    }
    return best < .23 && (index == sample_number(p) || best + .004 < second * .9) ? index : 0;
}

[numthreads(8,8,1)]
void CS_BubbleMatch(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (in_grid(p)) PairOut[p] = float2(find_sample(p,false),find_sample(p,true));
}

Texture2D<float2> Correspondence : register(t0);
Texture2D<float2> PreviousTracks : register(t1);
Texture2D<float4> SamplesNow : register(t2);
Texture2D<float4> SamplesThen : register(t3);
RWTexture2D<float2> TrackOut : register(u0);

// The strength is the surface's, not the cell's. What slides under the grid seldom
// falls on the same points again, and repeated or plain matter matches nowhere: a
// cell that finds no predecessor takes the strength its surface had around it. Its
// depth alone keeps that strength; its colour must be there too to earn more. A
// depth that was not there has no strength to give, and starts cold.
// As far as the old grid of 192 searched: 28 pixels of a 2560 picture.
static const int kAround = 7;
bool one_surface(float there, float q) { return there > 0 && relative_q(there,q) <= .06; }
float depth_now(int2 p) { return in_grid(p) ? SamplesNow[p].x : 0; }
float surface_strength(int2 p) {
    float4 now = SamplesNow[p];
    if (now.x <= 0) return 0;
    // Thinner than a cell, it is met in one picture and missed in the next: that no
    // cell knew it says nothing. It has the age of the picture.
    if ((!one_surface(depth_now(p+int2(1,0)),now.x) && !one_surface(depth_now(p-int2(1,0)),now.x)) ||
        (!one_surface(depth_now(p+int2(0,1)),now.x) && !one_surface(depth_now(p-int2(0,1)),now.x)))
        return bubble_ceiling;
    float kept = 0;
    bool seen = false;
    [loop] for (int y=-kAround;y<=kAround;++y) [loop] for (int x=-kAround;x<=kAround;++x) {
        int2 t = p + int2(x,y);
        if (!in_grid(t)) continue;
        float4 was = SamplesThen[t];
        if (!one_surface(was.x,now.x)) continue;
        kept = max(kept,PreviousTracks[t].x);
        seen = seen || rgb_distance(was.yzw,now.yzw) <= .18;
    }
    return min(bubble_ceiling,seen ? lerp(kept,1.0,bubble_acquire) : kept);
}

[numthreads(8,8,1)]
void CS_BubbleTrack(uint3 id : SV_DispatchThreadID) {
    int2 p = int2(id.xy);
    if (!in_grid(p)) return;
    float2 state = 0;
    if (bubble_previous) {
        int n = int(Correspondence[p].x)-1;
        if (n >= 0) {
            int2 t = int2(uint(n) % uint(bubble_grid.x),uint(n) / uint(bubble_grid.x));
            if (in_grid(t) && int(Correspondence[t].y)==sample_number(p))
                state = float2(lerp(PreviousTracks[t].x,1.0,bubble_acquire),float(n+1));
        }
        if (state.y == 0) state.x = surface_strength(p);
    }
    TrackOut[p] = state;
}

// Adjacent cells form a surface only if their log-depth change is explained
// by the slopes on either side. An invalid cell always breaks a span.
float cell_q(int2 p) { return in_grid(p) ? CurrentSamples[p].x : 0.0; }
bool connected(int2 p,int2 v) {
    float a = cell_q(p), b = cell_q(p+v);
    if (min(a,b)<=0 || relative_q(a,b)>.1591) return false;
    float l = cell_q(p-v), r = cell_q(p+2*v);
    float left = l>0 ? relative_q(l,a) : 0;
    float right = r>0 ? relative_q(r,b) : 0;
    return relative_q(a,b) <= .007 + 2.0*max(left,right);
}

// Split the averaging spans only. Geometry and depth-order tests keep
// using the actual surface normal, including across this temporary edge.
bool share_support(int2 p,int2 v) {
    if (!connected(p,v)) return false;
    if (bubble_split>0 && relative_q(cell_q(p),cell_q(p+v))>bubble_split) return false;
    uint mask=bubble_options>>14;
    if (!mask) return true;
    int a=tile_index(min(p*bubble_pitch+(bubble_pitch>>1),size-1),size);
    int b=tile_index(min((p+v)*bubble_pitch+(bubble_pitch>>1),size-1),size);
    return a==b || !(mask&((1u<<a)|(1u<<b)));
}
Texture2D<float2> SurfaceInput : register(t1);
Texture2D<float4> Tangents : register(t3);
RWTexture2D<float4> RowOut : register(u0);
Texture2D<float4> RowInput : register(t1);
RWTexture2D<float> ColumnOut : register(u0);

// The nearest four bubbles contribute within a compact radius of two
// cells. Equal evidence stays equal; duplicates cannot age a surface.
// Spatial support NEVER feeds the temporal history.
float maturity(float a) {
    // Smooth weak support without delaying an established surface.
    // The raw exponential alone advances to the following original.
    return (bubble_options&4096) ? a*(.20+.80*a) : a;
}
// A re-observed landmark can contribute only to its own current plane.
// The sensor lattice is 160x90, with a plane centred on each 5x5 block.
// Retain the cold-start envelope and leave the raw 2D history independent.
float surface_memory(int2 p) {
    if (!use_surfaces) return 0;
    int2 c=min(p*bubble_pitch+(bubble_pitch>>1),size-1);
    float2 at=(float2(c)+.5)*float2(160,90)/float2(size);
    int2 tile=min(int2(at/5.0),int2(31,17));
    float4 h=Tangents[tile];
    float q=cell_q(p);
    float predicted=h.x+dot(h.yz,at-(float2(tile)*5.0+2.5));
    if (!all(isfinite(h)) || !(h.w>0 && h.w<=1 && predicted>0 && q>0)) return 0;
    float agree=1.0-smoothstep(.003,.018,relative_q(predicted,q));
    return maturity(min(bubble_ceiling,h.w))*agree;
}
float bubble_union(int2 p) {
    float a = maturity(SurfaceInput[p].x);
    float rest = 1-a;
    [unroll] for (int k=0;k<4;++k) {
        int2 v = int2(k==0 ? 1 : k==1 ? -1 : 0,k==2 ? 1 : k==3 ? -1 : 0);
        if (share_support(p,v))
            rest *= 1.0 - bubble_sharing * max(0.0,maturity(SurfaceInput[p+v].x) - a);
    }
    // Slow the least established support locally. This never writes the
    // temporal tracks. Surface reduction still applies its ordering floor.
    float power=max(saturate(1-rest),surface_memory(p));
    return power * (1.0 - .30 * scanner_damping * (1.0-power));
}

// Reduce complete unbroken runs, first horizontally, then vertically.
// Each entry holds prefix mass, count, first and last cell of its run.
// All lanes, including padding, participate in every barrier.
// The gain of a freshly revealed foreground must not put it behind
// an older surface on the same side of the screen. Reserve the neighbour's
// already reachable offset plus the cold fraction of the remaining gap.
StructuredBuffer<float> BubblePlane : register(t2);
float compressed(float d) {
    float span = hard_px-soft_px;
    if (d>soft_px)
        d = span>1e-3 ? soft_px+(d-soft_px)/(1.0+(d-soft_px)/span) : soft_px;
    return d;
}
float local_comfort(float d) {
    return d / (1.0 + .28 * max(0.0,d) / max(.001,hard_px));
}
float projected_cell(int2 p) {
    float q = cell_q(p);
    if (q<=0) return 0;
    return local_comfort(compressed(relief_px * (q/BubblePlane[0]-1.0)));
}
float order_floor(int2 p,int2 axis) {
    float d = projected_cell(p);
    if (abs(d)<1e-5) return 0;
    float a = !connected(p,axis) ? projected_cell(p+axis) : 0;
    float b = !connected(p,-axis) ? projected_cell(p-axis) : 0;
    if (a*d<=0 || abs(a)>=abs(d)) a=0;
    if (b*d<=0 || abs(b)>=abs(d)) b=0;
    return maturity(bubble_ceiling) * max(abs(a),abs(b)) / max(abs(d),1e-5);
}
// Enough for 768 cells; 24 of the 32 KB a group may share.
#define LANES 1024
groupshared float2 bounds[LANES];
groupshared float4 spans[LANES];
float3 surface_sum(int lane, int2 p, int2 axis, int count, float2 mass, float floor_gain) {
    bool active = lane < count;
    bool before = active && lane>0 && share_support(p,-axis);
    bool after = active && lane+1<count && share_support(p,axis);
    float4 v = float4(mass, before ? 0 : lane, after ? count-1 : lane);
    float2 limits = max(floor_gain,order_floor(p,axis));
    bounds[lane] = limits;
    spans[lane] = v;
    GroupMemoryBarrierWithGroupSync();
    [loop] for(int offset=1;offset<LANES;offset*=2) {
        if (lane-offset>=int(v.z)) limits.x=max(limits.x,bounds[max(0,lane-offset)].x);
        if (lane+offset<=int(v.w)) limits.y=max(limits.y,bounds[min(LANES-1,lane+offset)].y);
        float4 lo = spans[max(0,lane-offset)];
        float4 hi = spans[min(LANES-1,lane+offset)];
        if (lane>=offset) {
            v.xy += lo.xy;
            v.z = max(v.z,lo.z);
        }
        if (lane+offset<count) v.w=min(v.w,hi.w);
        GroupMemoryBarrierWithGroupSync();
        spans[lane] = v;
        bounds[lane] = limits;
        GroupMemoryBarrierWithGroupSync();
    }
    float2 sum = spans[int(v.w)].xy - (v.z>0 ? spans[max(0,int(v.z)-1)].xy : 0);
    return float3(sum,max(limits.x,limits.y));
}
[numthreads(LANES,1,1)]
void CS_BubbleRows(uint lane : SV_GroupIndex, uint3 group : SV_GroupID) {
    int2 p = int2(lane,group.x);
    float2 mass = 0;
    if (cell_q(p)>0) mass = float2(bubble_union(p),1);
    float3 totals = surface_sum(int(lane),p,int2(1,0),bubble_grid.x,mass,0);
    if (in_grid(p)) RowOut[p]=float4(totals,0);
}
[numthreads(LANES,1,1)]
void CS_BubbleColumns(uint lane : SV_GroupIndex, uint3 group : SV_GroupID) {
    int2 p = int2(group.x,lane);
    float3 row = in_grid(p) ? RowInput[p].xyz : 0;
    float3 totals = surface_sum(int(lane),p,int2(0,1),bubble_grid.y,row.xy,row.z);
    if (in_grid(p)) ColumnOut[p]=saturate(max(totals.z,totals.x/max(totals.y,1.0)));
}

Texture2D<float4> BubbleSamples : register(t2);
Texture2D<float> BubbleSupport : register(t3);

// Reconstruct support only on the current surface. A thing too thin for the four
// cells around it (a wire) takes the strength of the closest depth nearby. Without
// one it follows the picture's age. A cold start there would change with every
// wire that enters or leaves a cell.
float surface_power(int2 p,float q) {
    float2 at = (float2(p) - (bubble_pitch >> 1)) / float(bubble_pitch);
    int2 base = int2(floor(at));
    float2 f = at - base;
    float mass = 0, weight = 0;
    [unroll] for (int j=0;j<=1;++j) [unroll] for (int i=0;i<=1;++i) {
        int2 t = clamp(base+int2(i,j),0,bubble_grid-1);
        float sample_q = BubbleSamples[t].x;
        float w = (i==0 ? 1-f.x : f.x) * (j==0 ? 1-f.y : f.y);
        if (sample_q>0 && relative_q(sample_q,q)<.06) {
            mass += w*BubbleSupport[t];
            weight += w;
        }
    }
    if (weight <= 0) {
        float closest = .25;
        mass = maturity(bubble_ceiling);
        weight = 1;
        [loop] for (int v=-2;v<=3;++v) [loop] for (int u=-2;u<=3;++u) {
            int2 t = base+int2(u,v);
            float s = in_grid(t) ? BubbleSamples[t].x : 0;
            if (s > 0 && relative_q(s,q) < closest) {
                closest = relative_q(s,q);
                mass = BubbleSupport[t];
            }
        }
    }
    return lerp(.45,1.0,saturate(mass/max(.00001,weight)));
}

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
    if (any(p >= depth_size) || held(p) || excluded(p,depth_size)) return;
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
    uint before = 0, all_of_them = 0, pixels = 0;
    [loop] for (int i = 0; i < kNears; ++i) {
        all_of_them += Gauged[i];
        pixels += Gauged[kNears + i];
        if (i < hands) before += Gauged[i];
    }
    int bins = before * 2 >= all_of_them ? hands : kNears;
    // A close layer can occupy either side of the 95th percentile without
    // any change in the world. Find the empty depth interval separating it
    // from the scene. Require the world to carry the focus quantile in BOTH
    // distributions. A wall filling the view must still move convergence.
    uint world = 0, area = 0;
    int last = -1;
    [loop] for (int j = 0; j < bins; ++j) {
        if (!Gauged[j]) continue;
        if (last > 0 && j - last >= ceil(log2(kInHands) * kPerOctave) &&
            float(world) >= float(all_of_them) * kBehind && float(area) >= float(pixels) * kBehind) {
            bins = last + 1;
            break;
        }
        world += Gauged[j];
        area += Gauged[kNears + j];
        last = j;
    }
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

// No depth SRV is bound on the flat path. A reused slot may contain an
// unrelated map (even invalid float data). Do not sample it in either eye.
Texture2D<float4> FlatColour : register(t0);
RWTexture2D<float4> FlatLeft : register(u0);
RWTexture2D<float4> FlatRight : register(u1);
[numthreads(8, 8, 1)]
void CS_Flat(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= uint2(size))) return;
    float4 colour = float4(FlatColour[id.xy].rgb, 1);
    FlatLeft[id.xy] = colour;
    FlatRight[id.xy] = colour;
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
Texture2D<float4> EdgeColour : register(t4);
RWStructuredBuffer<uint> PowerTotals : register(u2);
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

// The depth pixel centres do not fall on the same grid as the final
// colour. Only reconsider a pixel between two measured surfaces. A colour
// edge alone (text, reflection, texture) can never introduce a new step.
float3 edge_rgb(int2 p) {
    return scrgb_guide(EdgeColour[clamp(p,0,size-1)].rgb);
}
float edge_error2(float3 a,float3 b) {
    float3 delta=a-b;
    return dot(delta,delta);
}
float edge_vote(int2 p,int2 axis,int2 lhs,int2 rhs,out float separation) {
    float3 l=edge_rgb(lhs),r=edge_rgb(rhs),c=edge_rgb(p);
    separation=edge_error2(l,r);
    float yes=max(edge_error2(c,r),edge_error2(edge_rgb(p+axis),r));
    return min(separation,edge_error2(c,l))-4.*yes;
}
void check_side(int2 p,int2 z,int2 axis,float here,float other,float d,
                inout float confidence,inout float chosen) {
    float gap=abs(here-other);
    if (gap<=step_px || abs(d-here)>.2*gap) return;
    int2 next=z+axis;
    if (any(next<0) || any(next>=depth_size)) return;
    if (Closed[z].y!=Closed[next].y) return;
    float a=true_disparity(z-axis),b=true_disparity(next+axis);
    // Thin bars and sloping walls keep the original reconstruction.
    if (!is_step(a,here,other,b) || max(abs(here-a),abs(other-b))>.25*gap) return;
    // Compare the actual pixel to colours just inside both surfaces,
    // with an extra vote from its immediate neighbour across the step.
    float2 scale=float2(size)/float2(depth_size);
    float2 boundary=(float2(z)+.5+.5*float2(axis))*scale;
    float2 offset=float2(axis)*scale*.95;
    int2 lhs=int2(floor(boundary-offset)),rhs=int2(floor(boundary+offset));
    if (axis.x!=0) { lhs.y=p.y; rhs.y=p.y; }
    else { lhs.x=p.x; rhs.x=p.x; }
    float separation;
    float merit=edge_vote(p,axis,lhs,rhs,separation);
    // A one-pixel highlight may cross the contour and hide it. Only take
    // the neighbours' decision if the two planes continue on both sides
    // and both independent colour comparisons prefer the same move.
    [branch] if (separation<.002 || merit>confidence) {
        int2 t=axis.yx;
        float s1,s2;
        float v1=edge_vote(p+t,axis,lhs+t,rhs+t,s1);
        float v2=edge_vote(p-t,axis,lhs-t,rhs-t,s2);
        if (max(abs(true_disparity(z+t)-here),abs(true_disparity(next+t)-other))>=step_px) v1=0.;
        if (max(abs(true_disparity(z-t)-here),abs(true_disparity(next-t)-other))>=step_px) v2=0.;
        // Even a strong change needs one supporter along the contour.
        merit=separation<.002 ? min(v1,v2) : min(merit,max(v1,v2));
    }
    if (merit>confidence) { confidence=merit; chosen=other; }
}

float guided_step(int2 p,float2 at,float d) {
    int2 z=clamp(int2(floor(at+.5)),0,depth_size-1);
    int2 direction=int2(at.x>=z.x ? 1 : -1,at.y>=z.y ? 1 : -1);
    int2 x=int2(direction.x,0),y=int2(0,direction.y);
    float here=true_disparity(z);
    float dx=true_disparity(z+x),dy=true_disparity(z+y);
    float confidence=.008,chosen=d;
    [branch] if (max(abs(here-dx),abs(here-dy))>step_px) {
        if (depth_size.x<size.x) check_side(p,z,x,here,dx,d,confidence,chosen);
        if (depth_size.y<size.y) check_side(p,z,y,here,dy,d,confidence,chosen);
    }
    return chosen;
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
        if (all(depth_size<=size) && !(bubble_options&4095)) d=guided_step(p,at,d);
    }
    // SyLC's comfort knee, on the side that can grow without bound: exact up
    // to soft_px, then approaching hard_px without ever reaching it.
    float original_d = d;
    d = compressed(d);
    float before_power = d;
    int2 there = int2((p + 0.5) * float2(depth_size) / float2(size));
    float own = Closed[clamp(there, 0, depth_size - 1)].y;
    if (bubble_enabled && own == 0) {
        float current_q = Plane[0] * (1.0 + original_d / max(1e-8,relief_px));
        // A monotone extra compression in front of the screen. The same
        // bounded command goes to the matte and to both projections.
        d = local_comfort(d) * returning_power(p,surface_power(p,current_q));
        // Same bounded scale for both eyes, after the patch return cap.
        d *= 1.0 - .16 * scanner_damping;
    }
    uint mask=bubble_options&4095;
    float gain = 1.0;
    // The current mask can cover two independently cooling surfaces.
    // The nearer boundary wins, including for tiles meeting at a corner.
    [loop] while(mask) {
        gain = min(gain,border_ramp(p,firstbitlow(mask)));
        mask &= mask-1;
    }
    d = framed_disparity(d * gain, p.x);
    if ((bubble_options & 8192) && (p.x&15)==8 && (p.y&15)==8) {
        uint at=3*tile_index(p,size);
        InterlockedAdd(PowerTotals[at],1);
        InterlockedAdd(PowerTotals[at+1],uint(round(abs(framed_disparity(before_power,p.x))*64)));
        InterlockedAdd(PowerTotals[at+2],uint(round(abs(d)*64)));
    }
    DispOut[p] = d;
    HeldOut[p] = own;
}

// ---- steps and matte ----------------------------------------------------------
Texture2D<float> Disp : register(t0);
Texture2D<float4> Colour : register(t1);
RWTexture2D<float4> NearOut : register(u0);   // near layer, its cover
RWTexture2D<float4> OwnOut : register(u1);    // the pixel's own layer, background slope code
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
    [loop] for (int i = 0; i < soft_reach() && !any(way); ++i) {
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
// soft_reach() pixels on, without crossing another step.
float3 side_colour(int2 p, int2 way) {
    float3 last = Colour[clamp(p, 0, size - 1)].rgb, sum = 0.0;
    float count = 0.0;
    int from = soft_reach(), length = 0;
    // A smaller depth misplaces the contour at the other end of this side as well:
    // the colours taken must be as far from that one.
    bool unsure = edge_slack() > 0;
    int to_end = unsure ? 2 * from + 2 : from + 2;
    bool ended = false;
    [loop] for (int k = 1; k <= to_end; ++k) {
        int2 to = p + way * k;
        ended = ended || outside(to) || step_towards(to - way, way);
        if (!ended) {
            last = Colour[clamp(to, 0, size - 1)].rgb;
            length = k;
            if (k >= from && k <= from + 2) { sum += last; count += 1.0; }
        }
    }
    float3 mean = count > 0.0 ? sum / max(count, 1.0) : last;
    // The side ends before that: a spike, a strip of sky between two strands. Its
    // middle is as far from both contours as one can be.
    float3 middle = 0.5 * (Colour[clamp(p + way * (length >> 1), 0, size - 1)].rgb +
                           Colour[clamp(p + way * ((length + 1) >> 1), 0, size - 1)].rgb);
    return unsure && ended ? middle : mean;
}

// With a smaller depth the near side may reach, along a row, well past what is
// near in the picture: a strand a few pixels wide under a branch whose depth came
// a row too low. The colours side_colour() reads are then the far side's, and the
// strand would be left behind. The pixels right at the step are the other
// estimate; of the two, the one further from the far colour is the purer.
float3 near_colour(int2 p, int2 way, float3 standard, float3 far_ref) {
    float3 sum = Colour[clamp(p, 0, size - 1)].rgb;
    float count = 1.0;
    bool ended = false;
    [loop] for (int k = 1; k <= 2; ++k) {
        int2 to = p + way * k;
        ended = ended || outside(to) || step_towards(to - way, way);
        if (!ended) { sum += Colour[clamp(to, 0, size - 1)].rgb; count += 1.0; }
    }
    float3 close = sum / count;
    return distance(close, far_ref) > distance(standard, far_ref) ? close : standard;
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
    // The full signed FP16 range, including scRGB highlights above 1.
    float3 sum = 0.0, lo = 65504.0, hi = -65504.0;
    float count = 0.0;
    [unroll] for (int j = -1; j <= 1; ++j) {
        [unroll] for (int i = -1; i <= 1; ++i) {
            int2 t = p + int2(i, j) * soft_reach();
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
    int2 first = p + int2(dir * (soft_reach() + 1), 0);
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
            // A smaller depth misplaces a lying contour by a row or two: along the
            // row that is several pixels, more than a soft edge is ever wide, and
            // the near colour found there would be left to the far side. The step
            // is close by along the column: that is where it is read.
            bool closer = edge_slack() > 0 && k > edge_slack() && column_k < k;
            if (level || closer) { way = column_way; k = column_k; }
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
        // A misplaced contour shows by half the height of its step. Under a couple
        // of pixels nothing would be gained, and a texture or a piece of interface
        // lying across a fold of the ground would be torn between its two sides.
        float slack = edge_slack() * smoothstep(2.0, 5.0, abs(disp(other) - disp(own)));
        int unsure = int(round(slack));
        // What lies beyond a near pixel may be a hole the smaller depth left in
        // its own object: a slot no wider than a contour may be misplaced, and of
        // the object's colour. Its far colour is read around it, as the pixels of
        // the slot do for themselves.
        [branch] if (unsure > 0 && is_near && disp(own) - disp(other) > 4 * matte_reach) {
            int slot = opening_width(other, -way);
            if (slot > 0 && slot <= 2 * unsure) far_ref = background_colour(other, far_ref);
        }
        [branch] if (unsure > 0)
            near_ref = is_near ? near_colour(own, -way, near_ref, far_ref)
                               : near_colour(other, way, near_ref, far_ref);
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
        // With a smaller depth the step itself may lie anywhere within edge_slack()
        // of where it was found: up to there a pixel's own colour says which side
        // it is on, whatever the ragged contour does in between.
        [loop] for (int i = 0; i <= k; ++i) {
            float3 at = Colour[clamp(own - way * i, 0, size - 1)].rgb;
            cover = saturate(dot(at - far_ref, contrast) / max(energy, 1.5e-5));
            if (i >= unsure || i == k) share = min(share, is_near ? 1.0 - cover : cover);
        }
        // Alike colours say nothing, and nothing shows either: 10..30 codes.
        // An HDR picture is light itself: in a dark scene a contour as plain as
        // day is a tenth of that, and no code at all. There the two sides are
        // told apart by how many times brighter one is than the other.
        float level = max(length(near_ref), length(far_ref));
        float trust = max(smoothstep(0.039, 0.118, sqrt(energy)),
                          smoothstep(0.10, 0.30, sqrt(energy) / (level + 0.004)));
        // With a smaller depth the step itself is that uncertain: as far as it may
        // be misplaced, a pixel of the other side's colour is the other side.
        float allow = trust * (1.0 - smoothstep(1.0 + slack, matte_reach + slack, k + 0.5));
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
    // The optional direction fit is expensive. Under sustained GPU pressure
    // use the horizontal reconstruction, with the same depth and visibility.
    [branch] if (matte_reach >= 3 && (info & kFarEdge) && k == 0 &&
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
RWTexture2D<float4> EyeOut : register(u0);   // a = 1 - share of invention

static const float kNone = -1e9;

// How much of the near layer is left `k` pixels outwards from its edge pixel
// `n`: its own cover first, then what the far pixels carry of it.
float cover_outwards(int n, int dir, int k, int y) {
    int x = n + dir * k;
    if (x < 0 || x >= size.x || k > soft_reach()) return 0.0;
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
            abs(disp(t - dir * soft_reach() * kRow) - d) <= step_px)
            return lerp(Own[t].rgb, Own[t + kColumn].rgb, frac(y));
    }
    return fallback;
}

// Only called for a ray without a visible hit. A short strip of background
// between two foreground strands must not repeat across a whole opening.
// Accept vertical support only on the same surface, on BOTH sides of this
// row. Preserve genuine texture when those witnesses disagree. Work in
// linear colour without clipping HDR highlights or negative channels.
float3 supported_background(int2 t, float depth, float3 c, float along) {
    int2 up=t-kColumn, down=t+kColumn;
    if (outside(up) || outside(down)) return c;
    if (abs(disp(up)-depth)>step_px || abs(disp(down)-depth)>step_px ||
        abs(disp(t)-depth)>step_px) return c;
    if (((Info[up] | Info[down]) & kNearEdge) ||
        ((Info[up] & (kFarEdge|kLent)) && Near[up].a>.25) ||
        ((Info[down] & (kFarEdge|kLent)) && Near[down].a>.25)) return c;
    float3 a=Own[up].rgb, b=Own[down].rgb;
    float3 mid=.5*(a+b);
    float3 err=c-mid, delta=a-b;
    float floor2=.00012+.0009*dot(mid,mid);
    float inconsistent=dot(err,err)/(floor2+dot(delta,delta));
    return lerp(c,mid,smoothstep(1.,4.,inconsistent)*smoothstep(1.,3.,along));
}

// Continue a surface past its last pixel n (dir leads into it).
float3 reflected(int n, int dir, float along, int y) {
    int run = 0, wanted = min(int(ceil(along)), 2 * reach);
    bool whole = true;
    [loop] for (; run < wanted && whole; ++run) {
        int gap = dir > 0 ? n + run : n - run - 1;
        whole = gap >= 0 && gap < size.x - 1 && (Info[int2(in_row(gap), y)] & kStep) == 0;
    }
    if (!whole) --run;
    // Let a narrow strip tend towards its centre, instead of carrying
    // the opposite silhouette or tiling across the entire opening.
    float at = n + dir * min(along,float(run)) *
               (1.-.5*saturate((along-run)/max(1.,float(run))));
    int m = int(floor(at));
    float3 c=lerp(Own[int2(in_row(m), y)].rgb, Own[int2(in_row(m + 1), y)].rgb,
                  saturate(at - m));
    [branch] if (along>1.)
        c=supported_background(int2(in_row(int(round(at))),y),disp(int2(n,y)),c,along);
    return c;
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

// Eight neighbouring eye rays share a conservative projected bound per row.
// Track lent samples separately. A step may be needed on either side of a gap.
// Continuous segments outside this packet cannot shade any of its rays.
groupshared int4 eye_bounds[64];
int2 visible_span(int2 p, int lo, int hi, float half_eye) {
    int lane = p.x & 7, row = (p.y & 7) * 8, start = p.x - lane;
    // Even padded lanes participate in the barrier. No image access goes out of range.
    int y = min(p.y, size.y - 1);
    int end = min(start + 7 + hi, size.x - 2);
    // xy bounds ordinary hits and step witnesses, zw the additive lent layer.
    int4 r = int4(size.x, -1, size.x, -1);
    [loop] for (int j = max(start - lo, 0) + lane; j <= end; j += 8) {
        uint flags = Info[int2(j, y)];
        float a = j + half_eye * Disp[int2(j, y)];
        float b = j + 1 + half_eye * Disp[int2(j + 1, y)];
        if (flags & kLent) {
            r.zw = int2(min(r.z, j), max(r.w, j));
        }
        if ((flags & kStep) || (a <= start + 7 && b >= start && a < b)) {
            r.xy = int2(min(r.x, j), max(r.y, j));
        }
    }
    eye_bounds[row + lane] = r;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (int i = 0; i < 8; ++i) {
        int4 other = eye_bounds[row + i];
        r.xz = min(r.xz, other.xz);
        r.yw = max(r.yw, other.yw);
    }
    int first = max(p.x - lo, 0), last = min(p.x + hi, size.x - 2);
    // Seed a closest hit with the local disparity. A certified opaque hit
    // bounds all ordinary hits behind it, because d = (x - source) / half_eye.
    // A step can reach matte_reach + 1 beyond either endpoint. Once there
    // is a solid, a farther step cannot be needed to fill a gap. Keep
    // one additional segment for shared endpoints. Never clip lent colour
    // this way: it accumulates weights before testing the nearest depth.
    int n = int(floor(p.x - half_eye * disp(p)));
    if (n >= first && n <= last) {
        int2 t = int2(n, y);
        float a = n + half_eye * Disp[t];
        float b = n + 1 + half_eye * Disp[t + kRow];
        if (a <= p.x && p.x <= b && b > a &&
            !(Info[t] & (kStep | kNearEdge)) && !(Info[t + kRow] & kNearEdge)) {
            if (eye_sign > 0) r.y = min(r.y, n + soft_reach() + 2);
            else r.x = max(r.x, n - soft_reach() - 2);
        }
    }
    return int2(max(first, min(r.x, r.z)), min(last, max(r.y, r.w)));
}

// Compare reconstructions at the same projected position. Adjacent rays
// can start from different source columns at a ragged silhouette. Store
// only uncovered rays, never let a measured foreground lend its colour.
// Cross thread-group boundaries through a separate immutable surface.
// The sentinel is outside the entire possible disparity range.
static const float kCovered=4096.;
RWTexture2D<float4> GapOut : register(u1);
Texture2D<float4> Openings : register(t5);
[numthreads(8,8,1)]
void CS_Openings(uint3 tid : SV_DispatchThreadID) {
    int2 p=int2(tid.xy);
    if (any(p>=size) || p.y==0 || p.y==size.y-1) return;
    float4 centre=Openings[p];
    if (centre.w==kCovered) return;
    float4 a=Openings[p-kColumn],b=Openings[p+kColumn];
    if (abs(a.w-centre.w)>step_px || abs(b.w-centre.w)>step_px) return;
    float3 mid=.5*(a.rgb+b.rgb),delta=a.rgb-b.rgb,err=centre.rgb-mid;
    float relative=dot(err,err)/(.00012+.0009*dot(mid,mid)+dot(delta,delta));
    if (relative>1.) EyeOut[p]=float4(lerp(centre.rgb,mid,smoothstep(1.,4.,relative)),0.);
}

void render_eye(int2 p, bool exhaustive) {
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

    // D is in [-relief_px, hard_px]. In economy mode each half of the
    // search needs only its signed displacement plus the matte and rounding
    // guard. A single bound for both sides would waste work near infinity.
    int behind = int(ceil(0.5 * relief_px)) + soft_reach() + 2;
    int ahead = int(ceil(0.5 * hard_px)) + soft_reach() + 2;
    int lo = matte_reach < 3 ? (eye_sign > 0 ? ahead : behind) : reach;
    int hi = matte_reach < 3 ? (eye_sign > 0 ? behind : ahead) : reach;
    int2 span = int2(max(p.x - lo, 0), min(p.x + hi, size.x - 2));
    if (!exhaustive) span = visible_span(p, lo, hi, half_eye);
    if (any(p>=size)) return;
    // An empty span still needs the ordinary gap fallback.
    const int first = min(span.x, size.x - 1), last = span.y;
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
                // A smaller depth leaves holes in a thin object: two strands of it,
                // a few pixels of far depth in between. Each strand fades out over
                // the other one. At one same depth the greater cover is the
                // object's, not whichever strand is a hundredth of a pixel nearer.
                float same = edge_slack() > 0 ? step_px : 0.0;
                if (o >= 0.0 && o < soft_reach() + 1 && dn > edge_d - same) {
                    int k = int(o);
                    float a0 = cover_outwards(n, dir, k, p.y);
                    float a1 = cover_outwards(n, dir, k + 1, p.y);
                    float a = lerp(a0, a1, o - k);
                    if (a > 0.004 && (dn > edge_d + same || a > edge_a)) {
                        float3 c0 = Near[int2(in_row(n + dir * k), p.y)].rgb;
                        float3 c1 = Near[int2(in_row(n + dir * (k + 1)), p.y)].rgb;
                        edge_d = max(edge_d, dn);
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
    float invented = 0.0, background=kCovered;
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
        if (any(known)) {
            int2 far_px=int2(from_left ? gap_px.x : gap_px.y,p.y);
            // A measured oblique line crosses the opening at a different
            // height in each column. Its peak is not an isolated echo.
            float direction=round(Own[far_px].a*255.);
            if (direction==0. || direction==5.) background=disp(far_px);
        }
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
    GapOut[p]=invented==1. ? float4(colour,background) : float4(0.,0.,0.,kCovered);
    EyeOut[p] = float4(colour, 1.0 - invented);
}

[numthreads(8, 8, 1)]
void CS_Eye(uint3 id : SV_DispatchThreadID) {
    render_eye(int2(id.xy), false);
}

// Bench oracle. Same shading and composition, with the original full interval.
[numthreads(8, 8, 1)]
void CS_EyeExhaustive(uint3 id : SV_DispatchThreadID) {
    render_eye(int2(id.xy), true);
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
