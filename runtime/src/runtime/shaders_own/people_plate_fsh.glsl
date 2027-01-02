#version 450 core
// The world behind people (../../upscaler/plate/README.md) for people drawn once more, output resolution, in the tiles that somebody is in. Their outline is their mesh's now, so what lies right beside it is seen in every picture, all round them, and not only in a gap they leave. Therefore:
//   * where nobody is, a texel or two round them left out, and where this place's own surface was seen in the last picture: as ../../upscaler/plate/plate.glsl;
//   * the rim of what counts as theirs (pass 1 widens everybody by a texel, and four of those are asked here): 1.2 pixels beyond their outline there is no trace of them left (bleed.py), so this frame's picture is right there, and it was a guess;
//   * a place whose surface was not where the way back leads (an edge in depth behind them, a camera that goes sideways): the farther surface has come out from behind the nearer one, from right beside that edge. It got whatever lay there, a dash a frame;
//   * what nobody has seen: the ground round there, smooth (people_fog.glsl), anew in every frame.
// Alpha as there: 1: known; 1/3: a guess; 0, with black: nothing yet. The colour is times alpha.
#ifdef BENCH
layout (binding = 0) uniform sampler2D MOTION_;
uvec4 halves(vec4 a) { return uvec4(packHalf2x16(vec2(a.x, 0.0)), packHalf2x16(vec2(a.y, 0.0)), packHalf2x16(vec2(a.z, 0.0)), packHalf2x16(vec2(a.w, 0.0))); }
uvec4 theirs4(vec2 t) { return halves(textureGather(MOTION_, t, 0)); }
#else
layout (binding = 0) uniform usampler2D MOTION;  // pass 1's, seen as whole numbers (R16G16_Uint); the last bit of x: somebody is within a texel; point
uvec4 theirs4(vec2 t) { return textureGather(MOTION, t, 0); }
#endif
layout (binding = 1) uniform sampler2D DEPTH;    // pass 1's nearest depth around a texel; point
layout (binding = 2) uniform sampler2D BEFORE;   // the last frame's; point
layout (binding = 3) uniform sampler2D NOW;      // this frame's picture, as the history has it; bilinear
layout (binding = 4) uniform sampler2D LAST;     // the last frame's; bilinear
layout (binding = 5) uniform sampler2D PLATE;    // the last frame's of these, the colour; bilinear
layout (binding = 6) uniform sampler2D PLATE_Z;  // and the depth; point
layout (binding = 7) uniform sampler2D TILES;    // the tiles they were in; point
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
layout (binding = 12) uniform sampler2D CHANGE;  // people_fog.glsl's; bilinear
#if FINE
layout (binding = 13) uniform sampler2D LIGHT;   // people_light.glsl's; bilinear
#endif
#endif
#ifndef SEEN
#define SEEN 1
#endif
#if SEEN
// (sf437) What shows between the pixels of somebody who fades before the camera (../../fade/fade_even.glsl): ground that has come into the picture behind him, and nobody had seen: it was the smooth ground round there until he had gone by, in every made picture of a fast turn, and the size of him, close to the camera.
layout (binding = 14) uniform sampler2D SHOWS;   // times whether it is ground; bilinear
layout (binding = 15) uniform sampler2D SHOWS_Z; // its depth, 0: none; point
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

#if LIT
// (sf404) A flash, a trail: the light has changed since the last picture, by so much on the ground of the tiles round here (people_fog.glsl). Less than STEADY is no change of light.
// Whether there is one the ground a hundred pixels round says: the edges of a floor that goes by cancel out in it. How much it is here the cells of 8 x 8 beside this place say (people_light.glsl), the nearest most: a blade that stood at the edge of its own trail has the trail on one side of it and the dark on the other.
//    lost: a flash all round, and no ground near enough to say how much of it falls here: what is remembered is worth nothing any more. (An enemy in a blow had dark holes in the brightest of it, in every real picture: film zq.sword.)
//    LITTLE (sf479): nothing of it anywhere in this tile: people_plate_vsh.glsl has asked for the whole of it at once; five reads for every place that is known were a fifth of what those cost
// Whether the light on the ground has changed since the last picture (people_plate.glsl: light): by how much, from what people_fog.glsl says of the tiles a hundred pixels round. CHANGE: a pixel a tile of 32 x 32: the change times how much of the tile both pictures show, and that; bilinear.
float flash(vec2 x, vec2 e, vec4 l)      // the place, and 48 output pixels, in CHANGE's coordinates; what CHANGE has at the place
{
    vec4 w = l + textureLod(CHANGE, x + e, 0.0) + textureLod(CHANGE, x - e, 0.0) + textureLod(CHANGE, x + vec2(e.x, -e.y), 0.0) + textureLod(CHANGE, x + vec2(-e.x, e.y), 0.0);
    w.rgb = abs(w.rgb) / max(w.a, 0.05); return max(max(w.r, w.g), w.b);
}
// The same for all of a tile, the most of it: its corners and its middle.
#define FLASH_NONE 0.01      // less than that: nowhere in the tile is there a change (half of people_plate.glsl's STEADY)
float flash_tile(vec2 tile, vec2 tiles)      // tiles: 1 / the size of CHANGE in output pixels
{
    float m = 0.0;
    for (int i = 0; i < 5; i++) { vec2 x = (tile + (i == 4 ? vec2(0.5) : vec2(float(i & 1), float(i >> 1)))) * 32.0 * tiles; m = max(m, flash(x, tiles * 48.0, textureLod(CHANGE, x, 0.0))); }
    return m;
}

#ifdef BENCH
#define FLASH_T flash_tile(floor(gl_FragCoord.xy * (1.0 / 32.0)), TEXEL.zw)
#else
layout (location = 0) flat in float flash_;
#define FLASH_T flash_
#endif
#define LITTLE (FLASH_T < FLASH_NONE)
// (7.32) people_plate_vsh.glsl: deep inside of somebody, and the ground all round has become another: what is remembered in this tile is worth no more than after a cut.
#ifdef BENCH
#define NO_LAST WHAT.x
#else
#define NO_LAST max(WHAT.x, flash_ - 2.0)
#endif
vec3 light(vec2 p, vec2 tiles, out bool lost)      // output pixels; 1 / the size of CHANGE in them
{
    vec2 x = p * tiles, e; vec4 l = textureLod(CHANGE, x, 0.0); float much = flash(x, tiles * 48.0, l); lost = false;
    if (much <= STEADY) return vec3(0.0);
    x = p * SIZE.zw; e = SIZE.zw * 10.0;
    vec4 f = fma(textureLod(LIGHT, x + e, 0.0) + textureLod(LIGHT, x - e, 0.0) + textureLod(LIGHT, x + vec2(e.x, -e.y), 0.0) + textureLod(LIGHT, x + vec2(-e.x, e.y), 0.0), vec4(0.1), textureLod(LIGHT, x, 0.0));
    lost = much > FLASH && f.a < 0.01; f = fma(l, vec4(0.02), f);
    return f.rgb * (clamp(fma(much, 1.0 / STEADY, -1.0), 0.0, 1.0) * clamp(f.a * 250.0, 0.0, 1.0) / max(f.a, 1e-4));
}
#endif
#ifndef BEFORE_HIM_NOT
#define BEFORE_HIM_NOT 1
#endif
#ifndef BEFORE_BY
#define BEFORE_BY 1.3        // (the floor before his shoes is a little nearer than they are, and is his ground)
#endif
#ifndef SCAN
#define SCAN 3           // (sf471) so many places of the line on which it lay in the last picture; 0: none. (sf482) Eight until then; three are as good to the last digit (fill_truth.py, 946 963 967 974), and need no looks beforehand
#endif
#ifndef NEARER
#define NEARER 1            // (sf472) a surface that is nearer and lay on the same line hides the one the way back led to: 974 (the lounge behind coloured glass) 6.9 -> 5.5 per cent of the places far off
#endif
#ifndef NEARER_ROUND
#define NEARER_ROUND 1      // (sf476) ... which is asked only where the ground round there has anything as near as that: sixteen reads of every place that is known, in every turn, for what is seldom there
#endif
#ifndef NEARER_BY
#define NEARER_BY 1.25
#endif
#ifndef SCAN_ALIKE
#define SCAN_ALIKE 0.03
#endif
#ifdef BENCH
#define STEPS_ float(SCAN)
#else
#define STEPS_ min(HALF.y - 1.0, 32.0)      // the runtime's number, g_o2n_pl_scan
#endif
#ifndef NEXTTO
#define NEXTTO 1         // (sf470) 0: a guess is the smooth ground up to the very edge
#endif
#ifdef BENCH
#define BESIDE true
#else
#define BESIDE (HALF.y > 0.5)      // the runtime's switch, g_o2n_pl_beside
#endif
#ifndef RINGS
#define RINGS 3
#endif
#ifndef RING_1
#define RING_1 1.5
#endif
#ifndef RING_2
#define RING_2 3.25
#endif
#ifndef NEXTTO_OVER
#define NEXTTO_OVER 2.5
#endif
layout (location = 0) out vec4 o;    // the world's colour, and whether it is known
layout (location = 1) out float o_z; // its depth in this frame, its last bit: a guess; -1: nobody has seen it
#ifndef TIGHT
#define TIGHT 0.35       // of the four texels' weights round a pixel, what is theirs: less than this: more than 1.2 pixels beyond their outline
#endif
#ifndef SHIFT
#define SHIFT 2          // output pixels
#endif
#ifndef ALIKE
#define ALIKE 0.1        // depths so close (a share of them): the same surface
#endif
#ifndef VOTE
#define VOTE 1
#endif
#ifndef ALONE
#define ALONE 0.6        // the mean of 16 pixels round it, of what is known (1) and guessed (1/3): two of five are known
#endif
#ifdef BENCH
#define LEAST (4.0 * ALONE)
#else
#define LEAST WHAT.z     // the runtime's, four times that; 0: no vote
#endif
#define CUBIC(T, hp_) { \
    vec2 h_ = (hp_) - 0.5, hb = floor(h_), f = h_ - hb, p_ = fma(-f, f, f), s = p_ * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s; \
    vec2 t0 = hb * SIZE.zw, t12 = fma(fma(p_ * (0.4618 * 2.0), f - 0.5, f), SIZE.zw, t0 + HALF.zw), t3 = fma(SIZE.zw, vec2(2.5), t0); \
    t0 -= HALF.zw; \
    vec4 c0_ = textureLod(T, t12, 0.0), c1_ = textureLod(T, vec2(t12.x, t0.y), 0.0), c2_ = textureLod(T, vec2(t0.x, t12.y), 0.0), c3_ = textureLod(T, vec2(t3.x, t12.y), 0.0), c4_ = textureLod(T, vec2(t12.x, t3.y), 0.0); \
    c = c0_ * (w12.x * w12.y) + c1_ * (w12.x * w0.y) + c2_ * (w0.x * w12.y) + c3_ * (w3.x * w12.y) + c4_ * (w12.x * w3.y); c = fma(c, vec4(s.x * s.y), c); }
// The same of PLATE: nothing more is read where the middle is a guess, and the four of the vote (VOTED) only where the sides are not all known; sure_ becomes how sure it is.
#define CUBIC_KNOWN(hp_) { \
    vec2 h_ = (hp_) - 0.5, hb = floor(h_), f = h_ - hb, p_ = fma(-f, f, f), s = p_ * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s; \
    vec2 t0 = hb * SIZE.zw, t12 = fma(fma(p_ * (0.4618 * 2.0), f - 0.5, f), SIZE.zw, t0 + HALF.zw); vec4 c0_ = textureLod(PLATE, t12, 0.0); \
    if (c0_.a > 0.75) \
    { \
        vec2 t3 = fma(SIZE.zw, vec2(2.5), t0); t0 -= HALF.zw; \
        c = c0_ * (w12.x * w12.y); { vec4 c1_ = textureLod(PLATE, vec2(t12.x, t0.y), 0.0), c2_ = textureLod(PLATE, vec2(t0.x, t12.y), 0.0); sure_ = min(c1_.a, c2_.a); c += c1_ * (w12.x * w0.y); c += c2_ * (w0.x * w12.y); } \
        { vec4 c1_ = textureLod(PLATE, vec2(t3.x, t12.y), 0.0), c2_ = textureLod(PLATE, vec2(t12.x, t3.y), 0.0); sure_ = min(sure_, min(c1_.a, c2_.a)); c += c1_ * (w3.x * w12.y); c += c2_ * (w12.x * w3.y); } c = fma(c, vec4(s.x * s.y), c); \
        if (sure_ < 0.99) { VOTED(hp_) } \
        sure_ = c.a; \
    } }
float depth_(float z) { return unpackHalf2x16(packHalf2x16(vec2(z, z)) & ~3u).x; }
float guess_(float z) { return unpackHalf2x16((packHalf2x16(vec2(z, z)) & ~2u) | 1u).x; }
bool inside(vec2 p) { return min(min(p.x, p.y), min(SIZE.x - p.x, SIZE.y - p.y)) > 0.5; }
// The world's depth at a place of the last picture; -1: nobody knows it.
float then_(vec2 p)
{
    // (sf510) All three at once: a read that waits for another one is what this pass spends its time on, not the read itself.
    float in_ = textureLod(TILES, p * TEXEL.zw, 0.0).x, a_ = textureLod(PLATE_Z, p * SIZE.zw, 0.0).x, b_ = textureLod(BEFORE, fma(p, THERE.xy, THERE.zw) * TEXEL.xy, 0.0).x;
    return in_ > 0.5 ? a_ : b_;
}
float known(vec2 p) { return inside(p) ? then_(p) : -1.0; }
bool seen_(float w) { return w > 0.0 && (packHalf2x16(vec2(w, 0.0)) & 1u) == 0u; }
vec2 place(vec4 c0, float was, out float z)      // where what had that depth then was, and its depth now
{
    z = max((was * c0.w - c0.z) / (BACK[2].z - was * BACK[2].w), 0.0); vec4 q = fma(BACK[2], vec4(z), c0); return fma(q.xy / q.w, vec2(0.5, -0.5), vec2(0.5)) * SIZE.xy;
}
vec4 clip(vec2 fc) { vec2 n = fma(fc * SIZE.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)); return fma(BACK[0], vec4(n.x), fma(BACK[1], vec4(n.y), BACK[3])); }
#if SCAN
// (sf471) The last picture showed it, and the two depths asked with did not lead there: a row of thin posts, a rail, a door frame before a far wall, with the camera on its way (film zK.arc3.round: a grey patch in the shape of his hair). What stands behind him is farther than he
// is, and wherever it stands, in the last picture it lies on one line: that is gone along, from far off up to him. A place on it counts whose surface leads back to itself; the nearest of them hides the others.
//    than: only what is nearer than this
bool along_(vec2 fc, vec2 t, float than)
{
    if (max(NO_LAST, WHAT.w) > 0.5 || STEPS_ < 0.5) return false;
    vec4 c0_ = clip(fc); float him_ = textureLod(DEPTH, t * TEXEL.xy, 0.0).x, best_ = 0.0, z1_ = 0.0, z2_ = than; vec2 at_ = vec2(0.0);
    // (Most of what is hidden was hidden in the last picture as well, all along the line: three looks at it say so. What nobody had seen even then has a depth that is a guess, its last bit.)
    // (Where the way back led somewhere they would say yes: not asked.)
    bool go_ = than > 0.0 || STEPS_ < 4.0;
    if (!go_) { float k0_ = known(place(c0_, him_ * 0.1, z1_)), k1_ = known(place(c0_, him_ * 0.45, z1_)), k2_ = known(place(c0_, him_ * 0.8, z1_)); go_ = seen_(k0_) || seen_(k1_) || seen_(k2_); }
    if (go_)
    {
        // (sf510) Three places, all three asked at once; where what they say leads is asked one by one, for that is seldom.
        vec3 w_ = vec3(known(place(c0_, him_ * (0.5 / 3.0), z1_)), known(place(c0_, him_ * (1.5 / 3.0), z1_)), known(place(c0_, him_ * (2.5 / 3.0), z1_)));
        for (int i_ = 0; i_ < 3; i_++)
        {
            float v_ = i_ == 0 ? w_.x : i_ == 1 ? w_.y : w_.z;
            if (seen_(v_) && v_ > best_ && v_ < him_ * 0.97) { vec2 q_ = place(c0_, v_, z1_); if (z1_ > z2_) { if (abs(known(q_) - v_) <= SCAN_ALIKE * v_) { best_ = v_; at_ = q_; z2_ = z1_; } } }
        }
    }
    if (best_ <= 0.0) return false;
    float in0 = textureLod(TILES, (at_ - 2.0) * TEXEL.zw, 0.0).x, in1 = textureLod(TILES, (at_ + 2.0) * TEXEL.zw, 0.0).x;
    vec4 c = min(in0, in1) > 0.5 ? textureLod(PLATE, at_ * SIZE.zw, 0.0) : vec4(textureLod(LAST, at_ * SIZE.zw, 0.0).rgb, 1.0);
    if (c.a <= 0.9) return false;
    o = vec4(c.rgb / c.a, 1.0); o_z = depth_(z2_); return true;
}
#endif
#if VOTE
// (sf410) What is known by itself among guesses is an error of the way it came: it goes. It stood as flecks beside whoever is close by, in every made picture of a fast turn (film zr.man).
#define VOTED(p_) { float m = textureLod(PLATE, (p_) * SIZE.zw + SIZE.zw * vec2(2.5, 0.75), 0.0).a; m += textureLod(PLATE, (p_) * SIZE.zw + SIZE.zw * vec2(-2.5, -0.75), 0.0).a; m += textureLod(PLATE, (p_) * SIZE.zw + SIZE.zw * vec2(-0.75, 2.5), 0.0).a; m += textureLod(PLATE, (p_) * SIZE.zw + SIZE.zw * vec2(0.75, -2.5), 0.0).a; if (m < LEAST) c.a = 0.0; }
#else
#define VOTED(p_)
#endif
// Nobody sees the place now: it has changed as the ground beside them has (a sword left a dark blade in its own trail, everybody in a blow had a dark line round them, film zn.att0.2).
#if LIT && defined(BENCH)
#define LIT_ true
#elif LIT
#define LIT_ WHAT.y > 0.5
#endif
#if LIT
#define KNOWN(c_, z_) { bool lost = false; vec3 l = vec3(0.0); if (LIT_ && !LITTLE) l = light(gl_FragCoord.xy, TEXEL.zw, lost); if (!lost) { o = vec4(clamp(c_.rgb / c_.a + l, 0.0, 1.0), 1.0); o_z = depth_(z_); z_ = -2.0; } }
#else
#define KNOWN(c_, z_) { o = vec4(clamp(c_.rgb / c_.a, 0.0, 1.0), 1.0); o_z = depth_(z_); z_ = -2.0; }
#endif
void world_()
{
    vec2 fc = gl_FragCoord.xy, t = fma(fc, HERE.xy, HERE.zw); uvec4 g = theirs4(t * TEXEL.xy) & 1u;
    if ((g.x | g.y | g.z | g.w) == 0u) { o = vec4(textureLod(NOW, fc * SIZE.zw, 0.0).rgb, 1.0); o_z = depth_(textureLod(DEPTH, t * TEXEL.xy, 0.0).x); }        // nobody (most of a tile)
    else
    {
    float z = 0.0; { vec4 c; float sure_ = 0.0;      // z: the depth now; and afterwards -2: the last frames know this place. (A colour that is nothing until it is found would be four registers too many)
    if (max(NO_LAST, WHAT.w) < 0.5)
    {
        vec4 c0 = clip(fc); vec2 p = fc; float was = then_(p);
        if (was < 0.0) { p = fma(c0.xy / c0.w, vec2(0.5, -0.5), vec2(0.5)) * SIZE.xy; was = known(p); }
        if (was >= 0.0)
        {
            p = place(c0, was, z); float w1 = known(p);
            if (w1 >= 0.0)
            {
                if (abs(w1 - was) > ALIKE * was)
                {
                    // Another surface than the one asked with. Is that one where it leads?
                    p = place(c0, w1, z); float w2 = known(p);
                    if (abs(w2 - w1) > ALIKE * w1)
                    {
                        // Neither was where it would have been: the farther one stood behind the nearer one's edge there. What shows beside that edge is it.
                        was = min(was, w1); p = place(c0, was, z); float l = ALIKE * was;
                        vec4 a = abs(vec4(known(p + vec2(-3.0, 0.0)), known(p + vec2(3.0, 0.0)), known(p + vec2(0.0, -3.0)), known(p + vec2(0.0, 3.0))) - was);
                        p += a.x <= l ? vec2(-3.0, 0.0) : a.y <= l ? vec2(3.0, 0.0) : a.z <= l ? vec2(0.0, -3.0) : a.w <= l ? vec2(0.0, 3.0) : vec2(1e6, 0.0);
                    }
                }
                else p = place(c0, w1, z);
                if (inside(p))
                {
                    // (sf510) Which of the two pictures, and the remembered one's middle, at once.
                    vec2 h_ = p - 0.5, hb = floor(h_), f = h_ - hb, p_ = fma(-f, f, f), s = p_ * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s, t0 = hb * SIZE.zw, t12 = fma(fma(p_ * (0.4618 * 2.0), f - 0.5, f), SIZE.zw, t0 + HALF.zw);
                    float in0 = textureLod(TILES, (p - 2.0) * TEXEL.zw, 0.0).x, in1 = textureLod(TILES, (p + 2.0) * TEXEL.zw, 0.0).x; vec4 c0_ = textureLod(PLATE, t12, 0.0);
                    if (min(in0, in1) > 0.5)
                    {
                        if (c0_.a > 0.75)
                        {
                            vec2 t3 = fma(SIZE.zw, vec2(2.5), t0); t0 -= HALF.zw;
                            c = c0_ * (w12.x * w12.y); { vec4 c1_ = textureLod(PLATE, vec2(t12.x, t0.y), 0.0), c2_ = textureLod(PLATE, vec2(t0.x, t12.y), 0.0); sure_ = min(c1_.a, c2_.a); c += c1_ * (w12.x * w0.y); c += c2_ * (w0.x * w12.y); }
                            { vec4 c1_ = textureLod(PLATE, vec2(t3.x, t12.y), 0.0), c2_ = textureLod(PLATE, vec2(t12.x, t3.y), 0.0); sure_ = min(sure_, min(c1_.a, c2_.a)); c += c1_ * (w3.x * w12.y); c += c2_ * (w12.x * w3.y); } c = fma(c, vec4(s.x * s.y), c);
                            if (sure_ < 0.99) { VOTED(p) }
                            sure_ = c.a;
                        }
                    }
                    else { CUBIC(LAST, p) c.a = sure_ = 1.0; }
                }
            }
        }
    }
    else if (NO_LAST < 0.5)
    {
        // (sf413) The camera stands: it is where it was.
        if (textureLod(TILES, fc * TEXEL.zw, 0.0).x > 0.5)
        {
            z = textureLod(PLATE_Z, fc * SIZE.zw, 0.0).x;
            if (z >= 0.0)
            {
                bool known_ = (packHalf2x16(vec2(z, 0.0)) & 1u) == 0u;
                if (known_) { c = textureLod(PLATE, fc * SIZE.zw, 0.0); if (c.a > 0.9) { VOTED(fc) sure_ = c.a; } }
            }
        }
        else { z = textureLod(BEFORE, fma(fc, THERE.xy, THERE.zw) * TEXEL.xy, 0.0).x; c = vec4(textureLod(LAST, fc * SIZE.zw, 0.0).rgb, 1.0); sure_ = 1.0; }
    }
    if (sure_ > 0.9) KNOWN(c, z) }
#if SCAN && NEARER
    // The way back led to a surface, and one that is nearer lay on the same line: that one hides it.
    bool has_ = z < -1.5; if (has_ && WHAT.w > 0.5) return;
#if NEARER_ROUND
    if (has_) { vec4 n_ = textureGather(FOG_Z, gl_FragCoord.xy * TEXEL.zw, 1); if (max(max(n_.x, n_.y), max(n_.z, n_.w)) <= o_z * NEARER_BY) return; }
#endif
    float than_ = has_ ? o_z * NEARER_BY : 0.0; uvec2 k_ = uvec2(packHalf2x16(o.rg), packHalf2x16(vec2(o.b, o_z)));      // (two registers instead of five)
    if (has_) { fc = gl_FragCoord.xy; t = fma(fc, HERE.xy, HERE.zw); }
    else
#else
    if (z > -1.5)
#endif
    {
        fc = gl_FragCoord.xy; t = fma(fc, HERE.xy, HERE.zw); vec2 f = fract(t - 0.5); vec4 k = vec4(theirs4(t * TEXEL.xy) & 1u);
        if (mix(mix(k.w, k.z, f.x), mix(k.x, k.y, f.x), f.y) < TIGHT)
        {
            vec4 zz = textureGather(DEPTH, t * TEXEL.xy) * (1.0 - k);
#if SHIFT > 0
            // (sf390) Nobody has seen this place before: it has just come out from beside him, one frame alone, drawn out over a texel and a half each way, and something of his colour is in it. That stayed there when he had gone, as a line of one pixel all along where his outline
            // had been. So it is taken from a little farther out.
            vec2 d_ = vec2(k.y + k.z - k.x - k.w, k.x + k.y - k.z - k.w); float l_ = max(abs(d_.x), abs(d_.y));
            if (l_ > 0.0) fc -= d_ * (float(SHIFT) / l_);
#endif
            o = vec4(textureLod(NOW, fc * SIZE.zw, 0.0).rgb, 1.0); o_z = depth_(max(max(zz.x, zz.y), max(zz.z, zz.w)));
#if SCAN && NEARER
            return;
        }
    }
    if (along_(fc, t, than_)) return;
    if (has_) { vec2 b_ = unpackHalf2x16(k_.y); o = vec4(unpackHalf2x16(k_.x), b_.x, 1.0); o_z = b_.y; return; }
    {
        {
#else
        }
        else
        {
#if SCAN
            if (along_(fc, t, 0.0)) return;
#endif
#endif
            // Nobody has seen it, or nobody knows: the colour and the depth of the ground round here, smooth. (12-25) It was a piece of the picture beside them, mirrored in their outline, each pixel's own choice: shreds between people, a poster folded like a snowflake, and
            // where there was nothing to take the made picture showed the one who stands there. Against the next real frame (fill_truth.py, five recordings of fast turns): 21 steps of 255 off instead of 28, 5.8 % of it far off instead of 7.6.
#if SEEN
            vec4 s = vec4(0.0);
#ifdef BENCH
            s = textureLod(SHOWS, t * TEXEL.xy, 0.0);
#else
            if (HALF.x > 0.5) s = textureLod(SHOWS, t * TEXEL.xy, 0.0);
#endif
            if (s.a > 0.25) { vec4 zz = textureGather(SHOWS_Z, t * TEXEL.xy); o = vec4(s.rgb / s.a, 1.0); o_z = depth_(max(max(zz.x, zz.y), max(zz.z, zz.w))); }
            else
#endif
            {
#if NEXTTO
            // (sf470) What counts as theirs is two or three pixels wider than they are, and that much of the guess is seen round everybody, also round who stands: a pale line beside shoes on a dark stripe, dots along an outline (film zH.b3.turn). So close to where the picture
            // knows the ground a guess goes on with what is there; farther in it is the smooth one. Against the next real frame, eight recordings: nearer to it in all, places far off 4.4 -> 3.4 per cent, 11.8 -> 10.3, 5.3 -> 5.0.
            vec3 e_ = vec3(0.0); float n_ = 0.0, far_ = 0.0, d;
            if (BESIDE)
            {
#if LIT
                // (Most guesses lie deep inside of somebody, with nobody's ground near. people_light.glsl says for every cell of 8 x 8 whether it has any: ten pixels each way are asked for, five texels at the least size of the view.)
                uvec4 w_; if (textureLod(LIGHT, (fc + vec2(-6.0, -6.0)) * SIZE.zw, 0.0).a + textureLod(LIGHT, (fc + vec2(6.0, -6.0)) * SIZE.zw, 0.0).a + textureLod(LIGHT, (fc + vec2(-6.0, 6.0)) * SIZE.zw, 0.0).a + textureLod(LIGHT, (fc + vec2(6.0, 6.0)) * SIZE.zw, 0.0).a > 0.0)
#else
                uvec4 w_ = theirs4((t + vec2(-3.0, -3.0)) * TEXEL.xy) & theirs4((t + vec2(3.0, -3.0)) * TEXEL.xy) & theirs4((t + vec2(-3.0, 3.0)) * TEXEL.xy) & theirs4((t + vec2(3.0, 3.0)) * TEXEL.xy);
                w_ &= theirs4((t + vec2(-4.25, 0.0)) * TEXEL.xy) & theirs4((t + vec2(4.25, 0.0)) * TEXEL.xy) & theirs4((t + vec2(0.0, -4.25)) * TEXEL.xy) & theirs4((t + vec2(0.0, 4.25)) * TEXEL.xy);
                if ((w_.x & w_.y & w_.z & w_.w & 1u) == 0u)      // (most guesses lie deep inside of somebody, with nobody's ground near)
#endif
                {
                float before_ = textureLod(DEPTH, t * TEXEL.xy, 0.0).x * BEFORE_BY;
                w_ = theirs4(t * TEXEL.xy); bool out_ = (w_.x & w_.y & w_.z & w_.w & 1u) != 0u;      // (sf479) deep in: the widest ring first, and where that has nothing there is nothing; eight looks instead of twenty-four for most
#if RINGS == 2
                for (int r_ = 0; r_ < 2; r_++)
                {
                    float s_ = r_ == (out_ ? 1 : 0) ? RING_1 : RING_2; vec4 a_ = vec4(0.0);
#else
                for (int r_ = 0; r_ < 3; r_++)
                {
                    float s_ = r_ == (out_ ? 1 : 0) ? 1.5 : r_ == (out_ ? 2 : 1) ? 2.75 : 4.25; vec4 a_ = vec4(0.0);
#endif
                    // (sf510) The eight looks two at a time, one across from the other: whose they are and how far away, then the colours; one after another each waited for the one before.
                    for (int h_ = 0; h_ < 4; h_++)
                    {
                        vec2 q0_ = (h_ == 0 ? vec2(-0.7071, -0.7071) : h_ == 1 ? vec2(-1.0, 0.0) : h_ == 2 ? vec2(-0.7071, 0.7071) : vec2(0.0, -1.0)) * s_;
                        uvec4 w0_ = theirs4((t + q0_) * TEXEL.xy), w1_ = theirs4((t - q0_) * TEXEL.xy); vec2 z_ = vec2(textureLod(DEPTH, (t + q0_) * TEXEL.xy, 0.0).x, textureLod(DEPTH, (t - q0_) * TEXEL.xy, 0.0).x);
                        w0_.xy = uvec2(w0_.x | w0_.y | w0_.z | w0_.w, w1_.x | w1_.y | w1_.z | w1_.w) & 1u; q0_ /= HERE.xy;
                        z_ = vec2(equal(w0_.xy, uvec2(0u))) * vec2(inside(fc + q0_), inside(fc - q0_)) * step(z_, vec2(before_));       // (what stands before him is not behind him: flowers at the camera left a pink smear on his legs, film zR.turn3)
                        if (z_.x + z_.y > 0.0) { vec3 c0_ = textureLod(NOW, (fc + q0_) * SIZE.zw, 0.0).rgb, c1_ = textureLod(NOW, (fc - q0_) * SIZE.zw, 0.0).rgb; a_ += vec4(c0_, 1.0) * z_.x; a_ += vec4(c1_, 1.0) * z_.y; }
                    }
                    if (a_.a > 0.0) { e_ = a_.rgb; n_ = a_.a; far_ = s_; }
                    if ((a_.a > 0.0) != (out_ && r_ == 0)) break;
                }
                }
            }
            vec4 c = ground(fc, TEXEL.zw, d);
                if (n_ > 0.0) { float m_ = clamp((5.5 - far_) * (1.0 / NEXTTO_OVER), 0.0, 1.0); c.rgb = c.a > 1e-6 ? mix(c.rgb, e_ / n_, m_) : e_ / n_; c.a = max(c.a, 1e-3); }
#endif
            if (c.a > 1e-6) { o = vec4(c.rgb, 1.0) * (1.0 / 3.0); o_z = guess_(d); }
            else { o = vec4(0.0); o_z = -1.0; }
            }
        }
    }
    }
}
// (sf516) Somebody who fades is seen in the picture as a part of himself and a part of what is behind him, and people_over.glsl takes this ground off him and puts him over what is behind him where he is drawn. Where somebody else stands behind him it was not the ground that showed through: too much was taken off, and he was a dark blot with a torn outline before that
// one in every real picture, and in no made one (the school, the camera standing, film n48.pe.now.2: 93/60/36 instead of 119/91/69). fade_even.glsl knows what shows through him; the last bit but one of the depth says it is not the ground.
void main()
{
    world_();
#ifndef OTHERS
#define OTHERS 1
#endif
#if SEEN && OTHERS
#ifndef BENCH
    if (HALF.x > 0.5)
#endif
    if (o_z > 0.0)
    {
        float a_ = textureLod(SHOWS, fma(gl_FragCoord.xy, HERE.xy, HERE.zw) * TEXEL.xy, 0.0).a;
        if (a_ > 0.003 && a_ < 0.25) o_z = unpackHalf2x16(packHalf2x16(vec2(o_z)) | 2u).x;
    }
#endif
}
