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
layout (binding = 10) uniform sampler2D BLAST;   // (7.32) people_cover.glsl's: one pixel
// (7.32) The nearest of those who go somewhere (people.h: pe_shades): where each stands and by how much they have gone since the pose they are shown in, clip space of this picture (x, y, w). SHADES: how many; a unit of the view in one of clip space, across and up; the z of clip space.
layout (binding = 1, std140) uniform Whose { vec4 SHADES; vec4 SHADE[16]; };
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
// (7.32) A shadow that goes along with somebody, a lamp that flickers: that is what is taken half way. What changes by nearly half of the range and more, a flash, a blast, is as the frame has it: whatever of it was treated otherwise than its other half stood there cut off.
#define WEAK_(d_) clamp(3.0 - max(max(abs((d_).r), abs((d_).g)), abs((d_).b)) * (1.0 / 0.15), 0.0, 1.0)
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
    // (7.32) Smoke lies over him, a flash (people_fsh.glsl): he is left as the picture has him, and what lies over him changes as it does beside him, below. (Left out of that as well he stood there as a white figure in a flash half as bright, film night1.cast, 7587.)
    if (texelFetch(BLAST, ivec2(0), 0).x <= 0.0 && mix(mix(on.w, on.z, f.x), mix(on.x, on.y, f.x), f.y) >= TIGHT && (NEAR_.z == 0.0 || fast(fma(u, VIEW_.xy, TEXEL.zw))))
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
        // half of the way to the newest picture's light (people_plate.glsl). (7.32) The last picture's was not less than nothing: half way is never under half of what is there. The glow round somebody who runs by counts as light that has come, and where he had stood there was a black man beside him (the common attack, film all.deep3: 15834 to 15836).
        bool lost; if (MAP_.w > 0.0) { vec3 li_ = light(fc, MAP_.xy, lost); p.rgb = clamp(max(fma(li_, vec3(-MAP_.z * WEAK_(li_)), p.rgb), p.rgb * (1.0 - MAP_.z)), 0.0, 1.0); }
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
    if (a <= 0.0) discard;
    vec3 d;
    // (7.32) What moves by itself and is nobody, a ring that opens in a blast, the star of a fire: its way leads to where that piece of it was, not to what was here, and half of the change between the two was a grey that neither picture has, cut off hard at its rim (film all.last8). What was here says the way of the ground beside it. (As the frame has it was wrong as well: half of
    // such a star goes through the floor and says nothing of its own there, and it was cut in two along the floor's edge, film cast.n2, 7668; and changed as what lies round it, sparks were green, for the floor had just turned red.)
    uvec2 g_ = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); g_ &= ~(g_ >> 1); bool goes_ = ((g_.x | g_.y) & 0x10001u) != 0u;
#define BOTH_(m_) ((packHalf2x16(vec2(m_.y, 0.0)) & 1u) != 0u && max(abs(m_.x), abs(m_.y)) < 4.0)
    // (7.32) The farther the place has moved since, the less: from 72 output pixels on (the player's fastest turn makes 65), nothing from 120. When the camera leaps back at a shot, the picture with the eyes, which goes with the camera, lay over another piece of the hall than a frame ago, and there it stood a second time, a strip with a dark band above it (film shot.n1, 11511).
#define GOES_(m_) clamp(2.5 - max(abs(m_.x) * SIZE.x, abs(m_.y) * SIZE.y) * (1.0 / 96.0), 0.0, 1.0)
    if (!goes_ && BOTH_(m)) d = (textureLod(OLDER, fma(m, vec2(-0.5, 0.5), u), 0.0).rgb - textureLod(HISTORY, u, 0.0).rgb) * GOES_(m);
    else
    {
        // (7.32) Somebody has just gone from here, and how the light was nobody knows: as it was round about. Left as it is now while all round it is taken half way he stood there as a dark shape (film all.last2, 15524).
        vec4 s_ = vec4(0.0);
        for (int r_ = 1; r_ < 4 && s_.a < 0.5; r_++)
            for (int i_ = 0; i_ < 8; i_++)
            {
                vec2 p_ = fma(vec2(i_ < 3 ? 1.0 : i_ < 5 ? 0.0 : -1.0, i_ == 0 || i_ == 3 || i_ == 5 ? 1.0 : i_ == 1 || i_ == 6 ? 0.0 : -1.0), vec2(float(r_ * r_) * 11.0), fc);
                if (min(min(p_.x, p_.y), min(SIZE.x - p_.x, SIZE.y - p_.y)) < 1.0) continue;
                vec2 v_ = p_ * SIZE.zw, q_ = min(fma(v_, VIEW_.xy, TEXEL.zw), VIEW_.xy - 0.5) * TEXEL.xy, n_ = textureLod(MOTION, q_, 0.0).xy;
                if ((goes_ && s_.a > 0.5) || (packHalf2x16(vec2(textureLod(DEPTH, q_, 0.0).x, 0.0)) & 1u) != 0u || !BOTH_(n_)) continue;
                if (goes_) v_ = u;
                s_ += vec4((textureLod(OLDER, fma(n_, vec2(-0.5, 0.5), v_), 0.0).rgb - textureLod(HISTORY, v_, 0.0).rgb) * GOES_(n_), 1.0);
            }
        if (s_.a < 0.5) discard;
        d = s_.rgb / s_.a;
    }
    float most_ = max(max(abs(d.r), abs(d.g)), abs(d.b)), by_ = clamp(fma(most_, 12.0, -0.72), 0.0, 1.0) * WEAK_(d) * a * MAP_.z;
    // (7.32) Somebody's shadow is not two shadows, half as dark each: it goes with him, whole. Where he is a part of a step back his shadow is as well, and how much of this place it had covered by then is what the places a part of a step farther along say: they went through the same a little sooner, or later. A place that has become dark lies at the
    // shadow's fore edge and asks ahead of it, one that has become light behind it: on that side the ground is lit, and nothing else of the shadow comes in between. Two places are enough: the first alone is right for an edge that is sharp, the first without the second for a soft one, and the middle of the two is out by a sixth of what half way was.
    // A leg's shadow is thinner than a step is long, and then it lay here in neither picture: the place a part of a step ahead has it now and had not, the one the rest of the step behind had it and has not, and as dark as they are it was here. (tools/hitch/shade_sim.py tries it all against the truth.)
    // (Taken half way it was there twice in every real picture and once in every made one: thirty times a second, the hero's right behind him; film hero1. Taken whole from the one picture or the other its edge was hard and frayed; film wk2.hero.)
    vec3 now_ = textureLod(CLEAN, u, 0.0).rgb, dark_ = vec3(1.0); float thin_ = 0.0;
    if (SHADES.x > 0.5 && MAP_.z > 0.0 && !goes_ && BOTH_(m) && texelFetch(BLAST, ivec2(0), 0).x <= 0.0)
    {
        float w_ = SHADES.w / max(max(max(z.x, z.y), max(z.z, z.w)), 1e-6), near_ = 490000.0;      // (seven metres, in square centimetres)
        vec3 x_ = vec3(fma(u, vec2(2.0, -2.0), vec2(-1.0, 1.0)) * w_, w_); vec4 go_ = vec4(0.0);
        for (int i_ = 0; i_ < int(SHADES.x); i_++)
        {
            vec3 e_ = (x_ - SHADE[2 * i_].xyz) * vec3(SHADES.yz, 1.0); float q_ = dot(e_, e_);
            if (q_ < near_) { near_ = q_; go_ = SHADE[2 * i_ + 1]; }      // go_.w: which part of the step
        }
        const vec3 EYE_ = vec3(0.3, 0.6, 0.1);
        float l_ = dot(d, EYE_), is_ = dot(textureLod(HISTORY, u, 0.0).rgb, EYE_), lit_ = max(max(is_, is_ + l_), 0.02), r_ = l_ / lit_, of_[3]; vec3 as_[2], least_ = vec3(1.0); bool all_ = near_ < 490000.0;
        float k_[3] = float[3](1.0, 1.0 - 1.0 / max(go_.w, 0.1), (r_ > 0.0 ? 1.0 : -1.0) / max(go_.w, 0.1)), dim_ = 1.0;      // a part of the step ahead, the rest of it behind, a whole one to where it is lit
        for (int i_ = 0; i_ < 3 && all_; i_++)
        {
            vec3 y_ = x_ + go_.xyz * k_[i_]; vec2 v_ = fma(y_.xy / max(y_.z, 1.0), vec2(0.5, -0.5), vec2(0.5)), q_ = min(fma(v_, VIEW_.xy, TEXEL.zw), VIEW_.xy - 0.5) * TEXEL.xy, n_ = textureLod(MOTION, q_, 0.0).xy;
            all_ = max(abs(v_.x - 0.5), abs(v_.y - 0.5)) < 0.499 && (packHalf2x16(vec2(textureLod(DEPTH, q_, 0.0).x, 0.0)) & 1u) == 0u && BOTH_(n_);
            vec3 a_ = max(textureLod(OLDER, fma(n_, vec2(-0.5, 0.5), v_), 0.0).rgb, vec3(0.02)), b_ = max(textureLod(HISTORY, v_, 0.0).rgb, vec3(0.02)); float la_ = dot(a_, EYE_), lb_ = dot(b_, EYE_);
            of_[i_] = (la_ - lb_) / max(la_, lb_);
            if (i_ == 0) { as_[0] = b_ / a_; dim_ = lb_; least_ = b_; } else if (i_ == 1) { as_[1] = a_ / b_; least_ = min(least_, a_); }
        }
#if LIT
        // A flash, a lamp that goes on: everything round here has become lighter, and that is no shadow's edge. What a shadow takes on one side it gives back on the other, in the mean of the ground round it nothing changes (light(), above). A blow's flash went by tiles with it, squares in one picture of sixty a second (film tl2.cast, 7591).
        vec2 h_ = fc * MAP_.xy, j_ = MAP_.xy * 48.0; vec4 c_ = vec4(0.0);
        if (all_) c_ = textureLod(CHANGE, h_, 0.0) + textureLod(CHANGE, h_ + j_, 0.0) + textureLod(CHANGE, h_ - j_, 0.0) + textureLod(CHANGE, h_ + vec2(j_.x, -j_.y), 0.0) + textureLod(CHANGE, h_ + vec2(-j_.x, j_.y), 0.0);
        float own_ = MAP_.w > 0.0 ? 1.0 - clamp(max(max(abs(c_.r), abs(c_.g)), abs(c_.b)) / max(c_.a, 0.05) * 25.0 - 1.25, 0.0, 1.0) : 1.0;      // from five hundredths on less of it, from nine nothing
        all_ = all_ && own_ > 0.0;
#else
        const float own_ = 1.0;
#endif
        if (all_)
        {
            float fore_ = max(of_[0], 0.0), back_ = max(-of_[1], 0.0), p_ = max(abs(r_), 0.02), one_ = r_ > 0.0 ? fore_ : back_, two_ = max(r_ > 0.0 ? of_[2] : -of_[2], 0.0);
            float part_ = 0.5 * (clamp(one_ / p_, 0.0, 1.0) + clamp((one_ - two_) / p_, 0.0, 1.0));      // of the change here
            by_ = mix(by_, (r_ > 0.0 ? 1.0 - part_ : part_) * clamp(fma(most_, 25.0, -0.75), 0.0, 1.0) * clamp(a * 4.0, 0.0, 1.0), own_);
            float most2_ = max(fore_, back_);
            thin_ = own_ * clamp(3.0 * min(fore_, back_) / max(most2_, 0.001) - 0.6, 0.0, 1.0) * clamp(12.0 * most2_ - 0.4, 0.0, 1.0) * clamp(4.0 * lit_ / max(dim_, 0.001) - 4.4, 0.0, 1.0) * clamp(a * 4.0, 0.0, 1.0);
            dark_ = max((l_ > 0.0 ? now_ + d : now_) * clamp(0.5 * (as_[0] + as_[1]), 0.0, 1.0), least_ * 0.92);      // (never darker than those two were: this place may not have been lit in either picture)
        }
    }
    now_ += d * by_;
    o = vec4(mix(now_, min(now_, dark_), thin_), 1.0);
}
