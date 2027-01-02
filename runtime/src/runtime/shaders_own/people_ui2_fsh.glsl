#version 450 core
#define MADE 1
#define LAYER2 1
// People drawn once more, pass "over" (output resolution, in the tiles they are in; what is there times 1 - o.a, and o.rgb): their colours over the world, their outline smooth.
// Whoever fades before the camera is share s of the picture and what is behind them the rest: that is remembered (../../upscaler/plate), so it is taken off, and the ground at their new place shows through instead.
layout (binding = 0) uniform sampler2D WHO;      // people_fsh.glsl's; point
layout (binding = 1) uniform sampler2D CLEAN;    // the newest picture without the interface; bilinear
layout (binding = 2) uniform sampler2D OLDER;    // the last one, as the upscaler's history has it; bilinear
layout (binding = 5) uniform sampler2D BEHIND;   // the world behind people in the newest picture, its colour times whether it is known; bilinear
#ifdef MADE
layout (binding = 3) uniform sampler2D UI;       // what the interface adds; point
layout (binding = 4) uniform sampler2D THROUGH;  // ... and lets through
layout (binding = 7) uniform sampler2D KNOWN;   // (7.32) the tiles in which UI began as CLEAN, not black: 40 x 30 of the picture; point
#endif
layout (binding = 6) uniform sampler2D WHO_L;    // WHO, bilinear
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


layout (location = 0) out vec4 o;
// (sf481) LAYER2: the second layer, whoever fades, behind and before those who are all there. WHO still has the first layer in it: they are not drawn again, but they count: where he passes behind somebody his edge is not the edge of anything one looks past, and nothing of the ground shines between the two
// (it was softened there against the ground: a light line of one pixel round the hero's arm and along a girl's skirt, film cu.now.1).
#define SOLID 0.9945     // so much of somebody and more: the first layer (people.h: PE_WHOLE)
#ifdef LAYER2
#define NOT_AGAIN(w_) if ((w_).w >= SOLID) discard;
#else
#define NOT_AGAIN(w_)
#endif
#ifndef CRISP
#define CRISP 1.5
#endif
#define THERE 0.004      // (sf403) o.w of people_fsh.glsl: so much of somebody who is left as the picture has him: he counts as theirs, and nothing goes over him
#ifndef INWARD
#define INWARD 0.75     // output pixels: at their edge the picture holds something of the ground of then: the colour is taken so much farther in
#endif
// Catmull-Rom (-0.75) in five reads, as ../ahead/fga_out.glsl: made and real pictures equally sharp
#define CUBE (-0.75)
#define MIDDLE 0.2225
vec3 sharp(vec2 hp)
{
    vec2 hb = floor(hp), f = hp - hb, p = fma(-f, f, f), s = p * CUBE, w3 = s * f, w0 = s - w3, w12 = 1.0 - s;
    vec2 t0 = hb * SIZE.zw, t12 = fma(fma(p * MIDDLE, fma(f, vec2(2.0), vec2(-1.0)), f), SIZE.zw, fma(SIZE.zw, vec2(0.5), t0)), t3 = fma(SIZE.zw, vec2(2.5), t0);
    t0 = fma(SIZE.zw, vec2(-0.5), t0);
    vec3 c = textureLod(CLEAN, t12, 0.0).rgb * (w12.x * w12.y);
    c = fma(textureLod(CLEAN, vec2(t12.x, t0.y), 0.0).rgb, vec3(w12.x * w0.y), c);
    c = fma(textureLod(CLEAN, vec2(t0.x, t12.y), 0.0).rgb, vec3(w0.x * w12.y), c);
    c = fma(textureLod(CLEAN, vec2(t3.x, t12.y), 0.0).rgb, vec3(w3.x * w12.y), c);
    c = fma(textureLod(CLEAN, vec2(t12.x, t3.y), 0.0).rgb, vec3(w12.x * w3.y), c);
    return fma(c, vec3(s.x * s.y), c);
}
// at: the pixel w is of. (sf417) Worked out for four pixels at once it is the place of the middle of them.
vec2 place(vec4 w, vec2 at) { return fma(fract(at * 0.5) * 2.0 - 1.0, SIZE.zw * FOUR_.x, fma(w.xy, vec2(1.5), vec2(-0.25))); }
// A part of them that neither picture shows: the colour of the rest of them round there, as people_fsh.glsl has worked it out.
vec3 kept(vec4 w) { uint q = uint(fma(w.x, 65535.0, 0.5)); return vec3(vec2(float(q >> 8), float(q & 255u)) * (1.0 / 255.0), w.y); }
#ifdef MADE
// (7.32) What the interface adds. A colour that goes over 1 in the frame's own picture is cut there before the next draw; over black nothing goes over 1, and a dialogue's window, what shines under its dark pane, came out 4 to 15 of 255 bluer here, thirty times a second.
// So the first layer does not begin black where the interface was in the last frame (KNOWN): there it begins as this very picture and is drawn over, and cut, as the frame's own is. What was added is that, less what was let through of the picture: where the world under
// the interface stands still, this picture has to the bit what the frame's own has.
vec3 adds(vec3 u_, vec3 t_, vec2 at_)
{
    if (t_.r + t_.g + t_.b > 2.999 && u_.r + u_.g + u_.b < 0.001) return u_;
    return fma(textureLod(CLEAN, at_, 0.0).rgb * (textureLod(KNOWN, at_, 0.0).x * FOUR_.w), -t_, u_);
}
#endif
void main()
{
    vec2 fc = gl_FragCoord.xy, u = fc * SIZE.zw, h = SIZE.zw * 0.5;
    // Whose the nine pixels round here are: two gathers have seven of them.
    // (sf510: all that depends on nothing at once; sf512: each number asked about by itself, or the compiler puts the gather into the question and waits for one after the other)
    vec4 a = textureGather(WHO, u - h, 3), b = textureGather(WHO, u + h, 3), w = textureLod(WHO, u, 0.0); vec2 four_ = textureLod(WHO_L, fma(fract(fc * 0.5) - 0.5, SIZE.zw, u), 0.0).xy;      // (-1,0) (0,0) (0,-1) (-1,-1);  (0,1) (1,1) (1,0) (0,0)
    a = vec4(step(THERE, a.x), step(THERE, a.y), step(THERE, a.z), step(THERE, a.w)); b = vec4(step(THERE, b.x), step(THERE, b.y), step(THERE, b.z), step(THERE, b.w));
    if (w.w >= THERE && w.w < 0.02) discard;
    float all_ = a.x + a.y + a.z + a.w + b.x + b.y + b.z;
    vec3 c; float cover = 1.0; vec2 p;
    if (all_ > 6.5)
    {
        NOT_AGAIN(w)
        p = place(w, fc);
        if (FOUR_.x > 0.5)
        {
            // The four pixels take their share of the way to the next four: where he is seen larger or smaller than in that picture they do not lie a pixel apart in it (a visor that turns to the camera had a grid of dots, film zx.man). Is that somewhere else altogether, another part of him lies there.
            vec2 q = fma(four_, vec2(1.5), vec2(-0.25)), e = abs(q - fma(w.xy, vec2(1.5), vec2(-0.25))) * SIZE.xy;
            if (max(e.x, e.y) < 1.5) p = q;
        }
        if (w.z < 0.125) c = kept(w);
        else c = w.z > 0.75 || w.z < 0.375 ? sharp(p * SIZE.xy - 0.5) : textureLod(OLDER, p, 0.0).rgb;
    }
    else
    {
        if (all_ < 0.5) discard;
        vec2 eg = vec2(textureLod(WHO, fma(SIZE.zw, vec2(1.0, -1.0), u), 0.0).w, textureLod(WHO, fma(SIZE.zw, vec2(-1.0, 1.0), u), 0.0).w); float e = step(THERE, eg.x), g = step(THERE, eg.y);
        cover = (4.0 * a.y + 2.0 * (a.x + a.z + b.x + b.z) + a.w + b.y + e + g) * (1.0 / 16.0);
        // Towards the middle of them.
        vec2 d = vec2(2.0 * (b.z - a.x) + b.y + e - a.w - g, 2.0 * (b.x - a.z) + b.y + g - a.w - e); float l = max(abs(d.x), abs(d.y));
        d = l > 0.0 ? d / l : vec2(0.0);
        if (w.w < 0.02)
        {
            // (sf507) As much of them on one side as on the other: a gap one pixel wide, or a hole. Nobody came over it, and the ground stood there as it is: white dots between two coats (reveal_gl.py: 14 specks of a hundred such pixels, 6 now). Not beside one who is left as the picture has him: he is in it.
            vec2 n = floor(d + 0.5);
            if (l == 0.0) { n = a.x > 0.5 ? vec2(-1.0, 0.0) : vec2(0.0, -1.0); if (textureLod(WHO, fma(SIZE.zw, -n, u), 0.0).w < 0.02) discard; d = n; }
            w = textureLod(WHO, fma(SIZE.zw, n, u), 0.0);
            if (w.w < 0.02) { n = abs(d.x) > abs(d.y) ? vec2(sign(d.x), 0.0) : vec2(0.0, sign(d.y)); w = textureLod(WHO, fma(SIZE.zw, n, u), 0.0); }
            fc += n;
            if (w.w < 0.02) discard;
        }
        NOT_AGAIN(w)
        p = fma(d, SIZE.zw * (abs(fract(w.z * 2.0) - 0.86) < 0.05 ? 0.0 : INWARD), place(w, fc));     // (sf484: not twice: people_fsh.glsl, TAKEN_IN)
        if (w.z < 0.125) c = kept(w);
        else c = w.z > 0.75 || w.z < 0.375 ? textureLod(CLEAN, p, 0.0).rgb : textureLod(OLDER, p, 0.0).rgb;
    }
    cover = clamp(fma(cover, CRISP, 0.5 - 0.5 * CRISP), 0.0, 1.0);     // (sf401: the upscaler's own edge is nearly as hard as that)
    float s = 1.0;
    if (w.z < 0.125) { s = w.w; c *= s; }
    else if (w.w < 0.99)
    {
        vec4 b_ = textureLod(BEHIND, p, 0.0);
        if (b_.a > 0.2)        // nobody knows what is behind: they go on their way as they are
        {
            // (sf481) Is it that ground that shows through him there? Where somebody else stands behind him it is that one, and the ground taken off instead left less than nothing (a dark blot beside a girl's hand before another's coat, film cu.now.1), or more than all of him. Then he goes on as he is, with what shows through him.
            s = w.w; vec3 d_ = c - b_.rgb * ((1.0 - s) / b_.a); float no_ = clamp(max(-min(min(d_.r, d_.g), d_.b), max(max(d_.r, d_.g), d_.b) - s - 0.02) * 30.0 - 0.3, 0.0, 1.0);
            c = mix(max(d_, vec3(0.0)), c, no_); s = mix(s, 1.0, no_);
        }
    }
#ifdef MADE
    if (RIMS_.x + RIMS_.z > 0.5 && w.z >= 0.125) c = rim(c, p * SIZE.xy, gl_FragCoord.xy);      // (7.32)
    vec3 t_ = textureLod(THROUGH, u, 0.0).rgb;
    c = fma(c, t_, adds(textureLod(UI, u, 0.0).rgb, t_, u) * s);
#endif
#ifdef TELL
    // A test's: the last three bits of blue: 1 the newest picture, 2 the same, farther in, 3 the last one, 4 the same, farther in, 5 the newest one though it does not show him, 6 a colour of the tiles round there; 7 his outline.
    float k_ = cover < 0.999 ? 7.0 : w.z < 0.125 ? 6.0 : w.z < 0.375 ? 5.0 : w.z < 0.46 ? 4.0 : w.z < 0.75 ? 3.0 : w.z < 0.97 ? 2.0 : 1.0;
    c.b = (floor(clamp(c.b, 0.0, 1.0) * 31.875) * 8.0 + k_) * (1.0 / 255.0);
#endif
    o = vec4(c * cover, s * cover);
}
