#version 450 core
#define SAID 1
// People drawn once more, pass "world" (a frame's own picture, output resolution, in the tiles somebody was in or the light has changed in): the picture without those who are drawn over it afterwards: the ground they stand in front of is remembered
// (../../upscaler/plate). What changes without moving, a shadow under somebody's feet, a flame, is on its way as well (../ahead/late_fx.glsl).
layout (binding = 0) uniform sampler2D CLEAN;    // the newest picture without the interface; point
layout (binding = 1) uniform sampler2D DEPTH;    // pass 1's; point
layout (binding = 2) uniform sampler2D BEHIND;   // the world behind people, its colour times whether it is known; bilinear
layout (binding = 3) uniform sampler2D FX;       // how much of a tile has changed without having moved; bilinear
layout (binding = 4) uniform sampler2D OLDER;    // the upscaler's history of the last picture; bilinear
layout (binding = 5) uniform sampler2D HISTORY;  // ... of the newest one
layout (binding = 6) uniform sampler2D MOTION;   // pass 1's; point
layout (binding = 8) uniform sampler2D FADED;    // the marks of who fades, where NEAR_.w is not 0; point
#ifndef LIT
#define LIT 1
#endif
#ifndef STEADY
#define STEADY 0.02
#endif
#ifndef ENOUGH
#define ENOUGH 4.0       // five of a tile's sixteen places show the same ground in both pictures: that is enough to go by; one is not
#endif
#if LIT
#define FINE 1
#ifndef FLASH
#define FLASH 0.12        // so much in the mean round there
#endif
layout (binding = 7) uniform sampler2D CHANGE;   // people_fog.glsl's; bilinear
#if FINE
layout (binding = 9) uniform sampler2D LIGHT;    // people_light.glsl's; bilinear
#endif
#endif
layout (binding = 11) uniform sampler2D WHO;     // people_fsh.glsl's, where SIDE_.x says so; point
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

#if LIT
// (sf404) A flash, a trail: the light has changed since the last picture, by so much on the ground of the tiles round here (people_fog.glsl). Less than STEADY is no change of light.
// Whether there is one the ground a hundred pixels round says: the edges of a floor that goes by cancel out in it. How much it is here the cells of 8 x 8 beside this place say (people_light.glsl), the nearest most: a blade that stood at the edge of its own trail has the trail on one side of it and the dark on the other.
//    lost: a flash all round, and no ground near enough to say how much of it falls here: what is remembered is worth nothing any more. (An enemy in a blow had dark holes in the brightest of it, in every real picture: film zq.sword.)
vec3 light(vec2 p, vec2 tiles, out bool lost)      // output pixels; 1 / the size of CHANGE in them
{
    vec2 x = p * tiles, e = tiles * 48.0; // (sf512) The five at once; each number of them is named by itself, or the compiler puts every read into the sum and waits for one after the other.
    vec4 l = textureLod(CHANGE, x, 0.0), a = textureLod(CHANGE, x + e, 0.0), b = textureLod(CHANGE, x - e, 0.0), c = textureLod(CHANGE, x + vec2(e.x, -e.y), 0.0), d = textureLod(CHANGE, x + vec2(-e.x, e.y), 0.0);
    vec4 w = vec4(l.x + a.x + b.x + c.x + d.x, l.y + a.y + b.y + c.y + d.y, l.z + a.z + b.z + c.z + d.z, l.w + a.w + b.w + c.w + d.w);
    w.rgb = abs(w.rgb) / max(w.a, 0.05); float much = max(max(w.r, w.g), w.b); lost = false;
    if (much <= STEADY) return vec3(0.0);
    x = p * SIZE.zw; e = SIZE.zw * 10.0;
    vec4 f = textureLod(LIGHT, x, 0.0); a = textureLod(LIGHT, x + e, 0.0); b = textureLod(LIGHT, x - e, 0.0); c = textureLod(LIGHT, x + vec2(e.x, -e.y), 0.0); d = textureLod(LIGHT, x + vec2(-e.x, e.y), 0.0);
    f = vec4(fma(a.x + b.x + c.x + d.x, 0.1, f.x), fma(a.y + b.y + c.y + d.y, 0.1, f.y), fma(a.z + b.z + c.z + d.z, 0.1, f.z), fma(a.w + b.w + c.w + d.w, 0.1, f.w));
    lost = much > FLASH && f.a < 0.01; f = fma(l, vec4(0.02), f);
    return f.rgb * (clamp(fma(much, 1.0 / STEADY, -1.0), 0.0, 1.0) * clamp(f.a * 250.0, 0.0, 1.0) / max(f.a, 1e-4));
}
#endif
layout (location = 0) out vec4 o;
#ifdef SAID
layout (location = 0) flat in float i_fx;      // people_world_vsh.glsl's: the most any of the nine tiles round here has changed
#endif
#define FX_FROM 0.15
#ifndef WIDE_
#define WIDE_ 1
#endif
#ifndef TIGHT
#define TIGHT 0.35       // people_plate.glsl's
#endif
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
    vec4 mx = textureGather(MOTION, t, 0), my = textureGather(MOTION, t, 1);
    if (NEAR_.w > 0.0) { vec4 f = textureGather(FADED, k / vec2(textureSize(FADED, 0))), on_ = step(vec4(WALLS), f) * vec4(lessThan(floatBitsToUint(f) & 255u, uvec4(uint(FOUR_.z)))); if (on_.x + on_.y + on_.z + on_.w > 0.0) return true; }
#define FAST_(m_, a_, b_) (abs(m_) >= 4.0 ? step(b_, abs(m_)) : step(a_, abs(m_)))
    vec4 r = vec4(FAST_(mx.x, a.x, b.x) + FAST_(my.x, a.y, b.y), FAST_(mx.y, a.x, b.x) + FAST_(my.y, a.y, b.y), FAST_(mx.z, a.x, b.x) + FAST_(my.z, a.y, b.y), FAST_(mx.w, a.x, b.x) + FAST_(my.w, a.y, b.y));
    return r.x + r.y + r.z + r.w > 0.0;
}
void main()
{
    vec2 fc = gl_FragCoord.xy, u = fc * SIZE.zw, t = fma(u, VIEW_.xy, TEXEL.zw) * TEXEL.xy;
    // What counts as theirs is a texel wider than they are, and four of those are asked: from 1.2 pixels beyond their outline on the picture is the world's own (bleed.py), and it stays.
    vec4 z = textureGather(DEPTH, t); uvec2 k = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); k &= k >> 1; vec4 on = vec4(k.x & 1u, (k.x >> 16) & 1u, k.y & 1u, (k.y >> 16) & 1u);
    vec2 f = fract(fma(u, VIEW_.xy, TEXEL.zw - 0.5));
    if (mix(mix(on.w, on.z, f.x), mix(on.x, on.y, f.x), f.y) >= TIGHT && (NEAR_.z == 0.0 || fast(fma(u, VIEW_.xy, TEXEL.zw))))
    {
        // (sf416) Somebody will be drawn over it, through and through: nobody sees it.
        if (SIDE_.x > 0.5) { vec4 a_ = textureGather(WHO, u - SIZE.zw * 0.5, 3), b_ = textureGather(WHO, u + SIZE.zw * 0.5, 3);
        if (min(min(min(a_.x, a_.y), min(a_.z, a_.w)), min(min(b_.x, b_.y), min(b_.z, b_.w))) > 0.9999) discard;
        // (sf480) Here he is left as the picture has him (people_fsh.glsl: CALM; a_.y is this very pixel), so nothing of the ground goes over him. "Who" asks how fast he goes for four pixels at once, in the middle of them (sf417), and here each asks for itself: where what stands of him meets what moves the two said
        // different things, and the floor showed through as a white line of one pixel, across coats, skirts and hair, in every real picture of whoever walked past a camera that stood (a player, 12-27; films cs.on, cs.off; in 7.27 as well).
        // (sf507) And one pixel more beside him: his outline is soft in the picture, and ends a pixel farther out than the raster says. While somebody went by behind the hero the ground stood there as it is, a white line of one pixel between the two in every real picture (film n41.pe.now.2: 14 to 43 pixels a picture brighter than
        // the picture before and the one behind it). What the picture has there is what the next one shows.
        vec4 l_ = step(vec4(0.004), vec4(a_.x, a_.z, b_.x, b_.z)) * step(vec4(a_.x, a_.z, b_.x, b_.z), vec4(0.02));
        if (a_.y < 0.02 && a_.y + l_.x + l_.y + l_.z + l_.w > 0.004) discard; }
        vec4 p = textureLod(BEHIND, u, 0.0);
        if (p.a < 0.2) discard;        // nobody knows what is there: they stay
        p.rgb /= p.a;
#if LIT
        bool lost; if (MAP_.w > 0.0) p.rgb = clamp(fma(light(fc, MAP_.xy, lost), vec3(-MAP_.z), p.rgb), 0.0, 1.0);        // half of the way to the newest picture's light (people_plate.glsl)
#endif
        o = vec4(p.rgb, 1.0);
        return;
    }
#ifdef SAID
    if (i_fx <= FX_FROM) discard;       // (sf419) a, below, is 0 then
#endif
#if WIDE_
    // (sf408) Between the tiles over half a tile and more: a trail that is taken half way in one and stands whole in the next had an upright edge there (film zq.att0.2, 20).
    vec2 x_ = fc * MAP_.xy, w_ = MAP_.xy * 14.0;
    vec4 fx_ = vec4(textureLod(FX, x_ + w_, 0.0).x, textureLod(FX, x_ - w_, 0.0).x, textureLod(FX, x_ + vec2(w_.x, -w_.y), 0.0).x, textureLod(FX, x_ + vec2(-w_.x, w_.y), 0.0).x);
    float a = clamp(fma(fx_.x + fx_.y + fx_.z + fx_.w, 0.75, -3.0 * FX_FROM), 0.0, 1.0);
#else
    float a = clamp(fma(textureLod(FX, fc * MAP_.xy, 0.0).x, 5.0, -5.0 * FX_FROM), 0.0, 1.0);
#endif
    vec2 m = textureLod(MOTION, min(t, (VIEW_.xy - 0.5) * TEXEL.xy), 0.0).xy;
    if (a <= 0.0 || (packHalf2x16(vec2(m.y, 0.0)) & 1u) == 0u || max(abs(m.x), abs(m.y)) >= 4.0) discard;
    vec3 d = textureLod(OLDER, fma(m, vec2(-0.5, 0.5), u), 0.0).rgb - textureLod(HISTORY, u, 0.0).rgb;
    o = vec4(textureLod(CLEAN, u, 0.0).rgb + d * (clamp(fma(max(max(abs(d.r), abs(d.g)), abs(d.b)), 12.0, -0.72), 0.0, 1.0) * a * MAP_.z), 1.0);
}
