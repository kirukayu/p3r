#version 450 core
#define FOUR 1
#define MADE 1
// People drawn once more, pass "who": which place of which picture each pixel of them shows. Their colours are the upscaler's own, of the newest picture; what that one hides (a leg behind the other) the last one still showed.
//   o.xy   the place, texture coordinates, (x + 0.25) / 1.5
//   o.z    1: the newest picture's; 0.5: the last one's; 0.25: neither shows it: what lies there now, a part of themselves; 0: the same, and what lies there is somebody else: o.xy is a colour then (red and green in x), that of the
//          rest of them round there
//   o.w    how much of them there is; 0: nobody
// (Whoever comes out of the fade before the camera or goes into it was paler in the last picture, or darker: light dots along a jacket's edge. For them it is not asked.)
layout (early_fragment_tests) in;
layout (binding = 0) uniform sampler2D DEPTH;    // pass 1's, of the newest picture; point
layout (binding = 1) uniform sampler2D BEFORE;   // ... of the last one
layout (binding = 3) uniform usampler2D RAW;     // DEPTH once more, as whole numbers (R16_Uint)
#ifdef MADE
layout (binding = 2) uniform usampler2D MID;     // the marks of the world in the made picture (fga_mark.glsl); point
layout (binding = 6) uniform sampler2D CELLS;    // its cells: what it shows of the world where (fga_cells.glsl); point
#endif
layout (binding = 7) uniform sampler2D BEHIND_Z; // the depth of the world behind people in the newest picture, output resolution; its last bit: a guess; -1: nobody knows; point
layout (binding = 4) uniform sampler2D CROWD;    // the newest picture's people in small (people_fog.glsl), a pixel a tile of 32 x 32: their colour times how much of the tile they are, and that; bilinear
layout (binding = 5) uniform sampler2D CROWD_Z;  // x: their depth, times the same
layout (binding = 8) uniform sampler2D MOTION;   // pass 1's; point
#ifndef MADE
layout (binding = 9) uniform sampler2D FADED;    // the marks of who fades, where NEAR_.w is not 0; point
layout (binding = 6) uniform sampler2D BLAST;    // (7.32) people_cover.glsl's: one pixel
#define CALM 0.008       // o.w: somebody who is left as the picture has him (people_over.glsl)
#endif
layout (binding = 2, std140) uniform Ours
{
    vec4 SIZE;      // xy: the output, zw: 1 over it
    vec4 VIEW_;     // xy: the view in texels, zw: 1 over it
    vec4 TEXEL;     // xy: 1 / the size of the input-sized targets; zw: the jitter, texels
    vec4 LAST_;     // the last picture's view in texels, its jitter
    vec4 NEAR_;     // x: the z of clip space; y: 0: there is no last picture to go by
    vec4 MAP_;      // xy: a pixel of the output to the tile maps' texture coordinates; z: how much of a change that did not move is taken back
    vec4 SIDE_;     // the made picture's: how far in from the left, the top, the right, the bottom it shows what the newest one has not, for whatever is eight metres away or more; output pixels (people_edge.glsl)
    vec4 NIGH_;     // ... for what is two metres away as well
    vec4 FOUR_;     // x: 1: "who" was worked out for four pixels at once (people_fsh.glsl, FOUR); y: output pixels: so much farther in their colour is taken where their outline runs in the picture it comes from; z: whoever fades counts as somebody up to this mark (people_fsh.glsl: fast)
    vec4 PULL0_;    // (sf519) the made picture's rim, where it gives way (people_out.glsl): begins there on the left, at the top, on the right, at the bottom; output pixels
    vec4 PULL1_;    // ... by so much for every pixel farther out, squared, where the side begins (its top, its left)
    vec4 PULL2_;    // ... and by so much more with every pixel along the side
    vec4 PULL3_;    // the same for a vertex, half the picture is 1: how far out it begins: left, top, right, bottom
    vec4 PULL4_;    // ... by how much in the middle of the side
    vec4 PULL5_;    // ... and by how much more along it
};
// Pass 1's depth: the nearest around a texel; its last bit: it moves by itself; the one before that: it is drawn once more.
uint drawn(vec4 z) { uvec2 k = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); k &= k >> 1; return (k.x | k.y) & 0x10001u; }
float least(vec4 v) { return min(min(v.x, v.y), min(v.z, v.w)); }
// (sf519) The place of the made picture's world that its pixel p shows: the rim gives way (people_out.glsl).
vec2 here(vec2 p) { vec4 d = max(vec4(PULL0_.xy - p, p - PULL0_.zw), vec4(0.0)), k = d * d * max(fma(PULL2_, p.yxyx, PULL1_), vec4(0.0)); return p + k.xy - k.zw; }
// (7.32) What the game lays over its whole picture and that hangs on the place on the screen, not on what is shown there: the darkening towards the rim in its last pass (the light times (1 + k r^2)^-2), the dark hour's own circle of darkness with its haze, a gradient of three colours on top (the last two are materials behind that pass,
// 3b743df6 and 9e8fa74e, 41e4d744, 6b6c1d19). A made picture is the last one moved on, and all that went with it: while the camera turned both sides of every made picture were lighter or darker than the own ones round it, thirty times a second: by 1.3 of 255 by day (films bs1, rk1), by 4 in the dark hour (film
// st1.F204_101). So it is taken off where a colour lay in the newest picture, and laid on where it is shown. How strong each of them is the runtime reads out of the constants the game draws them with (nvn_dk.c, rims_seen).
layout (binding = 4, std140) uniform Rims
{
    vec4 RIMS_;     // x: 1: the darkening towards the rim; 2: the dark hour; y: a test's; z: 1: there is a gradient; w: k of the darkening
    vec4 HOUR_;     // the dark hour: x: how much is taken of the light at the very edge; y: 1 over how far its haze reaches; z: how sharply that begins; w: how often the clouds' picture stands across the screen
    vec4 CLOUD_;    // ... what the clouds do to a colour; w: how far they have gone by
    vec4 LEFT_;     // the gradient: LEFT_ + ACROSS_ u (1 - v) + DOWN_ v
    vec4 ACROSS_;
    vec4 DOWN_;
    vec4 GLOW_;     // the dark hour: the haze's own light
};
layout (binding = 20) uniform sampler2D RIMS;    // people_rims.glsl's; bilinear. By day x: 2.2 times the logarithm of what the light is taken times towards the rim. In the dark hour x: the clouds, y: how much of the haze, a: the darkness, times the colour
vec4 rims_at(vec2 u) { return textureLod(RIMS, fma(u, vec2(62.0 / 64.0, 34.0 / 36.0), vec2(1.0 / 64.0, 1.0 / 36.0)), 0.0); }
vec3 rims_over(vec2 u) { return fma(ACROSS_.rgb, vec3(fma(u.x, -u.y, u.x)), fma(DOWN_.rgb, vec3(u.y), LEFT_.rgb)); }
vec3 hour_on(vec3 c, vec4 m) { return fma(CLOUD_.rgb * m.x, min(c, 1.0 - c), fma(GLOW_.rgb, vec3(m.y), c)) * m.a; }      // (an overlay, as painters' programs have it: a dark colour times so much, a light one's distance to white)
// From one place to another. Where the clouds are thick a colour times so much is less than nothing, the picture has black there, and what was under it nobody knows: it stays black. (Taken back and laid on anew it was divided by next to nothing along the clouds' edge: a string of red and blue dots, film rt3.F206_101.)
vec3 hour(vec3 c, vec4 m, vec4 n)
{
    vec3 s = CLOUD_.rgb * m.x, t = CLOUD_.rgb * n.x, f = 1.0 + s; c = fma(GLOW_.rgb, vec3(-m.y), c / m.a);
    vec3 i = c * (max(1.0 + t, vec3(0.15)) / max(f, vec3(0.15))), j = fma((c - s) / max(1.0 - s, vec3(0.15)), 1.0 - t, t);
    return fma(GLOW_.rgb, vec3(n.y), mix(i, j, step(max(f * 0.5, vec3(0.02)), c))) * n.a;
}
// c: a colour of the newest picture; at: where it lies there, to: where it is shown; output pixels.
// (A hundredth more light is 0.022 c c (1 - c) more on the screen: measured on films of the lounge, next/vig2.py. The game's own curve and its grading are a table.)
vec3 rim(vec3 c, vec2 at, vec2 to)
{
    vec2 a = at * SIZE.zw, b = to * SIZE.zw;
    if (RIMS_.z > 0.5) c -= rims_over(a);
    if (RIMS_.x > 0.5)
    {
        vec4 m = rims_at(a), n = rims_at(b);
        if (RIMS_.x > 1.5) c = hour(c, m, n);
        else c *= fma(fma(-c, c, c), vec3(n.x - m.x), vec3(1.0));
    }
    if (RIMS_.z > 0.5) c += rims_over(b);
    return c;
}


#ifdef FOUR
// (sf499) Asked where he is. Where the raster gives him one or two of the four alone their middle lies outside of the triangle: his place there was drawn out of it, and beside an outline, where he lies almost along the line of sight, that was the floor several pixels away: single white dots on dark trousers, at the neck, at an elbow (film n35.in125.2).
// From where he is to the middle it is as far in the old picture as in the one that is made (BY). All four his: that is the middle.
layout (location = 0) centroid in vec3 i_now;
layout (location = 1) centroid in vec3 i_then;
layout (location = 3) centroid in vec3 i_at;        // where the surface is in the picture that is made (x, y, w)
#define BY fma(fc, SIZE.zw, -fma(i_at.xy / i_at.z, vec2(0.5, -0.5), vec2(0.5)))
#else
layout (location = 0) in vec3 i_now;
layout (location = 1) in vec3 i_then;
#define BY vec2(0.0)
#endif
layout (location = 2) flat in vec3 i_how;
layout (location = 0) out vec4 o;
#define HIDES 1.012     // so much nearer: it stands in front of them
#define SAME 1.02       // so much nearer: another surface
#define BEFORE_HIM 1.2  // so much nearer: another body altogether
#ifndef RIM
#define RIM 2.0         // output pixels: so far from somebody nearer nothing of that one is in the picture
#endif
#define ALIKE 0.05      // depths of tiles so close: the same body
#ifndef TOGETHER
#define TOGETHER 1
#endif
#ifndef NEAR_HIM
#define NEAR_HIM 1
#endif
#ifndef HIS_RIM
#define HIS_RIM 1
#endif
#ifndef INSIDE
#define INSIDE FOUR_.y
#endif
#define HIS 0.97        // so near and nearer: him, not the ground behind him
// (sf506) Of the last picture so much farther in than of the newest: whoever is looked for there has somebody nearer at his side by now or had him then. In the newest half a pixel is enough: 1.25 had been set before the place was asked for where he is (sf499), and since then it made white dots itself: the hall's run 12 and 19 a picture without it, 32 and 40
// with it (dots.py, exp541); half a pixel is better than either on all recordings (reveal_gl.py, specks of a hundred: 977 1.7 1.6 2.4, 973 1.0 0.9 1.8, 964 2.9 2.7 2.6 for none, half, 1.25).
#ifndef THEN_BY
#define THEN_BY 2.5
#endif
#define TAKEN_IN 0.07   // o.z is so much less: the place has been moved into him already (people_over.glsl)
#define TOGETHER_ 1.5   // output pixels a frame
#define FOLD(x) (1.0 - abs(1.0 - abs(x)))        // a place past the edge, as the sampler mirrors it; inside the picture itself
#ifndef EASY
#define EASY 2          // (sf382) the tiles they come into are read off the finished pass (people_tiles.glsl). 0: as it was at first; 1: names the tiles itself, as until then; 3: a test: nothing asked
#endif
#if EASY < 2
layout (binding = 0, r8) writeonly uniform image2D LANDS;   // the tiles of 32 x 32 pixels they are in
#endif
// (sf386) Somebody nearer who is drawn once more stands before him at t (texels of the newest picture). What is right beside them there, in the same row: ground nearer than he is, on both sides? Then that hides him behind them, too. Else he is seen beside them himself, or what is
// behind him. (The hall of Tartarus: its walls move, and are drawn once more; they stood as a dark green rim round the head of a girl with the floor behind her. Not above and below: the floor in front of his feet is nearer than he is and hides nothing of him.)
uint beside(vec2 t, uint mine)       // 0: he is seen there himself, or what is behind him; 1: on one side, as far as is looked; 2: on both
{
    uvec2 k = uvec2(0u);        // (on both sides: a pillar beside him is nearer as well, and took a bite out of his leg, the shape of the cap before it: film zl.left)
    for (float s = 2.0; s < 41.0; s = floor(fma(s, 1.5, 1.0)))          // 2, 4, 7, 11, 17, 26, 40 (counted so, the compiler leaves it a loop)
    {
        uvec2 a = uvec2(textureLod(RAW, (t + vec2(s, 0.0)) * TEXEL.xy, 0.0).x, textureLod(RAW, (t - vec2(s, 0.0)) * TEXEL.xy, 0.0).x), n = uvec2(greaterThan(a, uvec2(mine))), them = n & a & (a >> 1);
        if (((k.x | n.x) & (k.y | n.y)) == 0u) return 0u;
        k |= n & ~them;
        if ((k.x & k.y) != 0u) return 2u;
    }
    return k.x | k.y;
}
// (sf399) But first of all: what stood there before that one came is remembered (people_plate.glsl), and says it outright. The hero before the back of a sofa, a girl who sits behind it: a piece of her stood beside his chest, for he is wider than anybody looks here (film zn.lounge). What is
// a guess, the ground round there, counts where one side alone says the same.       uv: the place, texture coordinates; t: the same in texels
bool ground_before(vec2 uv, vec2 t, uint mine)
{
    float z = textureLod(BEHIND_Z, uv, 0.0).x; uint b = packHalf2x16(vec2(max(z, 0.0), 0.0)); bool nearer = b > mine;
    if (z > 0.0 && (b & 1u) == 0u) return nearer;
    uint k = beside(t, mine);
    return k == 2u || (k == 1u && nearer);
}
#ifndef MADE
// (sf401) A camera that stands: the picture ahead of time is the newest one as it is, and so is this one where nobody goes faster than NEAR_.z output pixels a frame (0: the camera moves, everybody is drawn). Drawn anew their edge is a little softer than the upscaler's own: everybody who
// stood had a line that blinked all round.     k: texels; one of the four there goes as fast as that? (The camera stands: what does not move by itself has no motion at all. 4 and up: no history, or the plate's: 4 to the power of the same number.)
// (sf407) Or somebody is there who fades before the camera: he has the motion of what is seen through him, and in the picture he is already: he went past, and was there twice over in every real picture, half as much in every made one (film zq.still1). His marks know him (../../fade/fade_even.glsl: his depth, in
// its last eight bits how much of him is there; a wall's are under WALLS, a light's and a glass's 249 and more).
// (sf487) Of whom less than half is there the depth and the marks are those of what stands behind him; while the camera stands he is left as the picture has him (people.h), and then he is no reason to paint anything anew: beside the hero, whose marks are a texel wider than he is, the ground was painted and nobody came over it, a light line
// all round him in every real picture while somebody went by close to the camera (film n34.on.twice.2). FOUR_.z: the marks' last eight bits from which on he does not count: 125, half of him; 249: he is in the list all the same.
#define WALLS 0.00025
bool fast(vec2 k)
{
    vec2 a = 2.0 * NEAR_.z * SIZE.zw, b = exp2(fma(a, vec2(6.0), vec2(2.0))), t = k * TEXEL.xy;
    if (NEAR_.w > 0.0) { vec4 f = textureGather(FADED, k / vec2(textureSize(FADED, 0))), on_ = step(vec4(WALLS), f) * vec4(lessThan(floatBitsToUint(f) & 255u, uvec4(uint(FOUR_.z)))); if (on_.x + on_.y + on_.z + on_.w > 0.0) return true; }
    vec4 m = abs(textureGather(MOTION, t, 0)); m = step(mix(vec4(a.x), vec4(b.x), greaterThanEqual(m, vec4(4.0))), m); float n = m.x + m.y + m.z + m.w;
    m = abs(textureGather(MOTION, t, 1)); m = step(mix(vec4(a.y), vec4(b.y), greaterThanEqual(m, vec4(4.0))), m);
    return n + m.x + m.y + m.z + m.w > 0.0;
}
#endif
#ifdef MADE
// (sf386) The world lies before him there. Nothing has landed in these cells of the made picture: has it opened, or is it a crack (a picture that grows while the camera goes ahead has lines of them, one cell wide, and the walls of the hall showed through its stairs as
// dark dashes), or ground that comes out beside something nearer? The world's picture has filled it already, from beside or with what is remembered: is that nearer than he is, it hides him; unless marks are on one side of the hole only: then it is that side drawn out
// over the place where he comes out himself (he leaves no marks).
float unlog(float x) { return sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0); }
uint mark(vec2 p) { return min(min(p.x, p.y), min(VIEW_.x - p.x, VIEW_.y - p.y)) > 0.0 ? textureLod(MID, p * TEXEL.xy, 0.0).x >> 18 : 0u; }
uint sides(uint k, vec2 at, vec2 d)
{
    if ((k & 0xFFFFu) == 0u) k |= mark(at - d);
    if (k < 0x10000u) k |= mark(at + d) << 16;
    return k;
}
// The depth of the world the made picture shows at cell `at`; 0: nobody knows.
uint shown(vec2 at)
{
    vec2 w = textureLod(CELLS, at * TEXEL.xy, 0.0).xy, h = vec2(-0.5, 0.5);
    if (abs(w.x) >= 4.0) return packHalf2x16(vec2(max(textureLod(BEHIND_Z, fma(vec2(unlog(w.x), w.y), h, at * VIEW_.zw), 0.0).x, 0.0), 0.0));
    return abs(w.y) >= 4.0 ? 0u : textureLod(RAW, fma(fma(w, h, at * VIEW_.zw), VIEW_.xy, TEXEL.zw) * TEXEL.xy, 0.0).x;
}
// The marks nearest to it on both sides, along the rows, the columns and the diagonals, where they are closest to each other: the farther of the two; 0: none.
uint sided(vec2 at)
{
    uvec4 k = uvec4(0u);                // the first mark on either side, sixteen bits each
    for (float s = 1.0; s < 28.0; s = floor(fma(s, 1.5, 0.5)))          // 1, 2, 3, 5, 8, 12, 18, 27
    {
        k = uvec4(sides(k.x, at, vec2(s, 0.0)), sides(k.y, at, vec2(0.0, s)), sides(k.z, at, vec2(s)), sides(k.w, at, vec2(s, -s)));
        uvec4 both = min(k & 0xFFFFu, k >> 16); uint most_ = max(max(both.x, both.y), max(both.z, both.w));
        if (most_ != 0u) return most_;
    }
    return 0u;
}
bool shut(vec2 at, uint mine)
{
    uint w = shown(at);
    if (w != 0u && w <= mine) return false;
    uint k = sided(at);
    return w != 0u ? k != 0u : k > mine;
}
#endif
// (sf484) The way into him from what is farther than he is; texture coordinates, 0: there is none, or as much of it on either side. (sf489) By the sixteen texels round his place in a picture: pass 1's depth is the nearest round every texel, he is a texel wider in it than in the picture, and of four texels at his outline none was the ground's.
// His outline in that picture is soft, half his colour and half the ground's. People_over.glsl takes the colour farther in where his outline is in the picture that is made; but where somebody else has come to stand beside him since, there is no outline any more, and the old one was seen as a row of white dots between the two (the hero past
// whoever stands in the hall of Tartarus, films zR.beside1, n32.h.all1).
float grounds(vec4 q, float m) { return dot(1.0 - step(vec4(m * HIS), q), vec4(1.0)); }
void main()
{
#ifdef FOUR
    vec2 fc = gl_FragCoord.xy * 2.0;       // (sf417) the middle of four pixels of the output: which of them are his the raster says
#else
    vec2 fc = gl_FragCoord.xy;
#endif
    float rx = 1.0 / i_now.z; vec2 u = fma(i_now.xy * rx, vec2(0.5, -0.5), vec2(0.5) + BY);
#ifndef MADE
    if (NEAR_.z > 0.0)      // (what is left of the picture here shows him already; half of his last way lies between the two places)
    {
        vec2 go = abs(fma(-fc, SIZE.zw, u)) * SIZE.xy * 2.0;
        // (sf403) He is there, and hides whoever stands behind him: left out altogether, the one behind him was drawn on his chest (film zo.still1).
        if (max(go.x, go.y) < NEAR_.z && !fast(fma(fc * SIZE.zw, VIEW_.xy, TEXEL.zw))) { o = vec4(0.0, 0.0, 0.0, CALM); return; }
    }
#endif
#ifndef MADE
    // (7.32) What the pictures show where he is is not he: the smoke of a blast lies over him, a flash, a ring. Taken half way with him, pieces of it went along, torn into rows, and where neither picture had him they were as pink as his hands (film all.blast1, 15742 to 15756). There he is left as the picture has him.
    if (texelFetch(BLAST, ivec2(0), 0).x > 0.0) { o = vec4(0.0, 0.0, 0.0, CALM); return; }
#endif
#if EASY < 3
    // Something of the world in front of them? All four round here nearer than they are, and nobody who is drawn once more. (Half floats that are not negative grow as their bits do: whole numbers all the way.)
    uint mine = packHalf2x16(vec2(gl_FragCoord.z * HIDES, 0.0));
#ifdef MADE
    // (sf510) What every fragment asks, asked at once: a read that waits for another one is what this pass spends its time on.
    vec4 dn = textureGather(DEPTH, fma(FOLD(u), VIEW_.xy, TEXEL.zw) * TEXEL.xy);
    uvec4 e = textureGather(MID, here(fc) * SIZE.zw * VIEW_.xy * TEXEL.xy) >> 18;
#else
    uvec4 e = textureGather(RAW, fma(fc * SIZE.zw, VIEW_.xy, TEXEL.zw) * TEXEL.xy);
#if HIS_RIM
    // (sf483) The camera stands, and right here stands something much nearer in the picture, somebody who does not move or a pillar: this is that one's rim, half his colour and half of what is behind. It stays as the picture has it. Drawn over with whoever walks past behind him it was hard in every real picture and smooth in every made one:
    // brown steps along the hero's hair, thirty times a second (film n32.pe.now.3). (Not beside one who fades: he has the motion of what is seen through him.)
    if (NEAR_.z > 0.0)
    {
        vec4 n_ = vec4(greaterThan(e, uvec4(packHalf2x16(vec2(gl_FragCoord.z * BEFORE_HIM, 0.0)))));
        if (n_.x + n_.y + n_.z + n_.w > 0.0)
        {
            vec2 a_ = 2.0 * NEAR_.z * SIZE.zw, t_ = fma(fc * SIZE.zw, VIEW_.xy, TEXEL.zw);
            n_ *= step(abs(textureGather(MOTION, t_ * TEXEL.xy, 0)), vec4(a_.x)); n_ *= step(abs(textureGather(MOTION, t_ * TEXEL.xy, 1)), vec4(a_.y));
            if (NEAR_.w > 0.0) { vec4 f_ = textureGather(FADED, t_ / vec2(textureSize(FADED, 0))); n_ *= 1.0 - step(vec4(WALLS), f_) * vec4(lessThan(floatBitsToUint(f_) & 255u, uvec4(uint(FOUR_.z)))); }
            if (n_.x + n_.y + n_.z + n_.w > 0.0) { o = vec4(0.0, 0.0, 0.0, CALM); return; }
        }
    }
#endif
    vec4 dn = textureGather(DEPTH, fma(FOLD(u), VIEW_.xy, TEXEL.zw) * TEXEL.xy);
    if ((e.x & 3u) == 3u) e.x = 0u;
    if ((e.y & 3u) == 3u) e.y = 0u;
    if ((e.z & 3u) == 3u) e.z = 0u;
    if ((e.w & 3u) == 3u) e.w = 0u;
#endif
    if (min(min(e.x, e.y), min(e.z, e.w)) > mine) discard;
    uvec4 e_ = uvec4(greaterThan(e, uvec4(mine))) | uvec4(equal(e, uvec4(0u))); bool open_ = (e_.x & e_.y & e_.z & e_.w) != 0u;      // nothing that is farther than he is: all of it nearer, or nobody knows
#endif
#if EASY < 2
    // The tiles they come into. Those they are in pass 1 has named, and some way round; what goes farther goes in over a tile's edge: the two pixels along it are enough.
    ivec2 c = ivec2(fc), g = (c + 2) & 31;
    if (min(g.x, g.y) < 4) imageStore(LANDS, c >> 5, vec4(1.0));
#endif
#if EASY < 3
    float ry = 1.0 / i_then.z; vec2 v = fma(fma(i_then.xy, vec2(ry), -i_now.xy * rx), vec2(0.5, -0.5), u); float mine_ = NEAR_.x * rx;
    bool past = NEAR_.y > 0.5 && max(abs(v.x - 0.5), abs(v.y - 0.5)) < 0.5, in_ = max(abs(u.x - 0.5), abs(u.y - 0.5)) < 0.5;       // the last picture has his place; the newest one has it
#ifdef MADE
    // (7.32) Beyond the newest picture's side no picture has him, and the next frame has what he is made of (people_next.glsl, on when PULL5_.w says so): his place is all it asks for. Until then it was given the colour of the rest of him round there, and she who came in from the side had pieces of the wall for a blouse (film sk1.5.3).
    if (!in_ && PULL5_.w > 0.5) { o = vec4(u * (1.0 / 1.5) + (0.25 / 1.5), 0.25, i_how.x); return; }
#endif
    // (sf398) Past the picture's edge the pictures are read mirrored: is that a piece of himself, well and good. Of one whose cap alone looked in from below the rest of the head was the floor and somebody's shoes, upside down (film zn.left): then the colour of what is seen of him round there.
    float lo = least(dn), hi = max(max(dn.x, dn.y), max(dn.z, dn.w));
    bool now = in_ && lo <= mine_ * SAME, other = !now && (lo > mine_ * BEFORE_HIM || (!in_ && hi < mine_ * (1.0 / BEFORE_HIM)));      // (hidden by a part of himself: that is drawn over it here, too, or its colour is as good as any)
#ifdef MADE
    bool them = drawn(dn) != 0u;
#endif
    // One of whom less than half is there leaves the depth to who is behind him (../../fade/fade_even.glsl). Is that somebody who is drawn once more, then the picture has him there too, and he has gone on: his cap stood there twice.
    if (i_how.x < 0.5 && now)
    {
        // (Where nothing but the world is behind him pass 1 writes no depth, only whose the place is.)
        uvec2 b = uvec2(packHalf2x16(dn.xy), packHalf2x16(dn.zw)); b &= b >> 1; vec4 real = step(vec4(1e-6), dn);
        if (dot(vec4(b.x & 1u, (b.x >> 16) & 1u, b.y & 1u, (b.y >> 16) & 1u), real) > 0.5) discard;
    }
    // What a texture leaves out of them shows what is behind: the newest picture has a depth there that is not theirs.
    // (Not of one who is less than half there: the depth is not his anywhere then, and all of his hair went. A hole shows the ground, and that is taken off again.)
    if (i_how.y > 0.5 && i_how.x >= 0.5 && now && hi < mine_ * 0.97) discard;
    // (sf393) Right beside somebody else, much nearer, there is something of that one's colour in the picture (bleed.py: 1.2 pixels, more where he has only just come out). When the other had gone on it stayed on him, as a line of one pixel all along where that one's outline had been (film zl.man:
    // the cap and the face of one, on the jacket and the legs of the next). So his colour is taken a little farther from that one, if he is there alone.
    // (Not of two who stand still, or go together: that rim stays behind the other's own outline, and with the jitter such a pixel would be asked in one frame and not in the next. A texel and a half towards that one, and as far from him: the last picture had the same there?)
    float of = now ? 1.0 : 0.25;
    if (now && hi >= mine_ * BEFORE_HIM)
    {
        vec4 by = step(vec4(mine_ * BEFORE_HIM), dn); vec2 away = vec2(by.x + by.w - by.y - by.z, by.z + by.w - by.x - by.y); float l = max(abs(away.x), abs(away.y));
        if (l > 0.0)
        {
            away *= 1.0 / l; vec2 was = fma(v, LAST_.xy, LAST_.zw); float then_z = NEAR_.x * ry * BEFORE_HIM;
            vec4 to_ = textureGather(BEFORE, fma(away, vec2(-1.5), was) * TEXEL.xy), off = textureGather(BEFORE, fma(away, vec2(1.5), was) * TEXEL.xy);
            bool still = past && max(max(to_.x, to_.y), max(to_.z, to_.w)) >= then_z && max(max(off.x, off.y), max(off.z, off.w)) < then_z;
            away = fma(away * RIM, SIZE.zw, u); off = textureGather(DEPTH, fma(away, VIEW_.xy, TEXEL.zw) * TEXEL.xy);
            if (!still && max(max(off.x, off.y), max(off.z, off.w)) < mine_ * BEFORE_HIM && least(off) > mine_ * HIS) { u = away; of = 0.99; }      // (sf484: HIS; the floor behind his shins is hardly farther than they are, and was taken for him)
        }
    }
    if (other && open_ && in_)
    {
#ifdef MADE
        vec2 t_ = fma(u, VIEW_.xy, TEXEL.zw);
        if (them ? ground_before(u, t_, mine) : shut(here(fc) * SIZE.zw * VIEW_.xy, mine)) discard;
#else
        if (ground_before(fc * SIZE.zw, fma(fc * SIZE.zw, VIEW_.xy, TEXEL.zw), mine)) discard;
#endif
    }
    bool then_ = !now && past && i_how.z < 0.5;
    const ivec2 K_[4] = ivec2[4](ivec2(-1, -1), ivec2(2, -1), ivec2(-1, 2), ivec2(2, 2));
    // (sf507) By the corners of the sixteen: a straight edge that takes any of them takes a corner. As good as all of them (reveal_gl.py, wrong places of 977 979 964: +0.1, 0.0, 0.0 %).
    if (then_)
    {
        // (sf510) All that is asked of the last picture at once.
        vec2 t_ = fma(v, LAST_.xy, LAST_.zw) * TEXEL.xy; float m_ = NEAR_.x * ry; vec4 g_ = textureGather(BEFORE, t_), c_ = textureGatherOffsets(BEFORE, t_, K_); vec2 go_ = textureLod(MOTION, fma(u, VIEW_.xy, TEXEL.zw) * TEXEL.xy, 0.0).xy, d_ = abs(fma(go_, vec2(-0.5, 0.5), u - v)) * SIZE.xy;
        // (sf481) Hidden by a part of himself that goes the way he goes: then the last picture hid the same of him, and what the two say of his rim beside that part is a matter of the jitter: one pixel took its colour from the one, its neighbour from the other (specks along the strap of a bag, film cu.now.2). So the newest one has it for all of them.
        if (!(!other && in_ && max(abs(go_.x), abs(go_.y)) < 4.0 && max(d_.x, d_.y) < TOGETHER_))
        {
            // (sf505) Of the last picture it is asked as well whether he is seen there himself. That nothing nearer hid him was enough until then, and where he had not been yet the floor or the wall behind him was painted on him (reveal_gl.py: 30 to 40 of a hundred such pixels were specks; 7 to 13 now, and those that go elsewhere for their colour are no worse than the others there).
            float f_ = least(g_);
            if (f_ <= m_ * SAME && f_ >= m_ * HIS)
            {
                c_ = 1.0 - step(vec4(m_ * HIS), c_); d_ = vec2(c_.x + c_.z - c_.y - c_.w, c_.x + c_.y - c_.z - c_.w); d_ *= INSIDE * THEN_BY / max(max(abs(d_.x), abs(d_.y)), 1.0);
                of = 0.5 - (abs(d_.x) + abs(d_.y) > 0.0 ? TAKEN_IN : 0.0); u = d_ * SIZE.zw + v;
            }
        }
    }
    else if (of > 0.995)
    {
        vec4 c_ = 1.0 - step(vec4(mine_ * HIS), textureGatherOffsets(DEPTH, fma(u, VIEW_.xy, TEXEL.zw) * TEXEL.xy, K_)); vec2 d_ = vec2(c_.x + c_.z - c_.y - c_.w, c_.x + c_.y - c_.z - c_.w); d_ *= INSIDE / max(max(abs(d_.x), abs(d_.y)), 1.0);
        of = 1.0 - (abs(d_.x) + abs(d_.y) > 0.0 ? TAKEN_IN : 0.0); u += d_ * SIZE.zw;
    }
#if NEAR_HIM
    // (sf488) First the nearest place that shows himself: the calf that comes out from behind the other leg is as dark as that one, and the mean of the tiles round there, jacket, hands and bag, stood on it as a pale square (film n34.in100.1).
    // (sf504) Along his own row, to the left and to the right by turns, up to thirteen texels; then above and below: a skirt, a belt, a pair of legs go on sideways as they are. It was looked for in eight directions, and neighbours took different ones. And his depth at the place and all round it: with one place more in the same direction the rim of a leg
    // passed, a texel wider than the leg and as white as the floor: white and yellow dots on the dark skirt of a girl who came out from behind somebody's head, in every made picture of a turn (film n39.sign; reveal_gl.py: five recordings, 27.8 to 25.5 steps off the true frame, specks 16.5 to 13.7 %).
    // (sf507) Both sides in one step, and the way out grows by a product: the same places for a third of the arithmetic (0.5 ms of a frame in the school's corridor).
    // (sf510) Four places to the left and four to the right are asked at once, not one behind the other; then the nearest of them that is his, whether he is there all round.
    if (of < 0.28 && other)
    {
        const vec4 S_ = vec4(2.0, 3.6, 6.48, 11.664);
        vec2 b_ = fma(FOLD(u), VIEW_.xy, TEXEL.zw) * TEXEL.xy;
        for (int a_ = 0; a_ < 2 && of < 0.28; a_++)
        {
            vec2 e_ = a_ == 0 ? vec2(TEXEL.x, 0.0) : vec2(0.0, TEXEL.y);
            vec4 l_ = vec4(textureLod(DEPTH, fma(e_, vec2(-S_.x), b_), 0.0).x, textureLod(DEPTH, fma(e_, vec2(-S_.y), b_), 0.0).x, textureLod(DEPTH, fma(e_, vec2(-S_.z), b_), 0.0).x, textureLod(DEPTH, fma(e_, vec2(-S_.w), b_), 0.0).x);
            vec4 n_ = vec4(textureLod(DEPTH, fma(e_, vec2(S_.x), b_), 0.0).x, textureLod(DEPTH, fma(e_, vec2(S_.y), b_), 0.0).x, textureLod(DEPTH, fma(e_, vec2(S_.z), b_), 0.0).x, textureLod(DEPTH, fma(e_, vec2(S_.w), b_), 0.0).x);
            l_ = mix(S_ * step(abs(n_ - mine_), vec4(mine_ * 0.02)), -S_, step(abs(l_ - mine_), vec4(mine_ * 0.02)));      // the way there; 0: he is on neither side
            for (int i_ = 0; i_ < 4 && of < 0.28; i_++)
            {
                float s_ = i_ == 0 ? l_.x : i_ == 1 ? l_.y : i_ == 2 ? l_.z : l_.w;
                if (s_ != 0.0)
                {
                    vec2 k_ = fma(e_, vec2(s_), b_);
                    vec4 q_ = abs(vec4(textureLod(DEPTH, fma(TEXEL.xy, vec2(1.5, 0.0), k_), 0.0).x, textureLod(DEPTH, fma(TEXEL.xy, vec2(-1.5, 0.0), k_), 0.0).x, textureLod(DEPTH, fma(TEXEL.xy, vec2(0.0, 1.5), k_), 0.0).x, textureLod(DEPTH, fma(TEXEL.xy, vec2(0.0, -1.5), k_), 0.0).x) - mine_);
                    if (max(max(q_.x, q_.y), max(q_.z, q_.w)) < mine_ * 0.02) { u = (k_ / TEXEL.xy - TEXEL.zw) * VIEW_.zw; of = 0.3; }
                }
            }
        }
    }
#endif
    vec4 r_ = vec4(u * (1.0 / 1.5) + (0.25 / 1.5), of, i_how.x);
#ifndef THROUGH_HIM
#define THROUGH_HIM 1
#endif
#if THROUGH_HIM
    // (sf516) Not the ground, somebody else is seen through him there (people_plate.glsl): then he goes on with what shows through him, as if he were all there. Below SOLID (people_over.glsl): he stays one of the second layer.
    if (i_how.x < 0.99 && (of > 0.6 || of < 0.4) && (packHalf2x16(vec2(max(textureLod(BEHIND_Z, u, 0.0).x, 0.0), 0.0)) & 2u) != 0u) r_.w = 0.992;
#endif
    if (of < 0.28 && other)
    {
        // (sf378) What lies there is somebody else, or a pillar: a student's legs that come out from behind an other's arm when the camera turns fast had his sleeve on (film zd.man2); the legs of a student behind the cap of one who has just gone by. The colours of whoever is as far away as he is round there, the nearer the more (a body stands: farther up and down than to the sides).
        vec4 s = vec4(0.0);
        // (sf394) Up to four and a half tiles above and below: two were not enough for the shin of somebody whose knees alone could be seen, and it was gone for a picture (film zl.left).
        // (sf508) The near ones first, and no farther than there is enough of him: as a list of twenty-one it was a third of the whole shader.
        for (float n_ = 0.0; n_ < 7.0 && !(s.a > 0.1 && fract(n_ * 0.5) > 0.25); n_ = floor(fma(n_, 1.0, 1.5)))
        {
            float y_ = floor(fma(n_, 0.5, 0.5)); y_ = fract(n_ * 0.5) > 0.25 ? -0.5 * y_ * y_ : 0.5 * y_ * y_;
            // (sf510) three at once
            vec2 q0_ = fma(FOLD(u), SIZE.xy, vec2(-1.0, y_) * 32.0) * MAP_.xy, q1_ = fma(FOLD(u), SIZE.xy, vec2(0.0, y_) * 32.0) * MAP_.xy, q2_ = fma(FOLD(u), SIZE.xy, vec2(1.0, y_) * 32.0) * MAP_.xy;
            vec4 c0_ = textureLod(CROWD, q0_, 0.0), c1_ = textureLod(CROWD, q1_, 0.0), c2_ = textureLod(CROWD, q2_, 0.0); vec3 z_ = vec3(textureLod(CROWD_Z, q0_, 0.0).x, textureLod(CROWD_Z, q1_, 0.0).x, textureLod(CROWD_Z, q2_, 0.0).x);
            z_ = (z_ / max(vec3(c0_.a, c1_.a, c2_.a), vec3(1e-4)) - mine_) / (mine_ * ALIKE); y_ = fma(y_, y_, 1.0); z_ = exp2(-z_ * z_) / vec3(1.0 + y_, y_, 1.0 + y_);
            s = fma(c0_, vec4(z_.x), s); s = fma(c1_, vec4(z_.y), s); s = fma(c2_, vec4(z_.z), s);
        }
        if (s.a < 0.004) discard;       // nobody that far away anywhere near: the ground
        vec3 c = clamp(s.rgb / s.a, 0.0, 1.0); uvec2 q = uvec2(fma(c.rg, vec2(255.0), vec2(0.5)));
        r_ = vec4(float(q.x * 256u + q.y) * (1.0 / 65535.0), c.b, 0.0, i_how.x);
    }
#ifdef MADE
    // (7.32) The camera stands (NEAR_.z, output pixels): whether he has gone anywhere at all is said in the amount of him, for people_calm.glsl: a little less than all: no; a little less still: he has; all: by most of a tile. (Above SOLID all three: to every other pass he is there.)
    if (NEAR_.z > 0.0 && r_.w > 0.9942)
    {
        vec2 go_ = abs(fma(-fc, SIZE.zw, fma(i_now.xy * rx, vec2(0.5, -0.5), vec2(0.5) + BY))) * SIZE.xy; float g_ = max(go_.x, go_.y);
        r_.w = g_ < NEAR_.z ? 0.997 : g_ > 28.0 ? 1.0 : 0.9985;
    }
#endif
    o = r_;
#else
    o = vec4(u * (1.0 / 1.5) + (0.25 / 1.5), 1.0, i_how.x);
#endif
}
