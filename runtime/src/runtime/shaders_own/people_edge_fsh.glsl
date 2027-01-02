#version 450 core
// People drawn once more, the made picture's side (sf377; what is there times 1 - o.a, and o.rgb). A camera that turns brings in ground that nobody has seen. It stood there mirrored in the picture's edge, a door frame as a fir tree in every second picture: against the next
// real frame 36 % of it was far off (strip_truth.py), the last column drawn out 25 %, the ground there in small, smooth, 21 to 22 %. Drawn into the strip that the runtime works out: a camera that goes round somebody brings the far wall in on one side and what is near on the other (sf409).
layout (binding = 0) uniform sampler2D CELLS;    // the made picture's cells (../ahead/fga_cells.glsl): their ways; bilinear
layout (binding = 1) uniform sampler2D UI;       // what the interface adds; point
layout (binding = 2) uniform sampler2D THROUGH;  // ... and lets through
layout (binding = 3) uniform sampler2D CLEAN;    // the newest picture without the interface; point
layout (binding = 4) uniform sampler2D KNOWN;    // (7.32) the tiles in which UI began as CLEAN, not black: 40 x 30 of the picture; point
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


// The picture's ground in small, without anybody (people_fog.glsl, people_fog2.glsl), at the place p (output pixels): colour and how much there was to go by; z: its depth.
layout (binding = 8) uniform sampler2D FOG;      // a pixel a tile of 32 x 32: its colour times how much of the tile is ground, and that; bilinear
layout (binding = 9) uniform sampler2D FOG_Z;    // its depth, times the same
layout (binding = 10) uniform sampler2D FOG2;    // four and sixteen times smaller still, 16 x 16 (a picture of six rows has no right half: deko3d and the card do not agree how high its blocks are, sf411)
layout (binding = 11) uniform sampler2D FOG2_Z;
#ifndef FOG_1
#define FOG_1 0.05       // the coarser ground counts where the finer has next to nothing, and the coarsest where that one has not
#define FOG_2 0.002
#endif
vec4 ground(vec2 p, vec2 tiles, out float z)     // tiles: 1 / the size of FOG in output pixels
{
    vec2 a = clamp(p * (1.0 / 128.0), vec2(0.5), vec2(9.5, 5.5)) * vec2(1.0 / 16.0), b = fma(clamp(p * (1.0 / 512.0), vec2(0.5), vec2(2.5, 1.5)), vec2(1.0 / 16.0), vec2(12.0 / 16.0, 0.0)), u = p * tiles;
    vec4 c = fma(textureLod(FOG2, b, 0.0), vec4(FOG_2), fma(textureLod(FOG2, a, 0.0), vec4(FOG_1), textureLod(FOG, u, 0.0)));
    float w = 1.0 / max(c.a, 1e-7);
    z = fma(textureLod(FOG2_Z, b, 0.0).x, FOG_2, fma(textureLod(FOG2_Z, a, 0.0).x, FOG_1, textureLod(FOG_Z, u, 0.0).x)) * w;
    return vec4(c.rgb * w, c.a);
}

layout (location = 0) out vec4 o;
#ifndef SEAM
#define SEAM 3.0        // output pixels: so softly one goes over into the other. (It was 10: a pillar's edge that comes in stood in them as a fir tree, there and back; and even in the first six pixels the smooth ground is nearer to the next real frame, 34 steps off to 42: strip_truth2.py)
#endif
float unlog(float x) { return abs(x) >= 4.0 ? sign(x) * fma(log2(abs(x)), 1.0 / 6.0, -1.0 / 3.0) : x; }
void main()
{
    vec2 fc = here(gl_FragCoord.xy), u = fc * SIZE.zw, at = min(u * VIEW_.xy, VIEW_.xy - 0.5) * TEXEL.xy, w = textureLod(CELLS, at, 0.0).xy;
    // What the plate has, or a guess of its own, has its way written another way: halfway between such a one and a plain one lies some place far away (thin pale lines, film zf.sign). Then the nearest of the four counts alone. (Left out, such places showed the picture mirrored in its edge:
    // somebody's elbow from the side as a loop, film zj.man.)
    bool side = false, hole = false; vec4 x = textureGather(CELLS, at, 0), y = textureGather(CELLS, at, 1), m_ = max(abs(x), abs(y));
    if (!(max(max(m_.x, m_.y), max(m_.z, m_.w)) < 4.0))
    {
        vec2 f = fract(at / TEXEL.xy - 0.5);
        w = f.x > 0.5 ? (f.y > 0.5 ? vec2(x.y, y.y) : vec2(x.z, y.z)) : (f.y > 0.5 ? vec2(x.x, y.x) : vec2(x.w, y.w)); side = max(abs(w.x), abs(w.y)) >= 4.0; hole = abs(w.x) < 4.0; w = vec2(unlog(w.x), unlog(w.y));
    }
    vec2 p = fma(w, SIZE.xy * vec2(-0.5, 0.5), fc), d = abs(p - SIZE.xy * 0.5) - SIZE.xy * 0.5;      // the place in the newest picture; how far outside of it
    // (sf400) A cell that nothing has landed in was filled from beside, as a mirror does it: its way leads into the newest picture though nobody has seen this place (film zn.lounge: a curtain's edge as two fir trees). There the camera alone says how far in that reaches,
    // of what is far away where the plate has something, else of what is near, too.
    if (side) { vec4 s = hole ? NIGH_ : SIDE_; d = max(s.xy - fc, fc - SIZE.xy + s.zw); }
    float a = clamp(max(d.x, d.y) * (1.0 / SEAM), 0.0, 1.0), z;
    if (a <= 0.0) discard;
    vec4 c = ground(clamp(p, vec2(0.0), SIZE.xy), MAP_.xy, z);
    if (c.a <= 1e-6) discard;
    c.rgb = rim(c.rgb, clamp(p, vec2(0.0), SIZE.xy), gl_FragCoord.xy);      // (7.32)
    // (7.32) What the interface adds is UI less what was let through of the picture that UI began as (people_out.glsl, adds()).
    vec2 s_ = gl_FragCoord.xy * SIZE.zw; vec3 was = textureLod(CLEAN, s_, 0.0).rgb * (textureLod(KNOWN, s_, 0.0).x * FOUR_.w);
    o = vec4(fma(c.rgb - was, textureLod(THROUGH, s_, 0.0).rgb, textureLod(UI, s_, 0.0).rgb) * a, a);
}
