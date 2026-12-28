#version 450 core
#define REDUCE 1
#define STEP_ 2
#define PLATE 1
// A picture ahead of time, pass "cells", second step (fga_cells.glsl with STEP_ 2 has the reasons): the cells fga_cells1 left out, empty ones and the world right beside somebody. The same ways; places and distances are floats, a texel's middle where they were its
// number: whole numbers cost a multiplication in three parts and a conversion for every question, and the search asks up to seventy.
layout (binding = 0) uniform usampler2D MID;     // point
layout (binding = 1) uniform sampler2D MOTION;
layout (binding = 2) uniform sampler2D DEPTH;
#ifdef PLATE
layout (binding = 4) uniform sampler2D BEHIND_Z; // the depth of the world behind people, output resolution, -1: nobody knows; point
#endif
#ifdef PLATE
layout (binding = 5) uniform sampler2D TILES;    // the tiles of 32 x 32 output pixels with somebody in them, but for those whose light has changed (sf358); point
// Whether any of the four depths round a place moves by itself. The same target seen as whole numbers: their last bits as they are, not four numbers turned back into halves.
layout (binding = 7) uniform usampler2D RAW;     // DEPTH, R16_Uint; point
uint lives(vec2 at) { uvec4 a = textureGather(RAW, at); return (a.x | a.y | a.z | a.w) & 1u; }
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
    vec4 L0;        // x: 0.004; zw: half of 1 / the output's size
    vec4 L1;        // xy: 2.5 / the output's size
};
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

layout (location = 0) out vec2 o;
#define FARTHER 0.9
#define STAIN 1.08
#define BESIDE 0.8
#define ALIKE 4.0           // output pixels: the slit's sides move alike
#define SLIT 8.0
#define WIDE 5.0
#define NONE 60.0           // nothing found
float older(float x) { return (x < 0.0 ? -1.0 : 1.0) * exp2(fma(min(abs(x), 2.2), 6.0, 2.0)); }
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
float depth(uint e) { return unpackHalf2x16(e >> 18).x; }
uint mark(vec2 p) { return textureLod(MID, p * TEXEL.xy, 0.0).x; }
vec2 texel(uint e, vec2 c) { return c + (vec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - vec2(256.0, 128.0)); }
vec2 held(vec2 k) { return clamp(k, vec2(0.5), VIEW_.xy - 0.5); }
bool inside(vec2 g) { return min(min(g.x, g.y), min(VIEW_.x - g.x, VIEW_.y - g.y)) > 0.0; }
bool ours(uint e) { return (e & 0x40000u) != 0u; }      // a mark of something that moves by itself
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
        if (max(abs(own.x), abs(own.y)) > 0.0012) way = fma(own, STEP.xx, way);
    }
    return way;
}
vec2 way_of(vec2 k) { return way_at(k * TEXEL.xy); }
#ifdef PLATE
// Somebody within two texels of the place t (in texels): what the picture shows there may hold something of them.
bool people(vec2 t)
{
    return (lives((t - 0.5) * TEXEL.xy) | lives((t + 0.5) * TEXEL.xy)) != 0u;
}
// ... and who goes another way than the world there: then they leave it, or it them. (Beside somebody who stands every cell would go the long way for nothing: 4.6 % of them for 0.7, 0.4 ms.)
#ifndef APART
#define APART 0.5       // output pixels a frame
#endif
#define FRONT 0.94
bool leaves(vec2 t)
{
    vec2 a = (t - 0.5) * TEXEL.xy, b = (t + 0.5) * TEXEL.xy;
    // (sf359) Nor somebody who is clearly behind this place, seen past its edge: a petal, a door frame in front of them. Nothing of them lies over it, and the plate has only what the thing in front hides now. (Halves as whole numbers grow as they do.)
    uvec4 a_ = textureGather(RAW, a), b_ = textureGather(RAW, b), l_ = max(a_ & (0u - (a_ & 1u)), b_ & (0u - (b_ & 1u))); uint n_ = max(max(l_.x, l_.y), max(l_.z, l_.w));
    if (n_ == 0u) return false;
    vec2 d_ = unpackHalf2x16(n_ | (a_.y << 16));
    if (d_.x < d_.y * FRONT) return false;
    vec2 m = textureLod(MOTION, t * TEXEL.xy, 0.0).xy; vec4 x0 = textureGather(MOTION, a, 0), x1 = textureGather(MOTION, b, 0), y0 = textureGather(MOTION, a, 1), y1 = textureGather(MOTION, b, 1);
    return max(most(max(abs(x0 - m.x), abs(x1 - m.x))) * SIZE.x, most(max(abs(y0 - m.y), abs(y1 - m.y))) * SIZE.y) > 2.0 * APART;
}
// The world that comes out at cell fc from behind somebody, w about its way: by the depth the plate remembers. 0: nobody stood there, or nobody knows what is behind; 1: the plate has it; 2: it has a guess.
#define SURFACE 0.06    // depths this close: the plate has the same surface
float remembered;       // the depth it was found at
int behind(vec2 fc, inout vec2 w)
{
    int r = 0;
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    for (int i = 0; i < 2; i++)
    {
        vec2 a = n - w, u = fma(a, vec2(0.5, -0.5), vec2(0.5));
        float z = most(textureGather(BEHIND_Z, u));       // (first: the place is done with sooner)
        if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u, vec2(1.0))) || !people(fma(u, VIEW_.xy, TEXEL.zw)) || z < 0.0) return 0;
        r = (packHalf2x16(vec2(z, 0.0)) & 1u) != 0u ? 2 : 1;
        remembered = z;
        vec4 to = fma(AHEAD[0], vec4(a.x), fma(AHEAD[1], vec4(a.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
        w = to.xy / to.w - a;
    }
    return r;
}
#endif
// Something clearly nearer within two texels of texel k: the smoothed edge of that is in the picture here.
bool stained(vec2 k)
{
#ifdef PLATE
    if (people(k) && (packHalf2x16(textureLod(DEPTH, k * TEXEL.xy, 0.0).xx) & 1u) == 0u) return true;      // the world right beside somebody
#endif
    vec4 a = textureGather(DEPTH, (k - 0.5) * TEXEL.xy), b = textureGather(DEPTH, (k + 0.5) * TEXEL.xy);
    return max(most(a), most(b)) > a.y * STAIN;
}
bool clean(vec2 q, float zf)
{
    if (any(lessThan(q, vec2(1.5))) || any(greaterThan(q, VIEW_.xy - 1.5))) return false;
#ifdef PLATE
    if (people(q)) return false;
#endif
    return max(most(textureGather(DEPTH, (q - 0.5) * TEXEL.xy)), most(textureGather(DEPTH, (q + 0.5) * TEXEL.xy))) < zf;
}
void main()
{
    vec2 fc = gl_FragCoord.xy, at = fc * TEXEL.xy;
    uvec4 a = textureGather(MID, at + REST.zw), b = textureGather(MID, at - REST.zw);
    uint e = a.y, nearer = e + (16u << 18);
    if (max(max(a.w, b.y), max(max(a.x, b.z), max(a.z, b.x))) >= nearer)
    {
        uint n = max(max(min(a.x, b.z), min(a.z, b.x)), min(a.w, b.y));
        if (n < nearer)
        {
            uint n0 = textureLod(MID, fma(TEXEL.xy, vec2(1.0, -1.0), at), 0.0).x, n1 = textureLod(MID, fma(TEXEL.xy, vec2(-1.0, 1.0), at), 0.0).x;
            n = n0 < n1 ? n0 : n1;
        }
        if (n >= nearer) e = n;
    }
    bool done = false;
#ifdef PLATE
    // The world right beside somebody: the plate has it clean; and what nobody knows clean is filled from around, as what is empty.
    // (Where the light has changed, a flash, the plate still has the old one: a dark line round everybody in every second picture. The runtime names no such tile here, sf358.)
    if (e != 0u && !ours(e) && textureLod(TILES, (held(texel(e, fc)) - TEXEL.zw) * TILE_.xy, 0.0).x > 0.5 && leaves(held(texel(e, fc))))
    {
        vec2 w = way_of(held(texel(e, fc)));
        // (sf359) And only where it remembers this very surface: a flower in front of somebody, moved there by the camera, hides carpet, and the plate still had the carpet: a red line round every petal. Then the picture's own stays.
        int r = behind(fc, w); bool same = r != 1 || abs(remembered - depth(e)) <= SURFACE * depth(e);
        if (r == 1 && same) { o = vec2(older(w.x), w.y); done = true; }
        if (same) e = 0u;
    }
#endif
    if (done) { }
    else if (e != 0u) o = way_of(held(texel(e, fc)));
    else
    {
        float width = 1000.0, d0 = NONE, d1 = NONE; vec2 way = vec2(0.0);
        for (int i = 0; i < 4; i++)
        {
            vec2 dir = vec2(i == 1 ? 0.0 : 1.0, i == 0 ? 0.0 : i == 3 ? -1.0 : 1.0);
            float s0 = NONE, s1 = NONE, s = 1.0, k = i < 2 ? 2.0 : 3.0;
            while (s < NONE)            // 1, 2, 3, 5, 8, 12, 18, 27, 41
            {
                vec2 p = fma(dir, vec2(-s), fc), q = fma(dir, vec2(s), fc);
                uint a = mark(p), b = mark(q);
                if (a != 0u && inside(p)) s0 = min(s0, s);
                if (b != 0u && inside(q)) s1 = min(s1, s);
                // Done: both sides are there, or it cannot be narrower than what is found already.
                if (max(s0, s1) < NONE || (min(s0, s) + min(s1, s)) * k >= width) break;
                s = floor(fma(s, 1.5, 0.5));
            }
            float across = (s0 + s1) * k;
            if (min(s0, s1) < NONE && across < width) { width = across; d0 = s0; d1 = s1; way = dir; }
        }
        uint u0 = d0 < NONE ? mark(fma(way, vec2(-d0), fc)) : 0u, u1 = d1 < NONE ? mark(fma(way, vec2(d1), fc)) : 0u;
        float z0 = depth(u0), z1 = depth(u1);
        if (max(d0, d1) < NONE && d0 + d1 <= SLIT)
        {
            vec2 m0 = way_of(held(texel(u0, fma(way, vec2(-d0), fc)))), m1 = way_of(held(texel(u1, fma(way, vec2(d1), fc)))), px = abs(m0 - m1) * SIZE.xy * 0.5;
            if (max(px.x, px.y) < ALIKE) { o = mix(m0, m1, d0 / (d0 + d1)); done = true; }
        }
        if (!done)
        {
            // The farther side's; of two as far away the world's, not that of somebody who moves: whoever runs along a wall is as far away as it, and their rim was put into the ground they had just left, column by column. Else the nearer cell's.
            bool second = u0 == 0u || (u1 != 0u && (z1 < z0 * FARTHER || (z1 <= z0 * (1.0 / FARTHER) && (ours(u0) != ours(u1) ? ours(u0) : d1 < d0))));
            e = second ? u1 : u0;
#ifdef PLATE
            // Ground that comes out from behind somebody: the plate remembers it. (A guess is for what is wide: a narrow gap is closed from its sides.)
            if (e != 0u && !ours(e))
            {
                vec2 w = way_of(held(texel(e, fma(way, vec2(second ? d1 : -d0), fc))));
                int r = behind(fc, w);
                if (r == 1 || (r == 2 && d0 + d1 > WIDE)) { o = vec2(older(w.x), w.y); done = true; }
            }
#endif
            if (!done)
            {
                float best = 1000.0; vec2 k = vec2(0.0), shift = vec2(0.0);
                if (max(d0, d1) < NONE)
                {
                    float zf = depth(e) * BESIDE;
                    for (int i = 0; i < 2; i++)
                    {
                        float d = i == 0 ? d0 : d1, none = 0.0;
                        for (int j = 0; j < 6 && d - none > 1.0; j++)
                        {
                            float h = floor((d + none) * 0.5);
                            if (mark(fma(way, vec2(-h), fc)) != 0u) d = h; else none = h;
                        }
                        if (d < best)
                        {
                            vec2 p = fma(way, vec2(-d), fc), q = texel(mark(p), p);
                            float far_ = max(d, 3.0);
                            bool good = clean(fma(way, vec2(far_), q), zf);
                            if (!good) { far_ = 3.0; good = clean(fma(way, vec2(3.0), q), zf); }
                            if (good) { best = d; k = held(q); shift = way * (far_ - d); }
                        }
                        way = -way;
                    }
                }
                if (best == 1000.0)
                {
                    if (!second) way = -way;
                    shift = way * (second ? d1 : d0);
                    if (e == 0u) { e = 0x20000u | (256u << 8) | 128u; shift = vec2(0.0); }
                    float z = depth(e);
                    vec2 g = shift; bool go = true;
                    for (int j = 0; j < 7 && go; j++)
                    {
                        go = inside(fc + g);
                        if (go)
                        {
                            uint u = mark(fc + g);
                            if (u != 0u && abs(depth(u) - z) <= z * 0.15) { if (!stained(held(texel(u, fc + g)))) { e = u; shift = g; go = false; } }
                            g += way;
                        }
                    }
                    k = held(texel(e, fc + shift));
                }
                // This cell reads where that one reads: the way is so much shorter as the two lie apart.
                vec2 w = way_of(k) - shift * VIEW_.zw * vec2(2.0, -2.0);
                o = vec2(w.x, older(w.y));
            }
        }
    }
}
