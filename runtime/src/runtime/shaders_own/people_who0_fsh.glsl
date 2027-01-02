#version 450 core
// People drawn once more, pass "who": which place of which picture each pixel of them shows. Their colours are the upscaler's own, of the newest picture; what that one hides (a leg behind the other) the last one still showed.
//   o.xy   the place, texture coordinates, (x + 0.25) / 1.5
//   o.z    1: the newest picture's; 0.5: the last one's; 0.25: neither shows it
//   o.w    how much of them there is; 0: nobody
// (Whoever comes out of the fade before the camera or goes into it was paler in the last picture, or darker: light dots along a jacket's edge. For them it is not asked.)
layout (early_fragment_tests) in;
layout (binding = 0) uniform sampler2D DEPTH;    // pass 1's, of the newest picture; point
layout (binding = 1) uniform sampler2D BEFORE;   // ... of the last one
#ifndef MADE
layout (binding = 3) uniform usampler2D RAW;     // DEPTH once more, as whole numbers (R16_Uint)
#endif
#ifdef MADE
layout (binding = 2) uniform usampler2D MID;     // the marks of the world in the made picture (fga_mark.glsl); point
#endif
layout (binding = 0, r8) writeonly uniform image2D LANDS;   // the tiles of 32 x 32 pixels they are in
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


layout (location = 0) in vec3 i_now;
layout (location = 1) in vec3 i_then;
layout (location = 2) flat in vec3 i_how;
layout (location = 0) out vec4 o;
#define HIDES 1.012     // so much nearer: it stands in front of them
#define SAME 1.02       // so much nearer: another surface
void main()
{
    vec2 fc = gl_FragCoord.xy, at = fma(fc * SIZE.zw, VIEW_.xy, TEXEL.zw) * TEXEL.xy;
    // Something of the world in front of them?
#ifdef MADE
    uvec4 e = textureGather(MID, fc * SIZE.zw * VIEW_.xy * TEXEL.xy); uvec2 h = uvec2((e.x >> 18) | ((e.y >> 18) << 16), (e.z >> 18) | ((e.w >> 18) << 16));
    vec4 front = vec4(unpackHalf2x16(h.x), unpackHalf2x16(h.y));
#else
    vec4 z = textureGather(DEPTH, at); uvec2 k = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); k &= k >> 1;
    vec4 front = vec4((k.x & 1u) != 0u ? 0.0 : z.x, (k.x & 0x10000u) != 0u ? 0.0 : z.y, (k.y & 1u) != 0u ? 0.0 : z.z, (k.y & 0x10000u) != 0u ? 0.0 : z.w);
#endif
    if (least(front) > gl_FragCoord.z * HIDES) discard;
    ivec2 c = ivec2(fc);
    if ((((c.x >> 1) + (c.y >> 1)) & 1) == 0) imageStore(LANDS, ivec2((fc + vec2((c & 1) * 4 - 2)) * (1.0 / 32.0)), vec4(1.0));      // every other 2 x 2, two pixels to a side: a tile that they only just reach is named as well
    vec2 r = 1.0 / vec2(i_now.z, i_then.z), u = fma(i_now.xy * r.x, vec2(0.5, -0.5), vec2(0.5)), v = fma(i_then.xy * r.y, vec2(0.5, -0.5), vec2(0.5)), zz = NEAR_.x * r * SAME;
    vec4 dn = textureGather(DEPTH, fma(u, VIEW_.xy, TEXEL.zw) * TEXEL.xy), dt = textureGather(BEFORE, fma(v, LAST_.xy, LAST_.zw) * TEXEL.xy);
    vec2 iu = abs(u - 0.5), iv = abs(v - 0.5);
    bool now = max(iu.x, iu.y) < 0.5 && least(dn) <= zz.x, then_ = NEAR_.y > 0.5 && i_how.z < 0.5 && max(iv.x, iv.y) < 0.5 && least(dt) <= zz.y;
    // What a texture leaves out of them shows what is behind: the newest picture has a depth there that is not theirs.
    if (i_how.y > 0.5 && now && max(max(dn.x, dn.y), max(dn.z, dn.w)) < zz.x * (0.97 / SAME)) discard;
    o = vec4((!now && then_ ? v : u) * (1.0 / 1.5) + (0.25 / 1.5), now ? 1.0 : then_ ? 0.5 : 0.25, i_how.x);
}
