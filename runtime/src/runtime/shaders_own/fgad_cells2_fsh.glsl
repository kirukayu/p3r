#version 450 core
#define REDUCE 1
#define PLATE 1
#define DRAWN 1
#define STEP_ 2
// A picture ahead of time, pass "cells" (input resolution): one way for every cell of the made picture, from the newest picture to it. fga_mark.glsl has marked where every surface is at that time; small cracks close here, and what is still empty, ground that nobody
// has seen yet, takes the way of what lies around (../console/fg_cells.glsl has the reasons, one by one).
//   o.xy   the way, NDC; |y| >= 4, in the log range: a guess; |x| >= 4: what is there now stood behind somebody in the newest picture, the plate has it (PLATE; ../../upscaler/plate)
layout (binding = 0) uniform usampler2D MID;
layout (binding = 1) uniform sampler2D MOTION;
layout (binding = 2) uniform sampler2D DEPTH;
#ifdef PLATE
layout (binding = 5) uniform sampler2D TILES;    // the tiles of 32 x 32 output pixels with somebody in them; point
layout (binding = 4) uniform sampler2D BEHIND_Z; // the depth of the world behind people, output resolution, -1: nobody knows; point
#ifdef LATE
layout (binding = 6) uniform sampler2D BEFORE;   // DEPTH of the last picture; point
#endif
#endif
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // xy: the output, zw: 1 over it
    vec4 VIEW_;     // xy: the view in texels, zw: 1 over it
    vec4 TEXEL;     // xy: 1 / the input-sized targets' size; zw: the jitter, in texels
    vec4 STEP;      // x: how far what moves by itself goes on, in ways of its last frame; y: how far apart two motions may lie, output pixels
    vec4 BACK[4];   // this picture's clip space to the last one's (columns: the view buffer's 122 to 125)
    vec4 AHEAD[4];  // this picture's clip space to the made one's (columns)
    vec4 SCALE;     // xy: pixels of the made picture to the cells' texture coordinates; zw: a way in NDC to one in output pixels
    vec4 REST;      // xy: the last cell's middle in texture coordinates; zw: half a cell back
    vec4 TILE_;     // xy: a texel of the view to the tiles' texture coordinates
#if defined(LATE) || defined(BODY)
    vec4 LAST_;     // the last picture's view in texels, its jitter
    vec4 MAP_;      // xy: a pixel of the output to the tile maps' texture coordinates; zw: a texel of the view to the velocity's
    vec4 PACE_;     // xy: a texel of the view to late_body.glsl's texture coordinates (STEP.z: how much of the body's mean way they go on by)
#ifdef WAS
    vec4 ON[4];     // the last picture's clip space to this one's (columns)
    vec4 WAS_BACK[4]; // ... and to that of the one before it
#endif
#endif
};
#if defined(LATE) || defined(BODY)
#define FAR 0.75        // NDC a frame, 480 pixels across, 270 down: whoever is that far from where they were has been put there (sf353): nobody is shown half way to it
#endif
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

#if defined(LATE) || defined(BODY)
layout (binding = 7) uniform sampler2D WHOLE;    // the mean way of whoever is there (late_body.glsl); bilinear
#endif
layout (location = 0) out vec4 o;
#ifdef REDUCE
layout (binding = 3) uniform sampler2D NEAREST;  // DEPTH through a sampler that takes the maximum
#define REACH(p) textureLod(NEAREST, p, 0.0).x
#else
#define REACH(p) most(textureGather(DEPTH, p))
#endif
#define FARTHER 0.9
#define STAIN 1.08
#define BESIDE 0.8
#define ALIKE 4.0           // output pixels: the slit's sides move alike
#define SLIT 8
#ifndef WIDE
#define WIDE 5
#endif
float older(float x) { return (x < 0.0 ? -1.0 : 1.0) * exp2(fma(min(abs(x), 2.2), 6.0, 2.0)); }
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
float depth(uint e) { return unpackHalf2x16(e >> 18).x; }
ivec2 texel(uint e, ivec2 c) { return c + ivec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - ivec2(256, 128); }
ivec2 held(ivec2 k) { return ivec2(clamp(vec2(k), vec2(0.0), VIEW_.xy - 1.0)); }
bool inside(ivec2 g) { return all(greaterThanEqual(g, ivec2(0))) && all(lessThan(vec2(g), VIEW_.xy)); }
// The way of the surface at texture coordinate u, from the newest picture to the made one.
vec2 way_at(vec2 u)
{
    float z = textureLod(DEPTH, u, 0.0).x; vec2 m = textureLod(MOTION, u, 0.0).xy, n = fma(u / TEXEL.xy * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec4 to = fma(AHEAD[0], vec4(n.x), fma(AHEAD[1], vec4(n.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
    vec2 way = to.xy / to.w - n;
    if ((packHalf2x16(vec2(z, 0.0)) & 1u) != 0u)
    {
        vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
        vec2 own = vec2(unlog(m.x), unlog(m.y)) - (n - p.xy / p.z);
#if defined(LATE) || defined(BODY)
        float far_ = max(abs(own.x), abs(own.y)); if (far_ > 0.0012 && far_ < FAR) way = fma(own, STEP.xx, way);
        if (STEP.z != 0.0) { vec4 b = textureLod(WHOLE, u / TEXEL.xy * PACE_.xy, 0.0); way = fma(b.xy, vec2(STEP.z / max(b.w, 1e-3)), way); }
#else
        if (max(abs(own.x), abs(own.y)) > 0.0012) way = fma(own, STEP.xx, way);
#endif
    }
    return way;
}
vec2 way_of(ivec2 k) { return way_at((vec2(k) + 0.5) * TEXEL.xy); }
bool ours(uint e) { return (e & 0x40000u) != 0u; }      // a mark of something that moves by itself
#ifdef STILL
// People between two poses (sf352): the world stays where it is, and only people have left marks (late_mark.glsl). The mark that the world's texel here would have left; 0: somebody is here.
uint world(float z) { uint d = packHalf2x16(vec2(z, 0.0)); return (d & 1u) != 0u ? 0u : (d << 18) | 0x30080u; }
bool from_last(uint e) { return (e & 0x60000u) == 0x40000u; }      // late_was.glsl: what the newest picture hides, the last one shows it
uint mark(ivec2 g) { uint e = texelFetch(MID, g, 0).x, w = world(texelFetch(DEPTH, g, 0).x); return from_last(e) ? 0u : e > w ? e : w; }
#define MARK(g) mark(g)
#else
#define MARK(g) texelFetch(MID, g, 0).x
#endif
#ifdef PLATE
uint lives(vec4 a) { return (packHalf2x16(a.xy) | packHalf2x16(a.zw)) & 0x10001u; }
// Somebody within two texels of the place t (in texels): what the picture shows there may hold something of them.
bool people(vec2 t)
{
    return (lives(textureGather(DEPTH, (t - 0.5) * TEXEL.xy)) | lives(textureGather(DEPTH, (t + 0.5) * TEXEL.xy))) != 0u;
}
// ... and who goes another way than the world there: then they leave it, or it them. (Beside somebody who stands every cell would go the long way for nothing: 4.6 % of them for 0.7, 0.4 ms.)
#ifndef FRONT
#define FRONT 0.94
#endif
float theirs(vec4 z) { uvec2 l = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); return max(max((l.x & 1u) != 0u ? z.x : 0.0, (l.x & 0x10000u) != 0u ? z.y : 0.0), max((l.y & 1u) != 0u ? z.z : 0.0, (l.y & 0x10000u) != 0u ? z.w : 0.0)); }
#ifndef APART
#define APART 0.5       // output pixels a frame
#endif
bool leaves(vec2 t)
{
    vec2 a = (t - 0.5) * TEXEL.xy, b = (t + 0.5) * TEXEL.xy, c_ = fma(t, TEXEL.xy, vec2(TEXEL.x, -TEXEL.y)), e_ = fma(t, TEXEL.xy, vec2(-TEXEL.x, TEXEL.y));
    // (sf496) The two corners the gathers leave out: pass 1 widens whoever moves by the same seven texels, and beside an edge that runs down to the right the reach was too short: a line of a sign's outline stood where the sign had been, in every made picture of a turn (film n34.r4.24000).
    vec4 za = textureGather(DEPTH, a), zb = textureGather(DEPTH, b), zc = vec2(textureLod(DEPTH, c_, 0.0).x, textureLod(DEPTH, e_, 0.0).x).xyxy;
    // (sf391) Whoever is drawn over the picture once more as well. They were left out (sf368: a texel beside them nothing of them is in the picture, bleed.py): true of the cell's own place, but the pixels between that cell and the next one, which comes from the plate, take its way and lie
    // up to a cell nearer to them: a line one pixel wide in the colour of their hair and skin, all along where they had stood a frame ago, in every made picture of a turn (film zj.man).
    if ((lives(za) | lives(zb) | lives(zc)) == 0u) return false;
    // (sf359) Somebody who is clearly behind this place, seen past its edge: a petal, a door frame in front of them. Nothing of them lies over it, and the plate has only what the thing in front hides now.
    if (max(max(theirs(za), theirs(zb)), theirs(zc)) < za.y * FRONT) return false;
    vec2 m = textureLod(MOTION, t * TEXEL.xy, 0.0).xy; vec4 x0 = textureGather(MOTION, a, 0), x1 = textureGather(MOTION, b, 0), y0 = textureGather(MOTION, a, 1), y1 = textureGather(MOTION, b, 1);
    vec2 far_ = max(abs(textureLod(MOTION, c_, 0.0).xy - m), abs(textureLod(MOTION, e_, 0.0).xy - m));
    return max(max(most(max(abs(x0 - m.x), abs(x1 - m.x))), far_.x) * SIZE.x, max(most(max(abs(y0 - m.y), abs(y1 - m.y))), far_.y) * SIZE.y) > 2.0 * APART;
}
#ifdef DRAWN
// (sf368) Somebody who is drawn once more over this picture (../people) is within a texel of the place t: they have left no marks, and what they stand in front of in the newest picture is asked of the plate at once. (All of their place is empty now, not a rim of it.)
uint once_more(vec4 z) { uvec2 k = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); k &= k >> 1; return (k.x | k.y) & 0x10001u; }
#ifndef FROM_HERE
#define FROM_HERE 1
#endif
#if FROM_HERE
// (sf475) From the depth that is seen or remembered at this very cell, and only the last of three steps has to lead behind somebody. It began as if everything were far away, and the first step had to hit them already: right for a wall behind a back, but the floor at somebody's feet goes another way than what is
// far away, and past a leg, which is thin. So what they had stood on was filled from its sides, with pieces of their trousers in it. They are drawn over it; in a frame of three pictures, where the whole of somebody goes on ahead of the pose there is, the pieces showed behind every leg (films zS.seam0, zS.t0).
bool uncovered(vec2 fc, out vec2 w)
{
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)); w = vec2(0.0);
    for (int i = 0; i < 3; i++)
    {
        vec2 a = n - w, u = fma(a, vec2(0.5, -0.5), vec2(0.5)), h = abs(u - 0.5), t = fma(u, VIEW_.xy, TEXEL.zw) * TEXEL.xy;
        if (max(h.x, h.y) > 0.5) return false;
        float z = most(textureGather(BEHIND_Z, u)); vec4 d = textureGather(DEPTH, t); bool them = once_more(d) != 0u;
        if (i == 2 && (!them || z < 0.0)) return false;
        if (!them || z < 0.0) z = d.y;
        vec4 q = fma(AHEAD[0], vec4(a.x), fma(AHEAD[1], vec4(a.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
        w = q.xy / q.w - a;
    }
    return true;        // (a guess as well: it is what lies beside them, ../people/people_plate.glsl, and most of it they cover)
}
#else
bool uncovered(vec2 fc, out vec2 w)
{
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)); vec4 q = fma(AHEAD[0], vec4(n.x), fma(AHEAD[1], vec4(n.y), AHEAD[3]));
    w = q.xy / q.w - n;         // as if it were far away; then by the depth remembered there, twice over
    float z = -1.0;
    for (int i = 0; i < 2; i++)
    {
        vec2 a = n - w, u = fma(a, vec2(0.5, -0.5), vec2(0.5)), h = abs(u - 0.5);
        z = most(textureGather(BEHIND_Z, u));
        if (max(h.x, h.y) > 0.5 || z < 0.0 || once_more(textureGather(DEPTH, fma(u, VIEW_.xy, TEXEL.zw) * TEXEL.xy)) == 0u) return false;
        q = fma(AHEAD[0], vec4(a.x), fma(AHEAD[1], vec4(a.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
        w = q.xy / q.w - a;
    }
    return true;        // (a guess as well: it is what lies beside them, ../people/people_plate.glsl, and most of it they cover)
}
#endif
#endif
// The world that comes out at cell fc from behind somebody, w about its way: by the depth the plate remembers. 0: nobody stood there, or nobody knows what is behind; 1: the plate has it; 2: it has a guess.
#ifndef SURFACE
#define SURFACE 0.06    // depths this close: the plate has the same surface
#endif
float remembered;       // the depth it was found at
int behind(vec2 fc, inout vec2 w)
{
    int r = 0;
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    for (int i = 0; i < 2; i++)
    {
        vec2 a = n - w, u = fma(a, vec2(0.5, -0.5), vec2(0.5));
        if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0))) || !people(fma(u, VIEW_.xy, TEXEL.zw))) return 0;
        vec4 q = textureGather(BEHIND_Z, u); float z = most(q);
        if (z < 0.0) return 0;
        r = (packHalf2x16(vec2(z, 0.0)) & 1u) != 0u ? 2 : 1;
        remembered = z;
        vec4 to = fma(AHEAD[0], vec4(a.x), fma(AHEAD[1], vec4(a.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
        w = to.xy / to.w - a;
    }
    return r;
}
#endif
#if defined(PLATE) && defined(LATE)
// People between two poses (sf352): the camera is this picture's own, and somebody on their way back leaves ground open that the last picture still showed. Then the plate has just taken it over from there, and it is right whatever lies around: between
// somebody's legs both sides are theirs, and the gap was closed with their trousers. (But the wall behind somebody's chest is remembered as well, and an arm that leaves the chest opens the chest: so the last picture is asked. Its depth is that of the
// nearest surface around, a texel's breadth beside somebody is theirs in it, too: all around the place has to be.)
bool world_was(vec2 fc)
{
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec4 q = textureGather(BEHIND_Z, fc * VIEW_.zw); float z = most(q);
    if (z < 0.0 || (packHalf2x16(vec2(z, 0.0)) & 1u) != 0u) return false;
    vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
    vec2 u = fma(p.xy / p.z, vec2(0.5, -0.5), vec2(0.5));
    if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0)))) return false;
    vec2 at = (floor(fma(u, LAST_.xy, LAST_.zw)) + 0.5) * TEXEL.xy, d = TEXEL.xy * 0.5;
    vec4 a = textureGather(BEFORE, at - d), b = textureGather(BEFORE, at + d);
    return (packHalf2x16(a.xy) & packHalf2x16(a.zw) & packHalf2x16(b.xy) & packHalf2x16(b.zw) & 0x10001u) != 0x10001u;
}
// Open in the middle of somebody (sf362): a hand that leaves the jacket lay over it in the newest picture, so no texel there knows the jacket, and between the two poses there is nothing. World_was() says yes there: a sixtieth of a second ago all of whoever runs
// was somewhere else, and the floor was seen through their jacket (film q.right, a frame of three refreshes). So the question is asked with them: where was this spot of them in the last picture?
// All eight texels around the place l of the last picture (in its texels) are somebody's.
bool theirs_then(vec2 l)
{
    if (any(lessThan(l, vec2(1.0))) || any(greaterThan(l, LAST_.xy - 1.0))) return false;
    vec2 at = (floor(l) + 0.5) * TEXEL.xy, d = TEXEL.xy * 0.5;
    vec4 a = textureGather(BEFORE, at - d), b = textureGather(BEFORE, at + d);
    return (packHalf2x16(a.xy) & packHalf2x16(a.zw) & packHalf2x16(b.xy) & packHalf2x16(b.zw) & 0x10001u) == 0x10001u;
}
// Quickly, by the mean way of the whole of them (late_body.glsl): most of what is open lies in front of them or behind, and there the answer is no.
bool within(vec2 fc)
{
#ifdef NO_WITHIN
    return false;
#endif
    vec4 b = textureLod(WHOLE, fc * PACE_.xy, 0.0);
    if (b.w < 0.25) return false;
    vec2 own = b.xy / b.w, n = fma(-STEP.xx, own, fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)));        // the spot in the newest picture
    float z = textureLod(DEPTH, fma(fma(n, vec2(0.5, -0.5), vec2(0.5)), VIEW_.xy, TEXEL.zw) * TEXEL.xy, 0.0).x;
    vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
    return theirs_then(fma(fma(p.xy / p.z - own, vec2(0.5, -0.5), vec2(0.5)), LAST_.xy, LAST_.zw));
}
// The spot of the last picture (texture coordinates) that this cell shows if it goes with the surface whose mark u lies at cell g, v away from it.
vec2 spot(ivec2 g, uint u, ivec2 v)
{
    vec2 q = vec2(held(texel(u, g))) + 0.5, m = textureLod(MOTION, q * TEXEL.xy, 0.0).xy;
    return fma(vec2(unlog(m.x), unlog(m.y)), vec2(-0.5, 0.5), (q + vec2(v) - TEXEL.zw) * VIEW_.zw);
}
#endif
// Something clearly nearer within two texels of texel k: the smoothed edge of that is in the picture here.
bool stained(ivec2 k)
{
#ifdef PLATE
    if (people(vec2(k) + 0.5) && (packHalf2x16(textureLod(DEPTH, (vec2(k) + 0.5) * TEXEL.xy, 0.0).xx) & 1u) == 0u) return true;      // the world right beside somebody
#endif
    vec4 a = textureGather(DEPTH, vec2(k) * TEXEL.xy), b = textureGather(DEPTH, vec2(k + 1) * TEXEL.xy);
    return max(most(a), most(b)) > a.y * STAIN;
}
bool clean(ivec2 q, float zf)
{
    if (any(lessThan(q, ivec2(1))) || any(greaterThan(vec2(q), VIEW_.xy - 2.0))) return false;
#ifdef PLATE
    if (people(vec2(q) + 0.5)) return false;
#endif
    return max(most(textureGather(DEPTH, vec2(q) * TEXEL.xy)), most(textureGather(DEPTH, vec2(q + 1) * TEXEL.xy))) < zf;
}
void main()
{
    vec2 fc = gl_FragCoord.xy, at = fc * TEXEL.xy, half_ = TEXEL.xy * 0.5;
    uvec4 a = textureGather(MID, at - half_), b = textureGather(MID, at + half_);
    uint e = a.y;
#if defined(STILL) && defined(CRUMBS)
    // (sf362) A cell of theirs with next to nobody of theirs around: a crumb beside a leg that turns. (The two corners that the two gathers leave out are asked only then: a cord one cell wide may go that way.)
    if (ours(e))
    {
        uint n = bitfieldExtract(a.x, 18, 1) + bitfieldExtract(a.z, 18, 1) + bitfieldExtract(a.w, 18, 1) + bitfieldExtract(b.x, 18, 1) + bitfieldExtract(b.y, 18, 1) + bitfieldExtract(b.z, 18, 1);
        if (n < CRUMBS && n + bitfieldExtract(textureLod(MID, fma(TEXEL.xy, vec2(1.0, -1.0), at), 0.0).x, 18, 1) + bitfieldExtract(textureLod(MID, fma(TEXEL.xy, vec2(-1.0, 1.0), at), 0.0).x, 18, 1) < CRUMBS) e = 0u;
    }
#endif
#ifdef STILL
    uint w_ = world(textureLod(DEPTH, at, 0.0).x); if (w_ > e) e = w_;
#endif
    uint nearer = e + (16u << 18);
    if (max(max(a.w, b.y), max(max(a.x, b.z), max(a.z, b.x))) >= nearer)
    {
        uint n = max(max(min(a.x, b.z), min(a.z, b.x)), min(a.w, b.y));
        if (n < nearer)
        {
            uint n0 = textureLod(MID, fma(TEXEL.xy, vec2(1.0, -1.0), at), 0.0).x, n1 = textureLod(MID, fma(TEXEL.xy, vec2(-1.0, 1.0), at), 0.0).x;
            n = n0 < n1 ? n0 : n1;
        }
        // (sf502) A crack only where the neighbour's surface goes on: where its mark leads from here something clearly farther is seen, that is a gap between two bars of a sign, two legs of a chair. It took the way of the world in the gap, to a place the sign itself hid: white dashes in every made picture of a turn (film n37.r4.24000).
#ifndef CRACK
#define CRACK 1
#endif
#if CRACK
        if (n >= nearer && textureLod(DEPTH, (fc + vec2(bitfieldExtract(n, 8, 9), bitfieldExtract(n, 0, 8)) - vec2(256.0, 128.0)) * TEXEL.xy, 0.0).x >= depth(n) * FARTHER) e = n;
#else
        if (n >= nearer) e = n;
#endif
    }
#if defined(STILL) && (!defined(STEP_) || STEP_ == 1)
    // The world is right here, and nobody goes away from beside it.
    if (e != 0u && !ours(e) && (textureLod(TILES, (fc - TEXEL.zw) * TILE_.xy, 0.0).x < 0.5 || !leaves(fc))) { o = vec4(0.0); return; }
    if (ours(e))
    {
        vec2 t = fc + vec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - vec2(256.0, 128.0), u = t * TEXEL.xy;
#ifdef LATE
        if (from_last(e)) { vec2 w = (fc * VIEW_.zw - (t - LAST_.zw) / LAST_.xy) * vec2(2.0, -2.0); o = vec4(older(w.x), older(w.y), 0.0, 0.0); return; }     // both numbers out of range: straight to its place in the last picture
#endif
        float r0 = REACH(u - half_), r1 = REACH(u + half_);
        vec2 w = way_at(u);
        if ((r0 > r1 ? r0 : r1) <= depth(e) * STAIN) { o = vec4(w, 0.0, 0.0); return; }
    }
#elif !defined(STEP_) || STEP_ == 1
    if (e != 0u)
    {
        vec2 u = (fc + vec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - vec2(256.0, 128.0)) * TEXEL.xy;
        float r0 = REACH(u - half_), r1 = REACH(u + half_);
#ifdef PLATE
        // The world right beside somebody: the picture holds something of them there. (Asked only in the tiles that somebody is in.)
        if (!ours(e) && textureLod(TILES, (u / TEXEL.xy - TEXEL.zw) * TILE_.xy, 0.0).x > 0.5 && leaves(u / TEXEL.xy)) r0 = 1e3;
#endif
        vec2 w = way_at(u);
        if ((r0 > r1 ? r0 : r1) <= depth(e) * STAIN) { o = vec4(w, 0.0, 0.0); return; }
    }
#endif
#if defined(STEP_) && STEP_ == 1
    discard;
#else
    ivec2 c = ivec2(fc), k = held(texel(e, c)), shift = ivec2(0);
    bool gap = false;
    // Stained: there is no other picture to take it from, it stays.
#ifdef PLATE
    // But where it is the world right beside somebody the plate has it clean; and what nobody knows clean is filled from around, as what is empty.
    // (Where the light has changed, a flash, the plate still has the old one: a dark line round everybody in every second picture. The runtime names no such tile here, sf358.)
    if (e != 0u && !ours(e) && textureLod(TILES, (vec2(k) + 0.5 - TEXEL.zw) * TILE_.xy, 0.0).x > 0.5 && leaves(vec2(k) + 0.5))
    {
        vec2 w = way_of(k);
        // (sf359) And only where it remembers this very surface: a flower in front of somebody, moved there by the camera, hides carpet, and the plate still had the carpet: a red line round every petal. Then the picture's own stays.
        int r = behind(fc, w); bool same = r != 1 || abs(remembered - depth(e)) <= SURFACE * depth(e);
        if (r == 1 && same) { o = vec4(vec2(older(w.x), w.y), 0.0, 0.0); return; }
        if (same) e = 0u;
    }
#endif
#ifdef DRAWN
    vec2 w0; if (e == 0u && uncovered(fc, w0)) { o = vec4(vec2(older(w0.x), w0.y), 0.0, 0.0); return; }
#endif
#if defined(PLATE) && defined(LATE)
    bool open_ = e == 0u && world_was(fc);
    if (open_ && !within(fc)) { o = vec4(4.0, 0.0, 0.0, 0.0); return; }     // the plate, right here
#endif
    if (e == 0u)
    {
        gap = true;
        int width = 1000, d0 = 0, d1 = 0;
        ivec2 way = ivec2(0);
        for (int i = 0; i < 4; i++)
        {
            ivec2 dir = i == 0 ? ivec2(1, 0) : i == 1 ? ivec2(0, 1) : i == 2 ? ivec2(1, 1) : ivec2(1, -1);
            int s0 = 0, s1 = 0;
            for (int j = 0, s = 1; j < 9 && (s0 == 0 || s1 == 0); j++, s += (s + 1) >> 1)
            {
                if (s0 == 0 && inside(c - dir * s) && MARK(c - dir * s) != 0u) s0 = s;
                if (s1 == 0 && inside(c + dir * s) && MARK(c + dir * s) != 0u) s1 = s;
            }
            int across = ((s0 != 0 ? s0 : 60) + (s1 != 0 ? s1 : 60)) * (i < 2 ? 2 : 3);
            if ((s0 | s1) != 0 && across < width) { width = across; d0 = s0; d1 = s1; way = dir; }
        }
        uint u0 = d0 != 0 ? MARK(c - way * d0) : 0u, u1 = d1 != 0 ? MARK(c + way * d1) : 0u;
        float z0 = depth(u0), z1 = depth(u1);
#if defined(PLATE) && defined(LATE)
        // (sf362) Somebody on both sides, and gone with either of them the cell was theirs: what the last picture had there, with the side that lies behind. Else (between two legs) it is open.
        if (ours(u0) && ours(u1))
        {
            vec2 a = spot(c - way * d0, u0, way * d0), b = spot(c + way * d1, u1, -way * d1);
            if (theirs_then(fma(a, LAST_.xy, LAST_.zw)) && theirs_then(fma(b, LAST_.xy, LAST_.zw))) { vec2 w = fma(fc, VIEW_.zw, z0 < z1 ? -a : -b) * vec2(2.0, -2.0); o = vec4(older(w.x), older(w.y), 0.0, 0.0); return; }
        }
        if (open_) { o = vec4(4.0, 0.0, 0.0, 0.0); return; }
#endif
#ifndef LATE    // only what is truly theirs has left marks (late_mark.glsl): what is open between them is open
        if (u0 != 0u && u1 != 0u && d0 + d1 <= SLIT)
        {
            vec2 m0 = way_of(held(texel(u0, c - way * d0))), m1 = way_of(held(texel(u1, c + way * d1))), px = abs(m0 - m1) * SIZE.xy * 0.5;
            // (sf502) And nothing nearer stands where that way leads: at the corner of a wide hole, where a sign was, the world lies on both sides as well, measured across; closed so it was a piece of the sign: a teal speck at the corner of each of its bars.
            vec2 w = mix(m0, m1, float(d0) / float(d0 + d1));
#ifndef SEES
#define SEES 1
#endif
#if SEES
            if (max(px.x, px.y) < ALIKE && textureLod(DEPTH, fma(fma(w, vec2(-0.5, 0.5), fc * VIEW_.zw), VIEW_.xy, TEXEL.zw) * TEXEL.xy, 0.0).x <= max(z0, z1) * STAIN) { o = vec4(w, 0.0, 0.0); return; }
#else
            if (max(px.x, px.y) < ALIKE) { o = vec4(w, 0.0, 0.0); return; }
#endif
        }
#endif
        // The farther side's; of two as far away the world's, not that of somebody who moves: whoever runs along a wall is as far away as it, and their rim was put into the ground they had just left, column by column. Else the nearer cell's.
        bool second = u0 == 0u || (u1 != 0u && (z1 < z0 * FARTHER || (z1 <= z0 * (1.0 / FARTHER) && (ours(u0) != ours(u1) ? ours(u0) : d1 < d0))));
        e = second ? u1 : u0;
#ifdef PLATE
        // Ground that comes out from behind somebody: the plate remembers it.
        if (e != 0u && !ours(e))
        {
            vec2 w = way_of(held(texel(e, second ? c + way * d1 : c - way * d0)));
            int r = behind(fc, w);
            if (r == 1 || (r == 2 && (d0 == 0 || d1 == 0 || d0 + d1 > WIDE))) { o = vec4(vec2(older(w.x), w.y), 0.0, 0.0); return; }     // a guess is for what is wide: a narrow gap is closed from its sides
        }
#endif
        int best = 1000;
        if (u0 != 0u && u1 != 0u)
        {
            float zf = depth(e) * BESIDE;
            for (int i = 0; i < 2; i++, way = -way)
            {
                int d = i == 0 ? d0 : d1, none = 0;
                for (int j = 0; j < 6 && d - none > 1; j++)
                {
                    int h = (d + none) >> 1;
                    if (MARK(c - way * h) != 0u) d = h; else none = h;
                }
                if (d >= best) continue;
                uint u = MARK(c - way * d);
                ivec2 q = texel(u, c - way * d);
                int far_ = max(d, 3);
                if (!clean(q + way * far_, zf)) far_ = 3;
                if (far_ == 3 && !clean(q + way * 3, zf)) continue;
                best = d; k = held(q); shift = way * (far_ - d);
            }
        }
        if (best == 1000)
        {
            if (!second) way = -way;
            shift = way * (second ? d1 : d0);
            if (e == 0u) { e = 0x20000u | (256u << 8) | 128u; shift = ivec2(0); }
            float z = depth(e);
            ivec2 g = shift;
            for (int j = 0; j < 7 && inside(c + g); j++, g += way)
            {
                uint u = MARK(c + g);
                if (u != 0u && abs(depth(u) - z) <= z * 0.15 && !stained(held(texel(u, c + g)))) { e = u; shift = g; break; }
            }
            k = held(texel(e, c + shift));
        }
    }
    // This cell reads where that one reads: the way is so much shorter as the two lie apart.
#ifdef DRAWN
    // (sf368c) The camera has brought this cell in over the picture's edge: nobody has seen what is here. It read the last column there was, all of the strip did, and that ran as streaks along the side of every made picture of a turn. It goes the way its neighbour goes, and the
    // read past the edge comes back from it (a sampler that mirrors): what lies beside it, the right size and the right speed.
    vec2 w = way_of(k), q_ = abs(fma(fc, VIEW_.zw, fma(w, vec2(-0.5, 0.5), vec2(-0.5))));
    if (!gap || max(q_.x, q_.y) <= 0.5) { w -= vec2(shift) * VIEW_.zw * vec2(2.0, -2.0); if (gap) w.y = older(w.y); }
    else        // (Where somebody stands by the edge the plate has the ground: they came in once more from the side, the wrong way round.)
    {
        vec2 u = fma(fc, VIEW_.zw, w * vec2(-0.5, 0.5)); u = 1.0 - abs(1.0 - abs(u));
        if (people(fma(u, VIEW_.xy, TEXEL.zw))) w.x = older(w.x);
    }
#else
    vec2 w = way_of(k) - vec2(shift) * VIEW_.zw * vec2(2.0, -2.0);
    if (gap) w.y = older(w.y);
#endif
    o = vec4(w, 0.0, 0.0);
#endif
}
