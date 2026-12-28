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
layout (binding = 7) uniform sampler2D SHOWN;    // (sf528) the frame's own picture, the interface over it; point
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
// (sf528) What stands on the screen is here exactly what it is in the frame's own picture. The two layers know nothing of a colour that went over 1 there and was cut before the next draw (a dialogue's window: what shines under its dark pane came out 4 of 255 bluer here, thirty times a second).
// So: the frame's own picture is taken at its word, up to 48 steps of 255; where the interface moves it has it half way (gpu_ui_even), and there up to 6.
layout (binding = 3, std140) uniform Moved { vec4 MOVED[8]; };     // the draws that go out twice: left, top, right, bottom; output pixels
vec3 stands(vec3 u_, vec3 t_, vec2 at_)
{
    if (t_.r + t_.g + t_.b > 2.999 && u_.r + u_.g + u_.b < 0.001) return u_;
    vec3 e_ = textureLod(SHOWN, at_, 0.0).rgb - fma(textureLod(CLEAN, at_, 0.0).rgb, t_, u_);
    float far_ = max(max(abs(e_.r), abs(e_.g)), abs(e_.b)); vec2 p_ = gl_FragCoord.xy;
    if (far_ > FOUR_.w * 8.0) return u_;
    if (far_ > FOUR_.w)
        for (int i = 0; i < 8; i++)
            if (p_.x > MOVED[i].x && p_.y > MOVED[i].y && p_.x < MOVED[i].z && p_.y < MOVED[i].w) return u_;
    return u_ + e_;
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
    vec3 t_ = textureLod(THROUGH, u, 0.0).rgb;
    c = fma(c, t_, stands(textureLod(UI, u, 0.0).rgb, t_, u) * s);
#endif
#ifdef TELL
    // A test's: the last three bits of blue: 1 the newest picture, 2 the same, farther in, 3 the last one, 4 the same, farther in, 5 the newest one though it does not show him, 6 a colour of the tiles round there; 7 his outline.
    float k_ = cover < 0.999 ? 7.0 : w.z < 0.125 ? 6.0 : w.z < 0.375 ? 5.0 : w.z < 0.46 ? 4.0 : w.z < 0.75 ? 3.0 : w.z < 0.97 ? 2.0 : 1.0;
    c.b = (floor(clamp(c.b, 0.0, 1.0) * 31.875) * 8.0 + k_) * (1.0 / 255.0);
#endif
    o = vec4(c * cover, s * cover);
}
