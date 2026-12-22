// Recover small pieces of interface baked into the picture. Only the
// current picture supplies output colours. History only tests stability.
#include "guide.hlsl"
cbuffer HudParams : register(b0) {
    int2 size;
    int2 zSize;
    int radius;
    int reversed;
    int first;
    int countPixels;
    int blind;          // no depth with this picture: every surface is as far
    uint tick;              // pictures seen
    int hdr;
    int textEnabled;
};
Texture2D<float4> Whole : register(t0);
Texture2D<float> Z : register(t1);
Texture2D<uint4> Evidence : register(t2);
Texture2D<uint> Region : register(t3);
Texture2D<float4> Scene : register(t4);

// All classifiers, including the packed vote counters and temporal history,
// use the same bounded picture. Convert only once for all the neighbour taps.
RWTexture2D<unorm float4> GuideOut : register(u0);
[numthreads(8,8,1)]
void Guide(uint3 tid : SV_DispatchThreadID) {
    if (any(tid.xy>=uint2(size))) return;
    GuideOut[tid.xy]=float4(scrgb_guide(Whole[tid.xy].rgb),1);
}

float light(float3 rgb) {
    // Keep saturated cyan, yellow and orange counters visible.
    return .55*max(rgb.r,max(rgb.g,rgb.b)) + .45*dot(rgb,float3(.25,.5,.25));
}
float value(int2 p) { return light(Whole[clamp(p,0,size-1)].rgb); }
RWTexture2D<unorm float> TextOut : register(u0);
[numthreads(8,8,1)]
void TextSample(uint3 tid : SV_DispatchThreadID) {
    if (all(tid.xy<uint2(size))) TextOut[tid.xy]=value(tid.xy);
}
float q(int2 p) {
    if (blind) return 1;
    uint2 z = uint2((2*clamp(p,0,size-1)+1)*zSize)/uint2(2*size);
    float d = Z[z];
    return reversed ? d : 1-d;
}
float relative(float a, float b) { return abs(a-b)/max(.0001,max(a,b)); }

// A narrow stroke has *opposite* gradients across it. Reject thin objects
// with their own depth silhouette. A single world edge is not a stroke.
bool stroke(int2 p, int2 axis, float v, float sign) {
    float a = value(p-axis), b = value(p+axis);
    if (min((v-a)*sign,(v-b)*sign)<.245) return false;
    float d = q(p);
    return min(relative(q(p-axis),d),relative(q(p+axis),d)) < .12;
}

// Only strong, flat ink may seed a peripheral label on a single frame.
// Other hues need evidence that the strokes stay still while the scene moves.
bool ink_core(float3 rgb, bool bright) {
    float hi = max(rgb.r,max(rgb.g,rgb.b)), lo = min(rgb.r,min(rgb.g,rgb.b));
    return bright ? lo>.82 && hi-lo<.08 : hi<.12 && hi-lo<.035;
}
bool crisp(int2 p, int2 axis, float v) {
    float a = value(p-axis), b = value(p+axis);
    if (abs(a-b)>.06 || abs(v-a)<.42) return false;
    // A flat stroke continues along its tangent. Highlights, antialiasing
    // and semitransparent text must wait for temporal evidence instead.
    int2 tangent = int2(axis.y!=0,axis.x!=0);
    return max(abs(v-value(p-tangent)),abs(v-value(p+tangent)))<.009;
}
float distanceRGB(float3 a, float3 b) {
    float3 d = abs(a-b);
    return max(d.x,max(d.y,d.z));
}

// Opaque UI ink can be drawn over a textured or very light background.
// In that case the two flanks of a stroke need not have the same colour.
bool printed(float3 c) {
    return all(c>.973) || (min(c.g,c.b)>.85 && abs(c.g-c.b)<.08 && c.r<min(c.g,c.b)-.17);
}
bool amber(float3 c) {
    return c.r>.57 && c.g>.18 && c.b<.27 && c.r-c.g>.17 && c.g-c.b>.13;
}
// Antialiasing can be the brightest part of the reconstructed background
// if the search stops at the first non-white tap. Check whether a pixel
// is a mixture of adjoining opaque ink and the background beyond it.
bool printed_edge(int2 p,float3 c) {
    if (printed(c)) return true;
    if (light(c)<.3 || any(p<1) || any(p>=size-1)) return false;
    [loop] for (int i=0;i<8;++i) {
        int2 axis=i<2 ? int2(1,0) : i<4 ? int2(0,1) : i<6 ? int2(1,1) : int2(1,-1);
        if (i&1) axis=-axis;
        float3 ink=Whole[p-axis].rgb;
        if (!printed(ink)) continue;
        float3 b=Whole[p+axis].rgb, delta=ink-b;
        float a=dot(c-b,delta)/max(.002,dot(delta,delta));
        if (a>.09 && a<1.08 && distanceRGB(b,c)>.024 && distanceRGB(b+a*delta,c)<.095)
            return true;
    }
    return false;
}
bool slim(int2 p,int2 axis,float3 c) {
    if (min(distanceRGB(c,Whole[p-axis].rgb),distanceRGB(c,Whole[p+axis].rgb))<.115)
        return false;
    float d=q(p);
    return min(relative(q(p-axis),d),relative(q(p+axis),d))<.12;
}

RWTexture2D<uint4> EvidenceOut : register(u0);
// Each lane owns its coordinate throughout Scan. Use a typed R32 load and
// store, never read another lane's history while it is being replaced.
RWTexture2D<uint> Positions : register(u2);
Texture2D<uint> FixedInk : register(t5);
Texture2D<uint> Solid : register(t6);     // see Shape
groupshared uint travelVotes[16];
groupshared uint moving;

// A change of exposure is not a pan. Look for actual displaced colours
// with a common direction and distance around the stationary pixels.
void vote_motion(int2 p, float3 old) {
    float best = .036;
    int choice = -1;
    [unroll] for (int j=0;j<16;++j) {
        int2 axis = (j&2) ? int2(0,1) : int2(1,0);
        int2 u = p + axis*((j&1) ? -1 : 1)*(1<<(j>>2));
        if (all(u>=0) && all(u<size)) {
            float error = distanceRGB(old,Whole[u].rgb);
            if (error<best) { best=error; choice=j; }
        }
    }
    if (choice>=0) {
        uint prior;
        InterlockedAdd(travelVotes[choice],1,prior);
        if (prior==3) InterlockedOr(moving,1);
    }
}

bool tangent_match(int2 p, int2 axis, float3 c) {
    return min(distanceRGB(c,Whole[p-axis].rgb),distanceRGB(c,Whole[p+axis].rgb))<.035;
}

groupshared uint4 samples[64];
groupshared uint strokeLight[64];
groupshared uint accents[64];
[numthreads(8,8,1)]
void Scan(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint i : SV_GroupIndex) {
    int2 p = tid.xy;
    float3 c = Whole[clamp(p,0,size-1)].rgb;
    if (i<16) travelVotes[i]=0;
    if (!i) moving=0;
    uint oldPixel=first || any(p>=size) ? 0 : Positions[p];
    float3 before=float3((oldPixel>>uint3(0,8,16))&255)/255;
    float delta=distanceRGB(c,before);
    GroupMemoryBarrierWithGroupSync();
    // Sample one in four coordinates. Four agreeing votes are required.
    [branch] if (!first && !(i&9) && all(p<size) && delta>.075) vote_motion(p,before);
    GroupMemoryBarrierWithGroupSync();
    uint age=(oldPixel>>24)&7, axesFixed=0;
    bool fixedInk=false;
    [branch] if (!first && delta<=.016 && (moving || age) &&
                 all(p>=radius) && all(p<size-radius)) {
        bool sx=slim(p,int2(radius,0),c) && tangent_match(p,int2(0,1),c);
        bool sy=slim(p,int2(0,radius),c) && tangent_match(p,int2(1,0),c);
        age=(sx || sy) ? min(7u,age+moving) : 0;
        fixedInk=age>=3;
        if (fixedInk) axesFixed=uint(sx && !sy)+128*uint(sy && !sx);
    } else age=0;
    if (all(p<size)) {
        uint3 rgb=uint3(round(saturate(c)*255));
        // Retain the first colour in the run so slow fades cannot accrue
        // stability through a series of individually sub-threshold shifts.
        uint reference=age ? (oldPixel&0xffffff) : rgb.x|(rgb.y<<8)|(rgb.z<<16);
        // Learn can read this tile's motion after Scan has finished.
        bool stable=!first && delta<=.035;
        Positions[p]=reference|(age<<24)|(moving<<29)|(uint(stable)<<30)|(uint(fixedInk)<<31);
    }
    float v = light(c);
    bool bright = v >= .68;
    bool x = false, y = false;
    // Both axes need a complete neighbourhood. Clamped taps would make
    // diagonal stripes at a corner look like rows of perpendicular strokes.
    if (all(p>=radius) && all(p<size-radius) && (bright || v<=.25)) {
        float s = bright ? 1 : -1;
        x = stroke(p,int2(radius,0),v,s);
        y = stroke(p,int2(0,radius),v,s);
    }
    // Four byte counts: light X, light Y, dark X, dark Y.
    // A diagonal stripe often looks like a peak in *both* directions.
    // Require horizontal and vertical evidence from distinct strokes.
    uint votes = (uint(x && !y) + 256*uint(y && !x)) << (bright ? 0 : 16);
    uint mark = x || y ? 1u << (i&31) : 0;
    uint core = 0;
    if ((x || y) && ink_core(c,bright) &&
        ((x && crisp(p,int2(radius,0),v)) || (y && crisp(p,int2(0,radius),v))))
        core = bright ? 1 : 128;
    samples[i] = uint4(votes,i<32 ? mark : 0,i>=32 ? mark : 0,uint(round(255*v))+(core<<14));
    uint type=0;
    if (printed(c) && all(p>=radius) && all(p<size-radius) &&
        min(distanceRGB(c,Whole[p+int2(1,0)].rgb),distanceRGB(c,Whole[p+int2(0,1)].rgb))<.016) {
        int r=max(2,int((uint(radius)*2u+1u)/3u));
        bool sx=slim(p,int2(r,0),c), sy=slim(p,int2(0,r),c);
        type=uint(sx && !sy)+128*uint(sy && !sx);
    }
    strokeLight[i] = (mark ? uint(round(127*v)) : 0) | (type<<13);
    accents[i]=uint(amber(c))+(axesFixed<<7);
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint step=32;step>0;step>>=1) {
        if (i<step) {
            samples[i].xw += samples[i+step].xw;
            samples[i].yz |= samples[i+step].yz;
            strokeLight[i] += strokeLight[i+step];
            accents[i] += accents[i+step];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (i==0) {
        uint4 now = samples[0];
        uint confidence = 0;
        uint mean = ((now.w&16383)+32)>>6;
        uint pixels = countbits(now.y)+countbits(now.z);
        uint ink = (strokeLight[0]&8191)/max(1u,pixels);
        bool sameStrokes=false;
        if (!first && (now.y|now.z)) {
            uint4 old = Evidence[group.xy];
            // Keep all 64 coordinates distinct. A shift by four rows must
            // not look like stable lettering. Ignore very sparse matches.
            uint2 overlap = countbits(old.yz & now.yz), either = countbits(old.yz | now.yz);
            if (overlap.x+overlap.y>=4 && (overlap.x+overlap.y)*5 >= (either.x+either.y)*4 &&
                abs(int(ink)-int((old.w>>22)&127))<=2 &&
                ((old.x & 0x7f7fu)!=0) == ((now.x & 65535u)!=0)) {
                sameStrokes=true;
                // A global exposure change moves the ink as well. Only a
                // changing background behind steady ink supports a label.
                bool changed = abs(int(mean)-int(old.w&255))>5;
                confidence = min(3u,((old.w>>29)&3)+uint(changed));
            }
        }
        // There is no single code for white ink in HDR. Sunlit texture can
        // meet the spatial test alone. Require a second original with the
        // same strokes before letting these tiles seed a peripheral label.
        // Keep the measurements for the next comparison, including on cuts.
        if (hdr && !sameStrokes) now.w &= 16383u;
        // Two bits retain the old temporal threshold. The two unused high
        // bits in the counters carry stationary X/Y stroke nominations.
        now.w = mean | ((now.w>>14)<<8) | (ink<<22) | (confidence<<29) |
                (uint((accents[0]>>14)>=2)<<31);
        // A byte count tops out at 64. The high bits can identify tiles
        // containing printed strokes or a possible key legend.
        uint2 axes=(strokeLight[0]>>uint2(13,20))&127;
        if (hdr && !sameStrokes) axes=0;
        now.x |= (axes.x>=3 ? 128u:0u) | (axes.y>=3 ? 32768u:0u) |
                 (uint(((accents[0]>>7)&127)>=2)<<23) | (uint((accents[0]&127)>=3)<<31);
        EvidenceOut[group.xy] = now;
    }
}

// What the eye does with an interface: its colour stays while the surface
// behind it comes nearer or goes away. Solid shapes qualify as well as strokes.
// Ink holds the colour a pixel has kept, Behind the distance last seen there:
//   bits 0-9   log2 of the depth, 63 steps to an octave
//   bits 10-12 changes of depth since the pixel took this colour
//   bits 13-15 those where it also stood out against its neighbours
//   bit 16     a depth has been seen
//   bits 17-26 the same as bits 0-9, but it outlives the colour: it tells
//              that the scene moves, not that the pixel is an interface
//   bits 27-29 nearby pans while the colour held still, for text only
RWTexture2D<uint> Ink : register(u0);
RWTexture2D<uint> Behind : register(u1);
// Of each tile: recognised pixels, bits 0-6. Fully proven ones, 7-13. Those
// whose background changed, 14-20.
RWTexture2D<uint> AnchorsOut : register(u2);
Texture2D<uint> BehindIn : register(t2);
Texture2D<uint> Anchors : register(t3);
Texture2D<uint> Near : register(t4);
// Straight ahead of someone who walks, detail grows without leaving its place.
// Elsewhere it slides away long before the third change of depth.
//
// The map remembers, tile by tile, where an interface was recognised:
//   bits 0-7 trust (64 worth a look, 128 sure)   bits 8-23 its lightest ink
//   bit 24 a neighbour is worth a look: its next digit may come here
// A tile worth a look asks for one change only of what wears about that ink,
// except straight ahead.
Texture2D<uint> Map : register(t7);
static const uint kLook = 64, kSure = 128;
uint proof(int2 p, uint trust) {
    float2 d=float2(p)-.5*float2(size);
    float off=dot(d,d)/(float(size.y)*size.y);
    return off<.0022 ? 7 : trust>=kLook && off>.01 ? 1 : 3;
}
uint proof(int2 p) { uint m=Map[p>>3]; return proof(p,(m>>24) ? kLook : m&255); }
uint pack565(float3 c) {
    uint3 v=uint3(round(saturate(c)*float3(31,63,31)));
    return (v.x<<11)|(v.y<<5)|v.z;
}
float3 unpack565(uint v) { return float3(v>>11,(v>>5)&63,v&31)/float3(31,63,31); }

int distance_code(int2 p) { return int(clamp((log2(max(q(p),1.6e-5))+16)*63,0,1008)); }
// More than 12 %, here and all around. The jitter of temporal antialiasing
// moves a contour by one sample: one of these taps then still reads the old
// surface.
bool went_away(int2 p, int now, int before) {
    bool away=abs(now-before)>=10;
    [branch] if (away) {
        int2 r=int2(max(uint2(3,3),uint2(2*size+zSize-1)/uint2(max(zSize,1))+1));
        [unroll] for (int i=0;i<4;++i)
            away=away && abs(distance_code(p+(i&1 ? -1:1)*(i&2 ? int2(0,r.y):int2(r.x,0)))-before)>=10;
    }
    return away;
}
// Black ink cannot be told from a dark wall or from the bars of a film.
// Black all the way to the side of the screen: a bar beside the picture.
bool bar(int2 p, int2 axis) {
    int2 side=axis.x ? int2(axis.x>0 ? size.x-1:0,p.y) : int2(p.x,axis.y>0 ? size.y-1:0);
    [unroll] for (int i=0;i<5;++i) {
        float3 c=Whole[p+(side-p)*i/4.0].rgb;
        if (max(c.r,max(c.g,c.b))>.02) return false;
    }
    return true;
}
bool stands_out(int2 p, float3 c) {
    if (max(c.r,max(c.g,c.b))<.15) return false;
    [unroll] for (int i=0;i<8;++i) {
        int2 axis=(i&1 ? -1:1)*(i&2 ? int2(0,1):int2(1,0)), u=p+axis*(i&4 ? 2:1);
        if (all(u>=0) && all(u<size) && distanceRGB(c,Whole[u].rgb)>.1 && !bar(u,axis)) return true;
    }
    return false;
}

// One pixel in 64 tells whether the whole picture changed depth without moving:
// another buffer, or another near plane, for someone who stands still.
Texture2D<uint> InkIn : register(t3);
// 0: changed in place, 1: all that stand out, 2: changed in place, dark ones
// included, 3: tiles where Gather finds a proven interface.
RWTexture2D<uint> ShiftOut : register(u0);
[numthreads(8,8,1)]
void Compare(uint3 tid : SV_DispatchThreadID) {
    int2 p=8*tid.xy+4;
    if (any(p>=size)) return;
    float3 c=Whole[p].rgb;
    uint prior, before=BehindIn[p], ink=InkIn[p];
    bool clear=stands_out(p,c);
    if (clear) InterlockedAdd(ShiftOut[int2(1,0)],1,prior);
    if (((before>>16)&1) && distanceRGB(c,float3((ink>>uint3(0,8,16))&255)/255)<=.016 &&
        went_away(p,distance_code(p),int(before&1023))) {
        InterlockedAdd(ShiftOut[int2(2,0)],1,prior);
        if (clear) InterlockedAdd(ShiftOut[int2(0,0)],1,prior);
    }
}
// An interface is a small part of what stands out, the scene is nearly all.
// In the dark hardly anything does: there, a fifth of the picture decides.
Texture2D<uint> Shift : register(t4);
bool another_depth() {
    uint changed=Shift[int2(0,0)], all=uint(size.x>>3)*uint(size.y>>3);
    return (changed*3>=Shift[int2(1,0)] && changed*100>=all) || Shift[int2(2,0)]*5>=all;
}

groupshared uint anchorCount, travellingTiles;
[numthreads(8,8,1)]
void Learn(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint i : SV_GroupIndex) {
    int2 p=tid.xy;
    if (!i) anchorCount=travellingTiles=0;
    GroupMemoryBarrierWithGroupSync();
    // Opaque lettering can hide all motion inside its own 8x8 tile. Ask
    // up to two tiles away as well. Each moving tile already required four
    // local colour matches agreeing on displacement in Scan.
    if (textEnabled && !blind) {
        int2 tile=int2(group.xy)+int2(i%5u,i/5u)-2;
        if (i<25 && ((FixedInk[tile*8]>>29)&1)) InterlockedAdd(travellingTiles,1);
        GroupMemoryBarrierWithGroupSync();
    }
    [branch] if (all(p<size)) {
        float3 c=Whole[p].rgb;
        uint3 rgb=uint3(round(saturate(c)*255));
        bool lost=false;
        uint ink=first ? 0 : Ink[p], before=first ? 0 : Behind[p], past=before, prior;
        if (first || distanceRGB(c,float3((ink>>uint3(0,8,16))&255)/255)>.016) {
            Ink[p]=rgb.x|(rgb.y<<8)|(rgb.z<<16);
            past=0;
            lost=true;
        }
        [branch] if (!blind) {
            int now=distance_code(p);
            uint here=(1u<<16)|uint(now);
            bool unknown=!((before>>16)&1) || another_depth();
            if (unknown) past=(past&0xfc00)|here;
            else if (lost) past=here;
            else [branch] if (went_away(p,now,int(before&1023))) {
                uint changes=min(7u,((past>>10)&7)+1), seen=(past>>13)&7;
                // A wall passing by bright details has a contrast now and then.
                seen=stands_out(p,c) ? min(7u,seen+1) : seen-min(seen,1u);
                past=(seen<<13)|(changes<<10)|here;
            }
            uint scene=(before>>17)&1023;
            if (unknown) scene=here&1023;
            else [branch] if (went_away(p,now,int(scene))) {
                InterlockedAdd(anchorCount,1u<<14,prior);
                scene=here&1023;
            }
            // This evidence belongs to the individual pixel. Lose it as
            // soon as its original colour moves, even within a known word.
            uint pans=lost || !textEnabled ? 0 :
                min(7u,((before>>27)&7)+uint(travellingTiles>=2));
            past=(past&0x1ffff)|(scene<<17)|(pans<<27);
        } else past&=0xffff;     // the next depth may be of another scene
        Behind[p]=past;
        uint seen_=(past>>13)&7;
        if (seen_>=proof(p)) InterlockedAdd(anchorCount,seen_>=proof(p,0) ? 129u:1u,prior);
    }
    GroupMemoryBarrierWithGroupSync();
    if (!i) AnchorsOut[group.xy]=anchorCount;
}

// 1: enough proven pixels around this tile. 2: something to fill between.
// 4: enough of those that changed once only, where the map says to look.
// The OCR worker supplies *locations*, not a stencil. For each small run
// compare the original sampled strokes with this new, unprojected frame.
Texture2D<float> TextReference : register(t3);
Texture2D<uint4> TextBoxes : register(t4);
RWTexture2D<uint> TextMaskOut : register(u0);
groupshared uint3 textVotes[128];
groupshared int4 textShift[128];

float text_axis(int2 p,int2 axis,float centre) {
    float a=centre-TextReference[clamp(p-axis,0,size-1)];
    float b=centre-TextReference[clamp(p+axis,0,size-1)];
    return a*b>0 ? (a>0 ? min(a,b) : max(a,b)) : 0;
}

// 0 background, 1 old ink, 2 aligned, 3 aligned with independent evidence.
uint text_vote(int2 p,int reach) {
    float then=TextReference[p];
    float x=text_axis(p,int2(reach,0),then), y=text_axis(p,int2(0,reach),then);
    if (max(abs(x),abs(y))<.16) return 0;
    // The background inside the word may itself be rich in edges. Count a
    // stroke only if another sample next to it shares its ink.
    float flat=1;
    [unroll] for (int i=0;i<4;++i) {
        int2 d=(i&1 ? -1:1)*(i&2 ? int2(0,1):int2(1,0));
        flat=min(flat,abs(TextReference[clamp(p+d,0,size-1)]-then));
    }
    if (flat>.065) return 0;
    uint history=FixedInk[p];
    float now=value(p);
    if (!(history&(1u<<30)) || abs(now-then)>.075) return 1;
    int2 axis=abs(x)>=abs(y) ? int2(reach,0) : int2(0,reach);
    float polarity=(abs(x)>=abs(y) ? x:y)>0 ? 1 : -1;
    if (min((now-value(p-axis))*polarity,(now-value(p+axis))*polarity)<.105) return 1;
    // Ink embossed on its own surface (wire, foliage, raised letters).
    float z=q(p);
    if (min(relative(q(p-axis),z),relative(q(p+axis),z))>=.12) return 1;
    uint changes=(BehindIn[p]>>10)&7, pans=(BehindIn[p]>>27)&7;
    return (changes>=1 || pans>=3) ? 3 : 2;
}

void text_mark(int2 p) {
    // One pixel of antialiasing. Runs may overlap and straddle 32-bit words.
    int block=p.x>>5;
    uint bit=1u<<(p.x&31);
    [unroll] for (int dy=-1;dy<=1;++dy) {
        int y=p.y+dy;
        if (y<0 || y>=size.y) continue;
        InterlockedOr(TextMaskOut[int2(block,y)],bit|(bit<<1)|(bit>>1));
        if (bit==1 && block>0) InterlockedOr(TextMaskOut[int2(block-1,y)],0x80000000u);
        if (bit==0x80000000u && p.x+1<size.x) InterlockedOr(TextMaskOut[int2(block+1,y)],1u);
    }
}

[numthreads(128,1,1)]
void TextMatch(uint3 group : SV_GroupID,uint lane : SV_GroupIndex) {
    uint4 box=TextBoxes[uint2(group.x,0)];
    uint w=box.z-box.x, h=box.w-box.y, area=w*h;
    int reach=clamp(int(h/5u),3,radius+2);
    uint3 votes=0;
    int4 shift=0;
    [loop] for (uint i=lane;i<area;i+=128) {
        int2 p=int2(box.xy+uint2(i%w,i/w));
        uint vote=text_vote(p,reach);
        votes+=uint3(vote>0,vote>=2,vote==3);
        // A one-pixel pan still overlaps most of a bold letter. Veto a run
        // if matching the sampled ink one pixel away is noticeably better.
        [branch] if (vote) {
            float ref=TextReference[p];
            float4 adjacent=float4(value(p+int2(1,0)),value(p-int2(1,0)),
                                   value(p+int2(0,1)),value(p-int2(0,1)));
            shift+=int4(abs(adjacent-ref)<.055)-int(abs(value(p)-ref)<.055);
        }
    }
    textVotes[lane]=votes;
    textShift[lane]=shift;
    GroupMemoryBarrierWithGroupSync();
    [unroll] for (uint stride=64;stride;stride>>=1) {
        if (lane<stride) {
            textVotes[lane]+=textVotes[lane+stride];
            textShift[lane]+=textShift[lane+stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    uint3 allVotes=textVotes[0];
    // At rest a sign and a HUD are indistinguishable. A few matching
    // letters in a displaced word are insufficient to keep that word.
    if (allVotes.z<6 || allVotes.z*5<allVotes.y || allVotes.z*6<allVotes.x ||
        allVotes.y*5<allVotes.x*2 ||
        any(textShift[0]*20>int(allVotes.x))) return;
    [loop] for (uint j=lane;j<area;j+=128) {
        int2 p=int2(box.xy+uint2(j%w,j/w));
        if (text_vote(p,reach)>=2) text_mark(p);
    }
}

RWTexture2D<uint> NearOut : register(u0);
RWTexture2D<uint> SeenOut : register(u1);       // see ShiftOut
[numthreads(8,8,1)]
void Gather(uint3 tid : SV_DispatchThreadID) {
    int2 t=tid.xy, tiles=(size+7)>>3;
    if (any(t>=tiles)) return;
    uint2 around=0;
    [unroll] for (int j=-1;j<=1;++j) [unroll] for (int i=-1;i<=1;++i)
        around+=(Anchors[t+int2(i,j)]>>uint2(7,0))&127;
    uint sides=0;
    int reach=radius+2;
    [loop] for (int k=0;k<=reach;++k) {
        sides|=uint((Anchors[t-int2(k,0)]&127)>0) | (uint((Anchors[t+int2(k,0)]&127)>0)<<1) |
               (uint((Anchors[t-int2(0,k)]&127)>0)<<2) | (uint((Anchors[t+int2(0,k)]&127)>0)<<3);
    }
    NearOut[t]=uint(around.x>=6) | (uint((sides&3)==3 || (sides&12)==12)<<1) |
             (uint(around.y>=32)<<2);
    uint prior;
    if (((Anchors[t]>>7)&127)>=3 && around.x>=6) InterlockedAdd(SeenOut[int2(3,0)],1,prior);
}

bool recognised(int2 p) {
    if (any(p<0) || any(p>=size)) return false;
    uint seen=(BehindIn[p]>>13)&7;
    if (seen>=proof(p,0)) return (Near[p>>3]&5)!=0;
    if (seen<proof(p) || !(Near[p>>3]&4)) return false;
    // One change only: a speck may have kept its colour by chance, not a shape.
    uint with=0;
    [unroll] for (int i=0;i<9;++i) if (i!=4) with+=uint(((BehindIn[p+int2(i%3,i/3)-1]>>13)&7)>0);
    return with>=2 && distanceRGB(Whole[p].rgb,unpack565((Map[p>>3]>>8)&65535))<.2;
}
// A digit that has just changed: a stroke, in the ink this place is known for,
// without a silhouette of its own. Letters may cross into the next tile.
bool familiar(int2 p) {
    if (any(p<2*radius) || any(p>=size-2*radius)) return false;
    float3 c=Whole[p].rgb;
    if (light(c)<.3) return false;
    int2 t=p>>3, side=int2((p.x&7)<4 ? -1:1,(p.y&7)<4 ? -1:1);
    bool known=false;
    [unroll] for (int i=0;i<3;++i) {
        uint m=Map[t+(i==0 ? int2(0,0) : i==1 ? int2(side.x,0) : int2(0,side.y))];
        if ((m&255)>=kSure && distanceRGB(c,unpack565((m>>8)&65535))<.09) known=true;
    }
    return known && (slim(p,int2(radius,0),c) || slim(p,int2(0,radius),c));
}
// Recognised pixels, what they enclose, and their antialiased border.
RWTexture2D<uint> SolidOut : register(u0);
Texture2D<uint> TextMask : register(t6);
RWTexture2D<uint> MapOut : register(u1);
Texture2D<uint> Seen : register(t5);
groupshared uint lightest, inked;
[numthreads(8,8,1)]
void Shape(uint3 tid : SV_DispatchThreadID, uint3 group : SV_GroupID, uint lane : SV_GroupIndex) {
    int2 p=tid.xy;
    if (!lane) lightest=inked=0;
    GroupMemoryBarrierWithGroupSync();
    uint cell=Map[group.xy], trust=cell&255;
    [branch] if (all(p<size)) {
    bool sure=trust>=kSure || (Map[group.xy+uint2(1,0)]&255)>=kSure || (Map[group.xy+uint2(0,1)]&255)>=kSure ||
        (Map[int2(group.xy)-int2(1,0)]&255)>=kSure || (Map[int2(group.xy)-int2(0,1)]&255)>=kSure;
    uint near=0, prior;
    [unroll] for (int n=0;n<9;++n) near|=Near[int2(group.xy)+int2(n%3,n/3)-1];
    // A null SRV reads zero. Text evidence never trains the long-term map.
    uint textFlag=((TextMask[int2(p.x>>5,p.y)]>>(p.x&31))&1u)<<1;
    [branch] if (!near && !sure) SolidOut[p]=textFlag;
    else {
    uint solid=uint(recognised(p));
    float3 own=Whole[p].rgb;
    if (solid && ((BehindIn[p]>>13)&7)>=proof(p,0))
        InterlockedMax(lightest,(uint(round(255*light(own)))<<16)|pack565(own),prior);
    [branch] if (!solid) {
        [unroll] for (int i=0;i<9;++i) if (recognised(p+int2(i%3,i/3)-1)) solid=1;
    }
    [branch] if (!solid && sure) {
        [loop] for (int i=0;i<9 && !solid;++i) solid=uint(familiar(p+int2(uint(i)%3u,uint(i)/3u)-1));
    }
    if (solid && distanceRGB(own,unpack565((cell>>8)&65535))<.1) InterlockedAdd(inked,1,prior);
    [branch] if (!solid && (Near[p>>3]&2) && ((BehindIn[p]>>10)&7)>=proof(p)) {
        uint sides=0;
        [loop] for (int k=0;k<4;++k) {
            int2 axis=(k&2 ? int2(0,1):int2(1,0))*(k&1 ? -1:1);
            [loop] for (int r=1;r<=8*radius+16;++r) {
                int2 u=p+axis*r;
                if (any(u<0) || any(u>=size)) break;
                uint b=BehindIn[u];
                if (recognised(u)) { sides|=1u<<k; break; }
                if (!((b>>10)&7)) break;
            }
        }
        solid=uint((sides&3)==3 || (sides&12)==12);
    }
    SolidOut[p]=solid|textFlag;
    }
    }
    GroupMemoryBarrierWithGroupSync();
    if (lane) return;
    // Trust only moves with the background: a still picture teaches nothing.
    uint tile=Anchors[group.xy], strong=(tile>>7)&127, moved=(tile>>14)&127;
    uint2 inside=min(uint2(8,8),uint2(size)-8*min(group.xy,uint2(size-1)>>3));
    if (moved*4>=inside.x*inside.y) {
        if (strong>=3 && (Near[group.xy]&1)) cell=min(255u,trust+43)|((lightest&65535)<<8);
        // Nothing there while it shows elsewhere. A film or a menu in three
        // dimensions has no interface at all and says nothing about its place.
        else if (!inked && !(tick&7) && Seen[int2(3,0)]>=2) cell=(trust ? trust-1 : 0)|(cell&0xffff00);
    }
    cell&=0xffffff;
    [unroll] for (int side=0;side<4;++side) {
        uint other=Map[int2(group.xy)+(side&1 ? -1:1)*(side&2 ? int2(0,1):int2(1,0))];
        if ((other&255)<kLook) continue;
        if (!(cell&255)) cell=other&0xffff00;
        cell|=1u<<24;
    }
    MapOut[group.xy]=cell;
}

RWTexture2D<uint> RegionOut : register(u0);
[numthreads(8,8,1)]
void Regions(uint3 tid : SV_DispatchThreadID) {
    int2 t = tid.xy;
    int2 tiles = (size+7)>>3;
    if (any(t>=tiles)) return;
    int span = clamp((radius+1)>>1,1,4);
    uint4 counts = 0;
    uint2 cores = 0, inkTiles = 0;
    uint2 typeTiles = 0, fixedTiles = 0;
    uint persistent = 0, occupied = 0, warm=0;
    int2 lo = max(t-span,0), hi = min(t+span,tiles-1);
    [loop] for (int j=lo.y;j<=hi.y;++j)
    [loop] for (int i=lo.x;i<=hi.x;++i) {
        uint4 e = Evidence[int2(i,j)];
        counts += (e.x >> uint4(0,8,16,24)) & 127;
        typeTiles += (e.x >> uint2(7,15)) & 1;
        warm+=e.x>>31;
        uint2 marks = (e.w >> uint2(8,15)) & 127;
        cores += marks;
        inkTiles += uint2(marks>=2);
        persistent += uint(((e.w>>29)&3)>=2);
        fixedTiles += uint2((e.x>>23)&1,e.w>>31);
        occupied += uint((e.x&0x7f7f7f7f)!=0);
    }
    int2 p = 8*t+4;
    bool outer = any(min(p,size-1-p)*5 < size);
    uint area = (hi.x-lo.x+1)*(hi.y-lo.y+1)*64;
    bool lightText = counts.x+counts.y >= counts.z+counts.w;
    uint2 ink = lightText ? counts.xy : counts.zw;
    uint other = lightText ? counts.z+counts.w : counts.x+counts.y;
    uint total = ink.x+ink.y;
    // An isolated highlight, repeated parallel stripes and dense two-tone
    // patterns are poor evidence. Interior labels need temporal support.
    bool stable = persistent>=3 && ((Evidence[t].w>>29)&3)>=2;
    uint strength = lightText ? cores.x : cores.y;
    uint spread = lightText ? inkTiles.x : inkTiles.y;
    // A long thin frame with an occasional corner is not a line of type.
    bool solid = spread>=3 && strength>=uint(max(10,radius*4)) &&
                 strength*2>=total && total*14>=area;
    bool plausible = occupied>=2 && total>=uint(max(6,radius*2)) && total*2<area;
    bool label = plausible && ((outer && solid) || stable) && min(ink.x,ink.y)>=uint(max(3,radius)) &&
                 total>=uint(max(12,radius*5)) && (stable || total>other*2);
    uint kind = lightText ? 1 : 2;
    bool opaque=outer && min(typeTiles.x,typeTiles.y)>=2 && typeTiles.x+typeTiles.y>=uint(max(radius,5));
    uint result=opaque ? 7 : label ? kind+(stable ? 4 : 0) : (plausible && strength>=4 ? kind+2 : 0);
    if ((result==0 || result==3 || result==4) && all(fixedTiles>=2) &&
        (((Evidence[t].x>>23)&1) || (Evidence[t].w>>31))) result=9;
    RegionOut[t]=result | (outer && warm>=4 ? 128u:0u);
}

uint coloured(uint tag, float3 c) {
    uint3 rgb = uint3(round(saturate(c)*255));
    return tag | (rgb.r<<8) | (rgb.g<<16) | (rgb.b<<24);
}
// A centred cross has four similar arms over a different background.
// Check the diagonals too, to reject a solid patch or a single line.
uint crosshair(int2 t) {
    int2 p = size>>1;
    if (any(abs(8*t+4-p)>radius*6+8)) return 0;
    float3 c = Whole[p].rgb;
    int r = max(3,int(.012*size.y));
    if (any(p<=r)) return 0;
    [unroll] for (int i=0;i<4;++i) {
        int2 axis = (i<2 ? int2(r,0) : int2(0,r)) * (i&1 ? -1 : 1);
        int2 diagonal = int2(i&1 ? -r:r,i&2 ? -r:r);
        if (distanceRGB(c,Whole[p+axis].rgb)>.10 ||
            distanceRGB(c,Whole[p+diagonal].rgb)<.24) return 0;
    }
    return coloured(4,c);
}

// Four separated, translucent arms. Check the same radius in all
// quadrants, with two perpendicular background samples on each arm.
bool open_sight(int2 p) {
    int2 middle=size>>1;
    int2 d=abs(p-middle+int2(p<middle));
    int r=max(d.x,d.y), w=max(2,radius>>1);
    if (r<radius*2 || r>radius*14 || min(d.x,d.y)>=w ||
        any(middle<=r+w) || any(middle<=2*w+1)) return false;
    int2 u=p;
    [unroll] for (int i=0;i<4;++i) {
        int2 axis=abs(u.x-middle.x)>w ? int2(0,1) : int2(1,0);
        float3 c=Whole[u].rgb;
        if (min(c.r,min(c.g,c.b))<.67 || max(c.r,max(c.g,c.b))-min(c.r,min(c.g,c.b))>.14 ||
            light(c)<max(value(u-axis*w),value(u+axis*w))+.09 ||
            max(value(u+axis.yx*w),value(u-axis.yx*w))<light(c)-.07) return false;
        u=middle+int2(-1-(u.y-middle.y),u.x-middle.x);
    }
    return true;
}

// A segmented meter alternates wide identical fills and narrow gaps.
// Demand a repeatable pitch over at least five consecutive segments.
bool segments(int2 p,float3 c,int direction) {
    int pitch=0,last=0,breaks=0;
    bool gap=false;
    [loop] for (int k=1;k<=radius*10;++k) {
        int x=p.x+direction*k;
        if (x<0 || x>=size.x) break;
        bool different=distanceRGB(c,Whole[int2(x,p.y)].rgb)>.065;
        if (different && !gap) {
            if (breaks==1) pitch=k-last;
            if (breaks && (pitch<4 || pitch>radius*2 || abs(k-last-pitch)>1)) break;
            ++breaks;
            if (breaks>=6) return true;
            last=k;
        }
        if (different && k-last>1) break;
        gap=different;
    }
    return false;
}

// A thin coloured gauge runs horizontally at a fixed height. Require
// two different background edges, a long uniform run, and no silhouette.
bool gauge_end(int2 p, float3 c, int shift, int2 dy) {
    int2 end = p+int2(shift,0);
    if (end.x<0 || end.x>=size.x) return false;
    return distanceRGB(c,Whole[end].rgb)<.012 &&
           distanceRGB(c,Whole[p+int2(shift>0 ? 3:-3,0)].rgb)<.012 &&
           distanceRGB(c,Whole[p+int2(shift>>1,0)].rgb)<.012 &&
           distanceRGB(c,Whole[p+int2(shift>>2,0)].rgb)<.012 &&
           distanceRGB(c,Whole[p+int2((3*shift)>>2,0)].rgb)<.012 &&
           distanceRGB(c,Whole[end-dy].rgb)>.24 &&
           distanceRGB(c,Whole[end+dy].rgb)>.24;
}

uint gauge(int2 t) {
    bool outer=min(8*t.y,size.y-8*t.y)<=size.y*.18;
    if (!outer && (8*t.y<size.y*.69 || abs(8*t.x-(size.x>>1))>size.x*.16)) return 0;
    int length = max(20,int(.035*size.x));
    int height = max(6,int(.035*size.y));
    [loop] for (int j=0;j<4;++j) {
        int2 p = 8*t + int2(j&1 ? 6:1,j&2 ? 6:1);
        if (p.y<height || p.y+height>=size.y || p.x>=size.x) continue;
        float3 c = Whole[p].rgb;
        float peak = max(c.r,max(c.g,c.b));
        if (peak<.68) continue;
        int2 dy = int2(0,height);
        if (min(distanceRGB(c,Whole[p-dy].rgb),distanceRGB(c,Whole[p+dy].rgb))<.24) continue;
        float d = q(p);
        if (min(relative(d,q(p-dy)),relative(d,q(p+dy)))>.12) continue;
        if (printed(c) && (segments(p,c,1) || segments(p,c,-1))) return 7;
        if (!outer || peak-min(c.r,min(c.g,c.b))<.24) continue;
        if (gauge_end(p,c,length,dy) || gauge_end(p,c,-length,dy)) return coloured(3,c);
    }
    return 0;
}

// Small, amber-outlined controls next to a row of white legends. Find
// both upright borders and measure their extent in pixels. No game-
// specific positions, icon templates or opaque tile masks are needed.
uint key_outline(int2 t,int2 tiles) {
    int2 p=8*t+4;
    int reach=radius*6;
    if (p.x<reach+6 || p.x>=size.x-reach-6 || p.y<reach*2 || p.y>=size.y-reach*2)
        return 0;
    // Only look beside a row of type, including tiles around its ends.
    bool legend=false;
    [loop] for (int j=1;j<=radius+2 && t.x+j<tiles.x;++j) {
        if ((Region[t+int2(j,0)]&127)==7 || (Region[t+int2(j,-2)]&127)==7 ||
            (Region[t+int2(j,2)]&127)==7) { legend=true; break; }
    }
    if (!legend) return 0;
    [loop] for (int row=0;row<7;++row) {
        int y=p.y+((row+1)>>1)*radius*(row&1 ? 1 : -1);
        int lo=p.x+reach,hi=p.x-reach;
        [loop] for (int x=p.x-reach;x<=p.x+reach;++x) {
            if (!amber(Whole[int2(x,y)].rgb) || !amber(Whole[int2(x,y-radius)].rgb) ||
                !amber(Whole[int2(x,y+radius)].rgb)) continue;
            lo=min(lo,x);
            hi=max(hi,x);
        }
        if (hi-lo<radius*3 || hi-lo>=reach || lo>p.x+6 || hi<p.x-6) continue;
        int a=y,b=y;
        [loop] for (int k=1;k<=reach && amber(Whole[int2(lo,y-k)].rgb);++k) --a;
        [loop] for (int n=1;n<=reach && amber(Whole[int2(lo,y+n)].rgb);++n) ++b;
        if (b-a<radius*3 || b-a>=reach || a>p.y+6 || b<p.y-6-(radius>>1)) continue;
        // Pixel offsets relative to this tile. The padding covers the
        // translucent outline that extends beyond the coloured stroke.
        int margin=max(1,radius>>1);
        uint4 bounds=uint4(int4(p.x-lo,hi-p.x,p.y-a,b-p.y+margin)+6+margin);
        if (any(bounds>63)) continue;
        return (bounds.x<<8)|(bounds.y<<14)|(bounds.z<<20)|(bounds.w<<26);
    }
    return 0;
}

// Fill small interruptions in a line of type. This also lets a label
// continue beyond the peripheral band, without painting a rectangle.
[numthreads(8,8,1)]
void Join(uint3 tid : SV_DispatchThreadID) {
    int2 t = tid.xy;
    int2 tiles = (size+7)>>3;
    if (any(t>=tiles)) return;
    uint kind = Region[t]&127;
    if (kind==7) {
        uint neighbours=0;
        [loop] for (int j=max(0,t.x-radius);j<=min(tiles.x-1,t.x+radius);++j)
            neighbours+=uint((Region[int2(j,t.y)]&127)==7);
        if (neighbours<uint(max(4,radius))) kind=0;
    }
    // Single-frame labels need a row of consistent neighbours, including
    // for the original seeds. Avoid protecting one corner of a larger icon.
    if (kind && kind<=4) {
        int reach = radius*2;
        uint votes = 0;
        [loop] for (int i=max(t.x-reach,0);i<=min(t.x+reach,tiles.x-1);++i) {
            uint v = Region[int2(i,t.y)]&127;
            if (v==1 || v==2) votes += v==1 ? 1 : 256;
        }
        uint a = votes&255, b = votes>>8;
        uint winner = a>b ? 1 : 2;
        kind = max(a,b)>=uint(max(3,radius)) && max(a,b)>2*min(a,b) &&
               ((kind-1)&1)==winner-1 ? winner : 0;
    }
    uint shape = crosshair(t);
    if (!shape) shape = gauge(t);
    int2 delta=abs(8*t+4-(size>>1));
    if (!shape && kind!=9 && min(delta.x,delta.y)<=radius+4 && max(delta.x,delta.y)<=radius*14+4)
        shape=8;
    uint key=0;
    [branch] if (!shape && (Region[t]&128)) key=key_outline(t,tiles);
    RegionOut[t] = shape ? shape : kind|key;
}

// A region can nominate a stroke, never every pixel in the tile. Corners
// and junctions are supported by an adjoining stroke of the same colour.
bool ink_pixel(int2 p, float3 c, float v, bool bright, bool stable) {
    float sign = bright ? 1 : -1;
    if (!stable && !ink_core(c,bright)) return false;
    if (stroke(p,int2(radius,0),v,sign) || stroke(p,int2(0,radius),v,sign)) return true;
    if (!ink_core(c,bright)) return false;
    // A punctuation dot can be twice as wide as a stroke. Two close
    // parallel strokes can also be separated by less than the nominal tap.
    int r = max(1,radius-1);
    if (stroke(p,int2(r,0),v,sign) || stroke(p,int2(0,r),v,sign) ||
        stroke(p,int2(2*radius,0),v,sign) || stroke(p,int2(0,2*radius),v,sign)) return true;
    [loop] for (int k=0;k<4;++k) {
        int2 axis = k<2 ? int2(1,0) : int2(0,1);
        if (k&1) axis = -axis;
        int2 u = p+axis*radius;
        if (any(u<0) || any(u>=size) || distanceRGB(c,Whole[u].rgb)>.045 ||
            distanceRGB(c,Whole[p+axis].rgb)>.045) continue;
        if (stroke(u,axis.yx*radius,light(Whole[u].rgb),sign)) return true;
    }
    return false;
}

// Reconstruct only under the strokes. Prefer short paths and the same depth.
// The alpha bit belongs to SyPlay. It is not the game's alpha channel.
// In Remove, Whole is the detection guide. Original is the unmodified picture.
Texture2D<float4> Original : register(t7);
RWTexture2D<float4> SceneOut : register(u0);
RWTexture2D<uint> PixelCount : register(u1);
[numthreads(8,8,1)]
void Remove(uint3 tid : SV_DispatchThreadID) {
    int2 p = tid.xy;
    if (any(p>=size)) return;
    float3 c = Whole[p].rgb;
    [branch] if (Solid[p]) {
        // Deep inside an icon the scene is a guess from its four borders.
        float here=q(p), total=0;
        float3 scene=0;
        [loop] for (int side=0;side<4;++side) {
            int2 way=(side&2 ? int2(0,1):int2(1,0))*(side&1 ? -1:1);
            [loop] for (int n=1;n<=radius*24;n+=max(1,n>>2)) {
                int2 u=p+way*n;
                if (any(u<0) || any(u>=size)) break;
                if (Solid[u]) continue;
                float w=1.0/(n*(1+60*relative(here,q(u))));
                total+=w;
                scene+=w*Original[u].rgb;
                break;
            }
        }
        SceneOut[p]=float4(total>0 ? scene/total : Original[p].rgb,1);
        if (countPixels) {
            InterlockedAdd(PixelCount[int2(0,0)],1);
            if (Solid[p]&1) InterlockedAdd(PixelCount[int2(2,0)],1);
            if (Solid[p]&2) InterlockedAdd(PixelCount[int2(3,0)],1);
        }
        return;
    }
    uint tag = Region[p>>3], kind = tag&255;
    if (kind!=3 && kind!=4 && tag>255) {
        int2 centre=8*(p>>3)+4;
        int4 b=int4((tag>>uint4(8,14,20,26))&63)-6;
        if (p.y>=centre.y-b.z && p.y<=centre.y+b.w && p.x>=centre.x-b.x && p.x<=centre.x+b.y) {
            int2 left=int2(centre.x-b.x-1,p.y),right=int2(centre.x+b.y+1,p.y);
            float dl=relative(q(p),q(left)),dr=relative(q(p),q(right));
            if (min(dl,dr)<.12 || amber(c)) {
                float l=(right.x-p.x)/(1+60*dl),r=(p.x-left.x)/(1+60*dr);
                SceneOut[p]=float4((Original[left].rgb*l+Original[right].rgb*r)/(l+r),1);
                if (countPixels) InterlockedAdd(PixelCount[int2(0,0)],1);
                return;
            }
        }
    }
    float3 reference = float3((tag>>uint3(8,16,24))&255)/255;
    bool bright = kind==1 || kind==5 || kind==7 || kind==8;
    bool shape = kind==3 || kind==4;
    float v = light(c);
    if (!kind || (kind!=9 && (shape ? distanceRGB(c,reference)>.025 : (bright ? v<(kind==7?.30:.60) : v>.30)))) {
        SceneOut[p] = float4(Original[p].rgb,0);
        return;
    }
    bool match;
    [branch] if (kind==9) match=(FixedInk[p]>>31)!=0;
    else if (kind==8) match=open_sight(p);
    else if (kind==7) match=printed_edge(p,c);
    else match=shape || ink_pixel(p,c,v,bright,kind>=5);
    if (match) {
        float d = q(p);
        float3 rgb = 0;
        float sum = 0;
        int reach = shape ? max(6,int(.035*size.y)) : radius*2;
        int edges = 0;
        uint sides=0,nearby=0;
        [loop] for (int k=kind==3 ? 2 : 0;k<4;++k) {
            int2 axis = k<2 ? int2(1,0) : int2(0,1);
            if (k&1) axis = -axis;
            [loop] for (int r=1;r<=reach;++r) {
                int2 u = p+axis*r;
                if (any(u<0) || any(u>=size)) break;
                if (Solid[u]) continue;
                float3 other = Whole[u].rgb;
                float l = light(other);
                [branch] if (kind==9) {
                    if ((FixedInk[u]>>31) || distanceRGB(c,other)<.115) continue;
                } else if (kind==7) {
                    if (printed_edge(u,other)) continue;
                } else if (kind==8 ? l>v-.09 : shape ? distanceRGB(other,reference)<.2 :
                           (bright ? l>min(.64,v-.21) : l<max(.4,v+.21))) continue;
                if (kind==3 && distanceRGB(Whole[u-axis].rgb,reference)>.04) break;
                ++edges;
                sides |= 1u<<k;
                if (relative(d,q(u))<.12) nearby |= 1u<<k;
                float weight = 1.0 / (r*(1+60*relative(d,q(u))));
                sum += weight;
                rgb += weight*Original[u].rgb;
                break;
            }
        }
        bool narrow=((sides&3)==3 && (nearby&3)) || ((sides&12)==12 && (nearby&12));
        if (sum>0 && (kind!=3 || edges==2) && ((kind!=7 && kind!=9) || narrow)) {
            SceneOut[p] = float4(rgb/sum,1);
            if (countPixels) InterlockedAdd(PixelCount[int2(0,0)],1);
            if (countPixels && kind==9) InterlockedAdd(PixelCount[int2(1,0)],1);
            return;
        }
    }
    SceneOut[p] = float4(Original[p].rgb,0);
}

// Already composited text stays at its original screen coordinates, even
// when an intermediate scene was generated. Never reproject it a second time.
RWTexture2D<float4> Left : register(u0);
RWTexture2D<float4> Right : register(u1);
[numthreads(8,8,1)]
void Restore(uint3 tid : SV_DispatchThreadID) {
    int2 p = tid.xy;
    if (any(p>=size) || Scene[p].a<.5) return;
    float4 ink = float4(Whole[p].rgb,1);
    Left[p] = ink;
    Right[p] = ink;
}
