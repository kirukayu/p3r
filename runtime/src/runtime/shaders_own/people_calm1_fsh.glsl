#version 450 core
#define STEP_ 1
// People drawn once more while the camera stands (7.32): the tiles of 32 x 32 pixels in which nobody goes anywhere. There the made picture is the newest one to the bit (people_still.glsl), and neither the world nor anybody is drawn anew.
// Drawn anew, whoever stands loses what is thinner than the raster sees, and crumbs stand along his outline, in every second picture: the ring of a cable in the first hall of Tartarus, white dots at the elbows of those who wait there (film hall7). Until 7.31 the whole of such a picture was the newest one.
// Step 1, behind pass "who" and instead of people_tiles.glsl: who is in a tile, and whether he goes. people_fsh.glsl says so in the amount of him: 0.997: not by NEAR_.z pixels; 0.9985: he does; 1: by more than 28. Whoever fades always counts as one who goes, for he is drawn over what the picture has of him.
// Step 2: a tile is calm where nobody goes in it or next door (what he leaves behind may lie there, and his outline is softer than the raster), or two doors away by more than 28 pixels.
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


#if STEP_ == 1
layout (binding = 0) uniform sampler2D TILES;    // pass 1's map: somebody is in it in the newest picture, or five texels beside; point
layout (binding = 1) uniform sampler2D WHO;      // people_fsh.glsl's, through a sampler that takes the largest of the four around a place
layout (binding = 2) uniform sampler2D FADED;    // the marks of who fades, where NEAR_.w is not 0; point
layout (location = 0) out float o_some;
layout (location = 1) out float o_goes;          // 0: nobody; 0.5: somebody; 1: by more than 28 pixels
#define WALLS 0.00025
#define HIM(k) textureLod(WHO, vec2(c.x + SIZE.z * k, c.y), 0.0).w
void main()
{
    vec2 at = floor(gl_FragCoord.xy) * 32.0; float most = 0.0, fades = 0.0;
    if (textureLod(TILES, gl_FragCoord.xy * MAP_.xy * 32.0, 0.0).x > 0.5)
    {
        // Eight places at once, and the next eight: what this pass waits for is one read behind the other, not their number.
        for (float y = at.y + 1.0; y < at.y + 32.0; y += 2.0)
            for (float x = at.x + 1.0; x < at.x + 32.0; x += 16.0)
            {
                vec2 c = vec2(x, y) * SIZE.zw;
                most = max(most, max(max(max(HIM(0.0), HIM(2.0)), max(HIM(4.0), HIM(6.0))), max(max(HIM(8.0), HIM(10.0)), max(HIM(12.0), HIM(14.0)))));
            }
        if (NEAR_.w > 0.0)
        {
            vec2 r = VIEW_.xy * SIZE.zw, a = at * r, b = a + r * 32.0, k = 1.0 / vec2(textureSize(FADED, 0));
            for (float y = a.y; y < b.y; y += 2.0)
                for (float x = a.x; x < b.x; x += 4.0)
                {
                    vec4 f = textureGather(FADED, (vec2(x, y) + 1.0) * k), g = textureGather(FADED, (vec2(x, y) + vec2(3.0, 1.0)) * k);
                    f = max(step(vec4(WALLS), f) * vec4(lessThan(floatBitsToUint(f) & 255u, uvec4(249u))), step(vec4(WALLS), g) * vec4(lessThan(floatBitsToUint(g) & 255u, uvec4(249u))));
                    fades = max(fades, max(max(f.x, f.y), max(f.z, f.w)));
                }
        }
        o_some = 1.0;
    }
    else
    {
        // Whoever reaches into a tile goes in over its edge (people_tiles.glsl), and has gone somewhere.
        for (float k = 1.0; k < 32.0; k += 4.0)
        {
            vec4 e = vec4(at + k, at + 31.0) * SIZE.zwzw, b = vec4(at + 1.0, at + k + 2.0) * SIZE.zwzw;
            most = max(most, max(max(textureLod(WHO, vec2(e.x, b.y), 0.0).w, textureLod(WHO, vec2(b.z, b.y), 0.0).w), max(textureLod(WHO, vec2(e.x, e.w), 0.0).w, textureLod(WHO, vec2(b.z, e.w), 0.0).w)));
            most = max(most, max(max(textureLod(WHO, vec2(b.x, e.y), 0.0).w, textureLod(WHO, vec2(b.x, b.w), 0.0).w), max(textureLod(WHO, vec2(e.z, e.y), 0.0).w, textureLod(WHO, vec2(e.z, b.w), 0.0).w)));
        }
        o_some = fades = step(0.004, most);
    }
    o_goes = most > 0.99925 ? 1.0 : max(fades, most < 0.004 || (most > 0.994 && most < 0.99775) ? 0.0 : 1.0) * 0.5;
}
#else
layout (binding = 0) uniform sampler2D SOME;     // step 1's; point
layout (binding = 1) uniform sampler2D GOES;
layout (location = 0) out float o_lands;         // where people are drawn over the picture
layout (location = 1) out float o_calm;          // where it stays as it is
layout (location = 2) out float o_rest;          // where the world is made anew
void main()
{
    vec2 n = 1.0 / vec2(textureSize(GOES, 0)), c = gl_FragCoord.xy * n; float goes = 0.0;
    for (float y = -2.0; y < 2.5; y += 1.0)
    {
        vec3 k = vec3(0.0, 1.0, 2.0) * n.x; float v = fma(y, n.y, c.y), by = abs(y) > 1.5 ? 0.6 : 0.0;
        goes = max(goes, max(max(textureLod(GOES, vec2(c.x, v), 0.0).x, textureLod(GOES, vec2(c.x - k.y, v), 0.0).x), textureLod(GOES, vec2(c.x + k.y, v), 0.0).x) - by);
        goes = max(goes, max(textureLod(GOES, vec2(c.x - k.z, v), 0.0).x, textureLod(GOES, vec2(c.x + k.z, v), 0.0).x) - 0.6);
    }
    o_rest = goes < 0.25 ? 0.0 : 1.0; o_calm = 1.0 - o_rest; o_lands = o_rest * textureLod(SOME, c, 0.0).x;
}
#endif
