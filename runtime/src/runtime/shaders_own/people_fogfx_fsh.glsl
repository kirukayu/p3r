#version 450 core
#define FX 1
// The world behind people, where nobody has seen it (people_plate.glsl): the picture's ground in small, without anybody. Pass 1, a pixel a tile of 32 x 32 output pixels, where somebody is in the tile or beside it: sixteen places of the newest picture, and of them those
// that are the world's.
//   o     their mean colour, times how many of the sixteen they are; and that
//   o_z   their mean depth, times the same; y: (sf476) the depth of the nearest of them, as it is; zw: (7.32) how many of the sixteen are ground that has taken another one's place since the last picture, and how many are ground at all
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
#ifndef BENCH
layout (binding = 5) uniform sampler2D BEFORE;   // the last frame's DEPTH; point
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
layout (location = 1) out vec4 o_z;
layout (location = 2) out vec4 who;
layout (location = 3) out vec4 who_z;            // x: their depth, times the same; (7.32) y: how many of the sixteen are somebody's, seen in both pictures, and look like something else than a picture ago: smoke, a flash, a ring of a blast lies over him; z: how many are somebody's, seen in both; w: in every tile: 1: eight of the sixteen and more have become another colour altogether without having moved (people_cover.glsl asks)
#ifndef COVER
#define COVER 0.15
#endif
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
#ifndef BENCH
// (7.32) Ground that the last picture had not shown there, though it was nobody who is drawn once more that stood before it: the one ground has been taken away and another one stands in its place. Behind the common attack a light blue wall, which goes with the camera and so counts as something that moves by itself, gives way
// to the hall far behind it in a circle that grows. (By tiles that nobody was in the wall was somebody: rags and a second circle stayed.) No more than eight pixels away: what a camera on its way brings out from behind a pillar is no other ground. Pass 1 writes 4 to the power of the way where there is no history.
#define OTHER(m_) ((packHalf2x16(vec2((m_).y, 0.0)) & 1u) == 0u && abs((m_).y) < 4.0)
float another(vec2 m_, vec2 p_, vec3 n_)
{
    vec2 l_ = fma(vec2(abs(m_.x) < 4.0 ? m_.x : (m_.x < 0.0 ? -1.0 : 1.0) * (log2(abs(m_.x)) - 2.0) * (1.0 / 6.0), m_.y), vec2(-0.5, 0.5) * SIZE.xy, p_), o_ = l_ - p_;
    if (dot(o_, o_) >= 64.0) return 0.0;
    vec4 b_ = textureGather(BEFORE, fma(l_, THERE.xy, THERE.zw) * TEXEL.xy); uvec2 k_ = uvec2(packHalf2x16(b_.xy), packHalf2x16(b_.zw));
    if (((k_.x | k_.y) & 0x20002u) != 0u) return 0.0;
    vec3 d_ = abs(n_ - textureLod(LAST, l_ * SIZE.zw, 0.0).rgb); return step(0.2, max(max(d_.r, d_.g), d_.b));
}
#endif
#ifndef NEAR_ENOUGH
#define NEAR_ENOUGH 0.5
#endif
void main()
{
    vec2 k = gl_FragCoord.xy, s_ = TEXEL.zw * 32.0;
    vec4 a = textureGather(TILES, (k - 0.5) * s_), b = textureGather(TILES, (k + 0.5) * s_); float c = max(textureLod(TILES, (k + vec2(1.0, -1.0)) * s_, 0.0).x, textureLod(TILES, (k + vec2(-1.0, 1.0)) * s_, 0.0).x);
    o = who = vec4(0.0); o_z = vec4(0.0); who_z = vec4(0.0); float gone_ = 0.0, all_ = 0.0, cov_ = 0.0, seen_ = 0.0, hard_ = 0.0;
#ifdef FX
    bool idle = false; float fx_ = 0.0, swap_ = 0.0;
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
    // (7.32) The sixteen places a row at a time, and of a row everything that waits for nothing at once: this pass has nine hundred pixels, all of them are at work together, and what it takes is how many reads each of them waits for one after the other: some hundred and fifty, now a dozen.
    for (int r_ = 0; r_ < 4; r_++)
    {
        vec2 p0 = at + vec2(0.0, float(r_) * 8.0), p1 = p0 + vec2(8.0, 0.0), p2 = p0 + vec2(16.0, 0.0), p3 = p0 + vec2(24.0, 0.0);
#define AT_(p_) (fma(p_, HERE.xy, HERE.zw) * TEXEL.xy)
#define WAY_(p_) way(min(fma(p_, HERE.xy, HERE.zw), HERE.xy * SIZE.xy - 0.5) * TEXEL.xy)      // (a place of the picture is never so near its edge that this moves it)
        vec3 n0 = textureLod(NOW, p0 * SIZE.zw, 0.0).rgb, n1 = textureLod(NOW, p1 * SIZE.zw, 0.0).rgb, n2 = textureLod(NOW, p2 * SIZE.zw, 0.0).rgb, n3 = textureLod(NOW, p3 * SIZE.zw, 0.0).rgb;
        vec2 g0 = WAY_(p0), g1 = WAY_(p1), g2 = WAY_(p2), g3 = WAY_(p3);
        uvec2 k0 = theirs(AT_(p0)), k1 = theirs(AT_(p1)), k2 = theirs(AT_(p2)), k3 = theirs(AT_(p3));
        vec4 d4 = vec4(textureLod(DEPTH, AT_(p0), 0.0).x, textureLod(DEPTH, AT_(p1), 0.0).x, textureLod(DEPTH, AT_(p2), 0.0).x, textureLod(DEPTH, AT_(p3), 0.0).x);
        for (int h_ = 0; h_ < 2; h_++)      // two and two: where each was in the last picture, and the four places round that
        {
            vec2 pa = h_ == 0 ? p0 : p2, pb = h_ == 0 ? p1 : p3, ga = h_ == 0 ? g0 : g2, gb = h_ == 0 ? g1 : g3; vec3 na = h_ == 0 ? n0 : n2, nb = h_ == 0 ? n1 : n3;
            vec2 va = fma(ga, vec2(-0.5, 0.5), pa * SIZE.zw), vb = fma(gb, vec2(-0.5, 0.5), pb * SIZE.zw);
#ifdef FX
            vec2 e_ = SIZE.zw * 0.75;
            vec3 a0_ = textureLod(LAST, va + e_, 0.0).rgb, a1_ = textureLod(LAST, va - e_, 0.0).rgb, a2_ = textureLod(LAST, va + vec2(e_.x, -e_.y), 0.0).rgb, a3_ = textureLod(LAST, va + vec2(-e_.x, e_.y), 0.0).rgb;
            vec3 b0_ = textureLod(LAST, vb + e_, 0.0).rgb, b1_ = textureLod(LAST, vb - e_, 0.0).rgb, b2_ = textureLod(LAST, vb + vec2(e_.x, -e_.y), 0.0).rgb, b3_ = textureLod(LAST, vb + vec2(-e_.x, e_.y), 0.0).rgb;
#endif
#if LIT
            vec3 la = textureLod(LAST, va, 0.0).rgb, lb = textureLod(LAST, vb, 0.0).rgb;
#endif
#ifdef FX
#define FX_(way_, p_, n_, a_, b_, c_, f_) { \
            if (OTHER(way_)) swap_ += another(way_, p_, n_); \
            vec3 d_ = max(n_ - max(max(a_, b_), max(c_, f_)), min(min(a_, b_), min(c_, f_)) - n_); float e9_ = (packHalf2x16(vec2(way_.y, 0.0)) & 1u) != 0u && max(abs(way_.x), abs(way_.y)) < 4.0 ? max(max(d_.r, d_.g), d_.b) : 0.0; \
            fx_ += e9_ > 0.06 ? 1.0 : 0.0; hard_ += e9_ > 0.2 ? 1.0 : 0.0; }
            FX_(ga, pa, na, a0_, a1_, a2_, a3_)
            FX_(gb, pb, nb, b0_, b1_, b2_, b3_)
            if (!idle)
#endif
            for (int j_ = 0; j_ < 2; j_++)
            {
                vec2 p = j_ == 0 ? pa : pb, m = j_ == 0 ? ga : gb; vec3 n = j_ == 0 ? na : nb; uvec2 k_ = (h_ == 0 ? (j_ == 0 ? k0 : k1) : (j_ == 0 ? k2 : k3)) & 1u;
                float d = h_ == 0 ? (j_ == 0 ? d4.x : d4.y) : (j_ == 0 ? d4.z : d4.w), in_ = step(p.x, SIZE.x) * step(p.y, SIZE.y), w = float(1u - k_.x) * in_, v = float(k_.y) * in_ * float(d > 1e-6 && (packHalf2x16(vec2(d, 0.0)) & 3u) == 3u);     // (of one who is less than half there the depth says nothing; (sf403) and only who is drawn once more)
#if LIT
                // (the last bit of the way: both pictures show the place; 4 and more: no history)
                if (max(w, v) > 0.0 && (packHalf2x16(vec2(m.y, 0.0)) & 1u) != 0u && max(abs(m.x), abs(m.y)) < 4.0)
                {
                    vec3 g_ = n - (j_ == 0 ? la : lb);
                    if (w > 0.0) { if ((packHalf2x16(vec2(d, 0.0)) & 1u) == 0u) { change += vec4(g_, 1.0); } }        // (7.32: not of what moves by itself and is nobody)
                    else { g_ = abs(g_); seen_ += 1.0; cov_ += step(COVER, max(max(g_.r, g_.g), g_.b)); }
                }
                if (w > 0.0) { all_ += 1.0; if (OTHER(m)) gone_ += another(m, p, n); }
#endif
                if (w > 0.0) near_ = max(near_, d);
#if FAR_GROUND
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
        }
    }
#if LIT
    change *= 1.0 / 16.0;
#endif
#ifdef FX
    fx = vec4(fx_ * (1.0 / 16.0));
    if (idle) { gone_ = swap_; all_ = 16.0; }
#endif
    o = s * (1.0 / 16.0); o_z = vec4(z, near_ * 16.0, gone_, all_) * (1.0 / 16.0); who = q * (1.0 / 16.0); who_z = vec4(vec3(qz, cov_, seen_) * (1.0 / 16.0), step(7.5, hard_));
}
