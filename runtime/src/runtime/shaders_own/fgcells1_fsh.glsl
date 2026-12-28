#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define REDUCE
#define STEP 1
// Frame generation, pass "cells" (input resolution): one motion for every cell of the made picture, which lies between the last picture
// and this one, at time t (0 the last one's, 1 this one's; TEXEL.z = (1 - t) / 2, TEXEL.w = t / 2: a motion in NDC times that is a way in uv).
// Pass 1 (p3r_taau3.glsl, FG) and fg_older.glsl have marked where every surface that either picture shows was at that time; here small cracks
// close, and what is still empty takes the motion of what lies around.
//
//   o.xy   the motion from the last picture to this one, NDC; |x| >= 4: only the last picture shows the place, x in pass 1's log
//          range (sign * exp2(2 + 6 |x|)); |y| >= 4, in the same range: neither shows it, the colour is a guess
layout (binding = 0) uniform usampler2D MID;     // the marks (p3r_taau3.glsl)
layout (binding = 1) uniform sampler2D MOTION;   // pass 1's motion
layout (binding = 2) uniform sampler2D DEPTH;    // the nearest surface's depth in this picture ...
layout (binding = 3) uniform sampler2D BEFORE;   // ... and in the last one
layout (binding = 4) uniform sampler2D WENT;     // the last picture's motion
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours
{
    vec4 OUT_SIZE;
    vec4 FLAGS;     // zw: half of what is left of the way to this picture from the first and the second made one
    vec4 LAST;      // the last picture's view: its size and its jitter, in its texels
    vec4 TEXEL;     // xy: 1 / the input-sized targets' size; zw: the made picture's time, fg_cells.glsl
    vec4 EDGE;
    vec4 FWD[4];    // the last picture's clip space to this one's (columns; the inverse of VIEW[122..125])
    vec4 WAS[4];    // the last picture's clip space to that of the one before (its own VIEW[122..125])
};
layout (location = 0) out vec4 o;
// The largest of the four depths around a corner: the texture unit's own reduction on the console, a gather on the PC's bench.
#ifdef REDUCE
layout (binding = 5) uniform sampler2D NEAREST;  // DEPTH through a sampler that takes the maximum
#define REACH(p) textureLod(NEAREST, p, 0.0).x
#else
#define REACH(p) most(textureGather(DEPTH, p))
#endif

float unlog(float x) { return abs(x) >= 4.0 ? (log2(abs(x)) - 2.0) * (x < 0.0 ? -1.0 / 6.0 : 1.0 / 6.0) : x; }

// The way of what the last picture shows at its texel k, from that picture to this one, in NDC: where the camera's move puts it (what stands still), and
// what it moved by itself from the picture before to the last one, once more. o_z: its depth in this picture.
vec2 went(ivec2 k, float z, out float o_z, out bool o_still)
{
    vec2 n = fma((vec2(k) + 0.5) / LAST.xy, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec4 now = fma(FWD[0], vec4(n.x), fma(FWD[1], vec4(n.y), fma(FWD[2], vec4(z), FWD[3])));
    vec3 was = fma(WAS[0].xyw, vec3(n.x), fma(WAS[1].xyw, vec3(n.y), fma(WAS[2].xyw, vec3(z), WAS[3].xyw)));
    vec2 m = texelFetch(WENT, k, 0).xy;
    vec2 own = vec2(unlog(m.x), m.y) - (n - was.xy / was.z);
    o_still = max(abs(own.x), abs(own.y)) < 0.0012;
    if (o_still) own = vec2(0.0);
    o_z = now.z / now.w;
    return now.xy / now.w - n + own;
}

#ifndef FARTHER
#define FARTHER 0.9        // this share of the other's depth (reversed) is clearly farther away
#endif
#ifndef STAIN
#define STAIN 1.08
#endif
vec2 motion(ivec2 k) { vec2 m = texelFetch(MOTION, k, 0).xy; return vec2(unlog(m.x), m.y); }
float older(float x) { return (x < 0.0 ? -1.0 : 1.0) * exp2(fma(min(abs(x), 2.2), 6.0, 2.0)); }
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
float least(vec4 v) { return min(min(v.x, v.y), min(v.z, v.w)); }
float depth(uint e) { return unpackHalf2x16(e >> 18).x; }
bool last_only(uint e) { return (e & 0x20000u) == 0u; }
ivec2 texel(uint e, ivec2 c) { return c + ivec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - ivec2(256, 128); }

// Something clearly nearer within two texels of texel k (the depths are the nearest of three by three already): the smoothed edge of that is in the
// picture here.
bool stained(uint e, ivec2 k)
{
    vec2 p = vec2(k) * TEXEL.xy, q = vec2(k + 1) * TEXEL.xy;
    vec4 a, b; float z;
    if (last_only(e)) { a = textureGather(BEFORE, p); b = textureGather(BEFORE, q); z = a.y; }
    else { a = textureGather(DEPTH, p); b = textureGather(DEPTH, q); z = a.y; }
    return max(most(a), most(b)) > z * STAIN;
}

#ifndef BESIDE
#define BESIDE 0.8         // what lies beside an edge fills a gap when it is this much farther than both of the gap's sides (reversed depth)
#endif
// Texel q of the last picture (l) or this one, and all around it, farther than zf.
bool clean(bool l, ivec2 q, float zf)
{
    vec2 end = l ? LAST.xy : VIEW[130].xy;
    if (any(lessThan(q, ivec2(1))) || any(greaterThan(vec2(q), end - 2.0))) return false;
    vec2 p0 = vec2(q) * TEXEL.xy, p1 = vec2(q + 1) * TEXEL.xy;
    return (l ? max(most(textureGather(BEFORE, p0)), most(textureGather(BEFORE, p1))) : max(most(textureGather(DEPTH, p0)), most(textureGather(DEPTH, p1)))) < zf;
}

// Texel k held inside of its picture's view (l: the last picture's), and whether a cell lies in the view.
ivec2 held(ivec2 k, bool l) { return ivec2(clamp(vec2(k), vec2(0.0), (l ? LAST.xy : VIEW[130].xy) - 1.0)); }
bool inside(ivec2 g) { return all(greaterThanEqual(g, ivec2(0))) && all(lessThan(vec2(g), VIEW[130].xy)); }

#ifndef ALIKE
#define ALIKE 8             // output pixels a frame
#endif
#ifndef SLIT
#define SLIT 8              // cells across, at most
#endif
// The motion of what cell g's mark e stands for.
vec2 way_of(uint e, ivec2 g)
{
    bool l = last_only(e), still; float zn;
    ivec2 k = held(texel(e, g), l);
    return l ? went(k, texelFetch(BEFORE, k, 0).x, zn, still) : motion(k);
}

// Both pictures show the place, says the last bit of the motion's y (half floats: 0.05 % of it).
vec2 told(vec2 m, bool both) { return unpackHalf2x16((packHalf2x16(m) & ~0x10000u) | (both ? 0x10000u : 0u)); }

// The console runs this in two steps (sf233): STEP 1 the short way, which leaves out the cells it is not for, STEP 2 those alone (they are told by the stencil). The GPU hands its pixels on in order: one group
// of 32 with a cell that goes the long way, a chain of a dozen reads that wait for each other, held up all that came after it, 0.35 ms became 1.05 with two cells in a hundred. Without STEP both in one.
void main()
{
    vec2 fc = gl_FragCoord.xy, at = fc * TEXEL.xy, half_ = TEXEL.xy * 0.5;
    uvec4 a = textureGather(MID, at - half_), b = textureGather(MID, at + half_);
    uint e = a.y, nearer = e + (16u << 18);
    if (max(max(a.w, b.y), max(max(a.x, b.z), max(a.z, b.x))) >= nearer)
    {
        // Something nearer beside it. A crack: nearer on both sides of it, left and right or above and below. Where a surface grows on the screen the cracks are
        // whole rows and columns of cells; where two of them cross, only the corners are nearer.
        uint n = max(max(min(a.x, b.z), min(a.z, b.x)), min(a.w, b.y));
        if (n < nearer)
        {
            uint n0 = textureLod(MID, fma(TEXEL.xy, vec2(1.0, -1.0), at), 0.0).x, n1 = textureLod(MID, fma(TEXEL.xy, vec2(-1.0, 1.0), at), 0.0).x;
            n = n0 < n1 ? n0 : n1;
        }
        if (n >= nearer) e = n;
    }
#if !defined(STEP) || STEP == 1
    if (!last_only(e))
    {
        // Nearly every cell: this picture shows it and nothing nearer has smoothed its edge into it (stained() below). In whole texels but without whole numbers,
        // whose conversions run at a quarter of the speed.
        vec2 u = (fc + vec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - vec2(256.0, 128.0)) * TEXEL.xy;
        float r0 = REACH(u - half_), r1 = REACH(u + half_);                   // three reads next to each other: the GPU waits once (sf240)
        vec2 m = textureLod(MOTION, u, 0.0).xy;
        if ((r0 > r1 ? r0 : r1) <= depth(e) * STAIN)
        {
            // The last bit of the motion's y, that both pictures show the place, is pass 1's (sf263) and goes through as it is.
            if (abs(m.x) >= 4.0) m.x = unlog(m.x);
            o = vec4(m, 0.0, 0.0);
            return;
        }
    }
#endif
#if defined(STEP) && STEP == 1
    discard;
#else
    ivec2 c = ivec2(fc), k = held(texel(e, c), last_only(e)), shift = ivec2(0);      // the texel whose motion this cell takes; how far beside it is read
    bool old = false, gap = false, l = last_only(e);
    vec2 m;
    if (e != 0u)
    {
        bool dirt = stained(e, k);
        if (l) { if (dirt) e = 0u; old = true; }
        else if (dirt)
        {
            // The last picture, if it shows the same place, clean.
            m = motion(k);
            vec2 was = fma(m, vec2(-TEXEL.w, TEXEL.w), (vec2(c) + 0.5) * VIEW[130].zw);
            float z = texelFetch(DEPTH, k, 0).x;
            vec4 d = textureGather(BEFORE, (was * LAST.xy + LAST.zw) * TEXEL.xy);
            old = all(greaterThanEqual(was, vec2(0.0))) && all(lessThan(was, vec2(1.0))) && least(d) > z * 0.95 && most(d) < z * 1.05;
        }
    }
    if (e == 0u)
    {
        // Neither picture shows what was here. A gap opens where two things move apart, and it is as wide as it is across its narrowest side: way, with d0 steps
        // back and d1 on to what lies there (0: nothing), u0 and u1 the marks; g the one that goes on into it.
        gap = true;
        int width = 1000, d0 = 0, d1 = 0;
        ivec2 way = ivec2(0);
        for (int i = 0; i < 4; i++)
        {
            ivec2 dir = i == 0 ? ivec2(1, 0) : i == 1 ? ivec2(0, 1) : i == 2 ? ivec2(1, 1) : ivec2(1, -1);
            int s0 = 0, s1 = 0;
            for (int j = 0, s = 1; j < 9 && (s0 == 0 || s1 == 0); j++, s += (s + 1) >> 1)
            {
                if (s0 == 0 && inside(c - dir * s) && texelFetch(MID, c - dir * s, 0).x != 0u) s0 = s;
                if (s1 == 0 && inside(c + dir * s) && texelFetch(MID, c + dir * s, 0).x != 0u) s1 = s;
            }
            int across = ((s0 != 0 ? s0 : 60) + (s1 != 0 ? s1 : 60)) * (i < 2 ? 2 : 3);     // a diagonal cell is longer
            if ((s0 | s1) != 0 && across < width) { width = across; d0 = s0; d1 = s1; way = dir; }
        }
        // Of the two that face each other there the one farther away goes on into the gap ...
        uint u0 = d0 != 0 ? texelFetch(MID, c - way * d0, 0).x : 0u, u1 = d1 != 0 ? texelFetch(MID, c + way * d1, 0).x : 0u;
        float z0 = depth(u0), z1 = depth(u1);
#if ALIKE > 0
        // A slit, between somebody's legs, between a sign's bars: where both sides move alike, what lies between them moves with them, for all one can see of it.
        if (u0 != 0u && u1 != 0u && d0 + d1 <= SLIT)
        {
            vec2 m0 = way_of(u0, c - way * d0), m1 = way_of(u1, c + way * d1), px = abs(m0 - m1) * OUT_SIZE.xy * 0.5;
            if (max(px.x, px.y) < float(ALIKE)) { o = vec4(told(mix(m0, m1, float(d0) / float(d0 + d1)), false), 0.0, 0.0); return; }
        }
#endif
        bool second = u0 == 0u || (u1 != 0u && (z1 < z0 * FARTHER || (z1 <= z0 * (1.0 / FARTHER) && d1 < d0)));
        e = second ? u1 : u0;
        // ... unless they stand apart, a sign's bars, with something farther between them. That is seen in the picture right beside their edges: the gap shows
        // what lies as far from the edge there as this cell from the edge's cell, by the edge's own motion (whole texels would tear it from row to row).
        int best = 1000;
        if (u0 != 0u && u1 != 0u)
        {
            float zf = depth(e) * BESIDE;
            for (int i = 0; i < 2; i++, way = -way)
            {
                int d = i == 0 ? d0 : d1, none = 0;
                for (int j = 0; j < 6 && d - none > 1; j++)                        // the edge itself: the steps above went past it
                {
                    int half_ = (d + none) >> 1;
                    if (texelFetch(MID, c - way * half_, 0).x != 0u) d = half_; else none = half_;
                }
                if (d >= best) continue;
                uint u = texelFetch(MID, c - way * d, 0).x;
                ivec2 q = texel(u, c - way * d);
                int far_ = max(d, 3);
                if (!clean(last_only(u), q + way * far_, zf)) far_ = 3;
                if (far_ == 3 && !clean(last_only(u), q + way * 3, zf)) continue;
                best = d; k = q; l = last_only(u); shift = way * (far_ - d);
            }
        }
        if (best == 1000)
        {
            // Not from its very edge, but from the first clean cell inside; this cell reads where that one reads.
            if (!second) way = -way;
            shift = way * (second ? d1 : d0);
            if (e == 0u) { e = 0x20000u | (256u << 8) | 128u; shift = ivec2(0); }
            float z = depth(e);
            ivec2 g = shift;
            for (int j = 0; j < 7 && inside(c + g); j++, g += way)
            {
                uint u = texelFetch(MID, c + g, 0).x;
                if (u != 0u && abs(depth(u) - z) <= z * 0.15 && !stained(u, held(texel(u, c + g), last_only(u)))) { e = u; shift = g; break; }
            }
            l = last_only(e);
            k = held(texel(e, c + shift), l);
        }
        old = l;
    }
    if (l) { float zn; bool still; m = went(k, texelFetch(BEFORE, k, 0).x, zn, still); }
    else m = motion(k);
    // Outside of the last picture there is nothing to take.
    vec2 was = abs(fma(m, vec2(-TEXEL.w, TEXEL.w), (vec2(c + shift) + 0.5) * VIEW[130].zw) - 0.5);
    old = old && max(was.x, was.y) < 0.5;
    m += vec2(shift) * VIEW[130].zw * (old ? vec2(-1.0, 1.0) / TEXEL.w : vec2(1.0, -1.0) / TEXEL.z);
    if (old) m.x = older(m.x);
    if (gap) m.y = older(m.y);
    o = vec4(told(m, false), 0.0, 0.0);
#endif
}
