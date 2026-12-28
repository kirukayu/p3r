#version 450 core
#define FX 1
// The world behind people, where nobody has seen it (people_plate.glsl): the picture's ground in small, without anybody. Pass 1, a pixel a tile of 32 x 32 output pixels, where somebody is in the tile or beside it: sixteen places of the newest picture, and of them those
// that are the world's.
//   o     their mean colour, times how many of the sixteen they are; and that
//   o_z   their mean depth, times the same; y: (sf476) the depth of the nearest of them, as it is
//   fx    (sf419, FX) how much of the tile has changed without having moved, in every tile (../ahead/late_fx.glsl has the reasons)
//   who, who_z   the same of those that are somebody's, through and through: a part of somebody that neither picture shows takes its colour there (people_over.glsl)
#ifndef LIT
#define LIT 1
#endif
#ifndef FAR_GROUND
#define FAR_GROUND 1        // (sf472) 963 3.4 -> 3.0 per cent, 974 5.5 -> 5.3
#endif
#ifndef FAR_BY
#define FAR_BY 2.0
#endif
#ifdef BENCH
layout (binding = 0) uniform sampler2D MOTION_;
uvec2 theirs(vec2 t) { vec4 a = textureGather(MOTION_, t, 0); uvec4 k = uvec4(packHalf2x16(vec2(a.x, 0.0)), packHalf2x16(vec2(a.y, 0.0)), packHalf2x16(vec2(a.z, 0.0)), packHalf2x16(vec2(a.w, 0.0))); return uvec2(k.x | k.y | k.z | k.w, k.x & k.y & k.z & k.w); }
vec2 way(vec2 t) { return textureLod(MOTION_, t, 0.0).xy; }
#else
layout (binding = 0) uniform usampler2D MOTION;  // pass 1's, seen as whole numbers (R16G16_Uint); the last bit of x: somebody is within a texel; point
uvec2 theirs(vec2 t) { uvec4 k = textureGather(MOTION, t, 0); return uvec2(k.x | k.y | k.z | k.w, k.x & k.y & k.z & k.w); }       // any of the four, all of them
vec2 way(vec2 t) { uvec2 k = textureLod(MOTION, t, 0.0).xy; return unpackHalf2x16(k.x | (k.y << 16)); }
#endif
layout (binding = 1) uniform sampler2D DEPTH;    // pass 1's; point
layout (binding = 2) uniform sampler2D NOW;      // this frame's picture, as the history has it; bilinear
layout (binding = 3) uniform sampler2D TILES;    // the tiles somebody is in; point
#if LIT
layout (binding = 4) uniform sampler2D LAST;     // the last frame's picture; bilinear
#endif
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // the output; 1 / it
    vec4 HERE;      // xy: texels of the view to a pixel of the output; zw: the jitter, texels
    vec4 THERE;     // the last frame's
    vec4 TEXEL;     // xy: 1 / the size of the depths' textures; zw: 1 / the size of the tiles' texture in pixels
    vec4 BACK[4];   // this frame's clip space to the last one's (the view buffer's 122 to 125)
    vec4 WHAT;      // x: 1: there is no last frame
#ifndef BENCH
    vec4 HALF;      // x: 1: what shows through whoever fades is there (sf437); y: 1: a guess goes on with what lies beside it (sf470), and so many more as places of its line in the last picture are looked at first (sf471); zw: half of 1 / the output's size
#endif
};
#ifdef BENCH
#define HALF (SIZE * 0.5)
#endif

layout (location = 0) out vec4 o;
layout (location = 1) out vec2 o_z;
layout (location = 2) out vec4 who;
layout (location = 3) out float who_z;
#if LIT
layout (location = 4) out vec4 change;           // (sf404) by how much the ground here has changed since the last picture without having moved, times how much of it both pictures show; and that
#endif
#ifdef FX
layout (location = 5) out vec4 fx;
#endif
#ifndef FARTHER
#define FARTHER 1
#endif
#define BODY 1.12        // depths as close as that: one body
#ifndef NEAR_ENOUGH
#define NEAR_ENOUGH 0.5
#endif
void main()
{
    vec2 k = gl_FragCoord.xy, s_ = TEXEL.zw * 32.0;
    vec4 a = textureGather(TILES, (k - 0.5) * s_), b = textureGather(TILES, (k + 0.5) * s_); float c = max(textureLod(TILES, (k + vec2(1.0, -1.0)) * s_, 0.0).x, textureLod(TILES, (k + vec2(-1.0, 1.0)) * s_, 0.0).x);
    o = who = vec4(0.0); o_z = vec2(0.0); who_z = 0.0;
#ifdef FX
    bool idle = false; float fx_ = 0.0;
#endif
#if LIT
    change = vec4(0.0);
#endif
    vec2 side = min(k, 1.0 / s_ - k);          // (the tiles along the picture's sides: people_edge.glsl)
    if (max(max(max(max(a.x, a.y), max(a.z, a.w)), max(max(b.x, b.y), max(b.z, b.w))), c) < NEAR_ENOUGH && min(side.x, side.y) > 1.0)       // nobody asks for this one
#ifdef FX
        idle = true;
#else
        return;
#endif
    vec4 s = vec4(0.0), q = vec4(0.0); float z = 0.0, qz = 0.0, near_ = 0.0; vec2 at = fma(k, vec2(32.0), vec2(-11.5));
    for (int i = 0; i < 16; i++)
    {
        vec2 p = at + vec2(float(i & 3), float(i >> 2)) * 8.0, t = fma(p, HERE.xy, HERE.zw) * TEXEL.xy; vec3 n = textureLod(NOW, p * SIZE.zw, 0.0).rgb;
#ifdef FX
        {
            vec2 g = way(min(fma(p, HERE.xy, HERE.zw), HERE.xy * SIZE.xy - 0.5) * TEXEL.xy);
            if ((packHalf2x16(vec2(g.y, 0.0)) & 1u) != 0u && max(abs(g.x), abs(g.y)) < 4.0)
            {
                vec2 v_ = fma(g, vec2(-0.5, 0.5), p * SIZE.zw), e_ = SIZE.zw * 0.75; vec3 a_ = textureLod(LAST, v_ + e_, 0.0).rgb, b_ = textureLod(LAST, v_ - e_, 0.0).rgb, c_ = textureLod(LAST, v_ + vec2(e_.x, -e_.y), 0.0).rgb, f_ = textureLod(LAST, v_ + vec2(-e_.x, e_.y), 0.0).rgb;
                vec3 d_ = max(n - max(max(a_, b_), max(c_, f_)), min(min(a_, b_), min(c_, f_)) - n); fx_ += max(max(d_.r, d_.g), d_.b) > 0.06 ? 1.0 : 0.0;
            }
        }
        if (idle) continue;
#endif
        uvec2 k_ = theirs(t) & 1u; float in_ = step(p.x, SIZE.x) * step(p.y, SIZE.y), d = textureLod(DEPTH, t, 0.0).x, w = float(1u - k_.x) * in_, v = float(k_.y) * in_ * float(d > 1e-6 && (packHalf2x16(vec2(d, 0.0)) & 3u) == 3u);     // (of one who is less than half there the depth says nothing; (sf403) and only who is drawn once more: the speech bubble over a girl's head is as far away as she is, and a piece of her hair was light blue, film zo.lounge)
#ifdef BENCH
        if (max(max(n.r, n.g), n.b) < 0.002) w = 0.0;       // (outside a recording's window there is nothing)
#endif
#if LIT
        vec2 m = way(t);        // (its last bit: both pictures show the place; 4 and more: no history)
        if (w > 0.0 && (packHalf2x16(vec2(m.y, 0.0)) & 1u) != 0u && max(abs(m.x), abs(m.y)) < 4.0) change += vec4(n - textureLod(LAST, fma(m, vec2(-0.5, 0.5), p * SIZE.zw), 0.0).rgb, 1.0);
#endif
        if (w > 0.0) near_ = max(near_, d);
#if FAR_GROUND
        // (sf472) What stands before somebody is not the ground behind him: of two depths in one tile the farther one, as for two people below.
        if (w > 0.0)
        {
            float m_ = z / max(s.a, 1.0);
            if (s.a == 0.0 || d < m_ * (1.0 / FAR_BY)) { s = vec4(n, 1.0); z = d; }
            else if (d < m_ * FAR_BY) { s += vec4(n, 1.0); z += d; }
        }
#else
        s = fma(vec4(n, 1.0), vec4(w), s); z = fma(d, w, z);
#endif
#if FARTHER
        // (sf405) Two of them in one tile, one behind the other: the farther one. Whoever's colour is asked for stands behind somebody (people_fsh.glsl): between the two their mean depth was nobody's, and a shoe beside the other one's shoulder was missing for a picture (film zo.left).
        if (v > 0.0)
        {
            float m_ = qz / max(q.a, 1.0);
            if (q.a == 0.0 || d < m_ * (1.0 / BODY)) { q = vec4(n, 1.0); qz = d; }
            else if (d < m_ * BODY) { q += vec4(n, 1.0); qz += d; }
        }
#else
        q = fma(vec4(n, 1.0), vec4(v), q); qz = fma(d, v, qz);
#endif
    }
#if LIT
    change *= 1.0 / 16.0;
#endif
#ifdef FX
    fx = vec4(fx_ * (1.0 / 16.0));
#endif
    o = s * (1.0 / 16.0); o_z = vec2(z * (1.0 / 16.0), near_); who = q * (1.0 / 16.0); who_z = qz * (1.0 / 16.0);
}
