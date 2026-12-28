#version 450 core
// (plate.glsl with its numbers in the uniform block, one number for the depth, and no way out of main but its end)
// The world behind people (README.md), output resolution, in the tiles that somebody is in: what the picture last showed of the world where somebody stands in front of it now, moved on with the camera from frame to frame. Whatever of it comes out again has a past:
// the upscaler goes on from it (../fast/pass1.glsl, pass2_calm.glsl, PLATE) and a made picture shows it (../../framegen/ahead, PLATE).
//
//   where people are, and a texel or two round them:   the last frame's, from the place the camera's way leads to, at the depth remembered with it
//   the rest of the tile:                              this frame's picture and depth
// Alpha: 1: known; 1/3: a guess, grown inwards from what is known round it, a few pixels a frame (a made picture takes it, the upscaler does not); 0, with black: nothing yet. The colour is times alpha, so a bilinear read over its alpha is the mean of what there is.
layout (binding = 0) uniform usampler2D MOTION;  // pass 1's, seen as whole numbers (R16G16_Uint); the last bit of x: somebody is within a texel; point
layout (binding = 1) uniform sampler2D DEPTH;    // pass 1's nearest depth around a texel; point
layout (binding = 2) uniform sampler2D BEFORE;   // the last frame's; point
layout (binding = 3) uniform sampler2D NOW;      // this frame's picture, as the history has it
layout (binding = 4) uniform sampler2D LAST;     // the last frame's; bilinear
layout (binding = 5) uniform sampler2D PLATE;    // the last frame's of these, the colour; bilinear
layout (binding = 6) uniform sampler2D PLATE_Z;  // and the depth; point
layout (binding = 7) uniform sampler2D TILES;    // the tiles they are in; point
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // the output; 1 / it
    vec4 HERE;      // xy: texels of the view to a pixel of the output; zw: the jitter, texels
    vec4 THERE;     // the last frame's
    vec4 TEXEL;     // xy: 1 / the size of the depths' textures; zw: 1 / the size of the tiles' texture in pixels
    vec4 BACK[4];   // this frame's clip space to the last one's (the view buffer's 122 to 125)
    vec4 WHAT;      // x: 1: there is no last frame
    vec4 HALF;      // zw: half of 1 / the output's size
};
uint lives(vec4 a) { return (packHalf2x16(a.xy) | packHalf2x16(a.zw)) & 0x10001u; }     // of four depths: does any move by itself?

layout (location = 0) out vec4 o;   // the world's colour, and whether it is known
layout (location = 1) out float o_z; // its depth in this frame, its last bit: a guess; -1: nobody has seen it
#ifndef PART
#define PART 1.0        // the output's pixels to one of these (2.0: half the size)
#endif
// Catmull-Rom in five reads (../fast/pass2_calm.glsl)
#define CUBIC(T, hp_) { \
    vec2 h_ = (hp_) - 0.5, hb = floor(h_), f = h_ - hb, p_ = fma(-f, f, f), s = p_ * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s; \
    vec2 t0 = hb * SIZE.zw, t12 = fma(fma(p_ * (0.4618 * 2.0), f - 0.5, f), SIZE.zw, t0 + HALF.zw), t3 = fma(SIZE.zw, vec2(2.5), t0); \
    t0 -= HALF.zw; \
    vec4 c0_ = textureLod(T, t12, 0.0), c1_ = textureLod(T, vec2(t12.x, t0.y), 0.0), c2_ = textureLod(T, vec2(t0.x, t12.y), 0.0), c3_ = textureLod(T, vec2(t3.x, t12.y), 0.0), c4_ = textureLod(T, vec2(t12.x, t3.y), 0.0); \
    c = c0_ * (w12.x * w12.y) + c1_ * (w12.x * w0.y) + c2_ * (w0.x * w12.y) + c3_ * (w3.x * w12.y) + c4_ * (w12.x * w3.y); c = fma(c, vec4(s.x * s.y), c); }
float depth_(float z) { return unpackHalf2x16(packHalf2x16(vec2(z, z)) & ~1u).x; }
float guess_(float z) { return unpackHalf2x16(packHalf2x16(vec2(z, z)) | 1u).x; }
#ifndef GROW
#define GROW 6.0        // pixels a frame
#endif
bool inside(vec2 p) { return min(min(p.x, p.y), min(SIZE.x - p.x, SIZE.y - p.y)) > 0.5; }
// The world's depth at a place of the last picture; -1: nobody knows it. (Reads that do not need each other stand next to each other, all of them asked for whichever counts: the GPU sends them off together and waits once.)
float then_(vec2 p)
{
    float in_ = textureLod(TILES, p * TEXEL.zw, 0.0).x, a = textureLod(PLATE_Z, p * SIZE.zw, 0.0).x, b = textureLod(BEFORE, fma(p, THERE.xy, THERE.zw) * TEXEL.xy, 0.0).x;
    return in_ > 0.5 ? a : b;
}
vec2 place(vec4 c0, vec4 k, float was, out float z)      // where what had that depth then was, and its depth now
{
    z = max((was * c0.w - c0.z) / (k.z - was * k.w), 0.0); vec4 q = fma(k, vec4(z), c0); return fma(q.xy / q.w, vec2(0.5, -0.5), vec2(0.5)) * SIZE.xy;
}
void main()
{
    vec2 fc = gl_FragCoord.xy, t = fma(fc, HERE.xy, HERE.zw) * TEXEL.xy;
    uvec4 g = textureGather(MOTION, t, 0);
    if (((g.x | g.y | g.z | g.w) & 1u) == 0u) { o = vec4(textureLod(NOW, fc * SIZE.zw, 0.0).rgb, 1.0); o_z = depth_(textureLod(DEPTH, t, 0.0).x); }
    else if (WHAT.x > 0.5) { o = vec4(0.0); o_z = -1.0; }        // nobody knows. (Said where it is so: as what everything starts with it held registers all the way)
    else
    {
    vec2 n = fma(fc * SIZE.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)), p = fc;
    vec4 c0 = fma(BACK[0], vec4(n.x), fma(BACK[1], vec4(n.y), BACK[3]));
    // What lay here in the last picture says how far it was from there, that where to look: twice over. Where nobody knows that: from what is far away.
    float was = then_(p), z = 0.0;
    if (was < 0.0) { p = fma(c0.xy / c0.w, vec2(0.5, -0.5), vec2(0.5)) * SIZE.xy; was = inside(p) ? then_(p) : -1.0; }
    if (was >= 0.0)
    {
        p = place(c0, BACK[2], was, z); was = inside(p) ? then_(p) : -1.0;
        if (was >= 0.0)
        {
            p = place(c0, BACK[2], was, z);
            if (inside(p))
            {
                // In a tile the world has it all, people left out (what a cubic read there takes is in it: people are never that near to a tile's edge that has them); elsewhere it is the picture.
                vec4 c; float in0 = textureLod(TILES, (p - 2.0) * TEXEL.zw, 0.0).x, in1 = textureLod(TILES, (p + 2.0) * TEXEL.zw, 0.0).x;
                if (min(in0, in1) > 0.5) CUBIC(PLATE, p)
                else { CUBIC(LAST, p) c.a = 1.0; }
                if (c.a > 0.2) { bool sure = c.a > 0.9; float a = sure ? 1.0 : 1.0 / 3.0; o = vec4(clamp(c.rgb / c.a, 0.0, 1.0) * a, a); if (sure) o_z = depth_(z); else o_z = guess_(z); z = -1.0; }        // z below 0: found
            }
        }
    }
    if (z >= 0.0)
    {
    // Nobody has seen it: from what there is round its place in the last picture, a little farther in each frame. (min(many, 0.0) is nothing, for many is never below 0, but the compiler does not know that and begins no turn before the last is done: it all
    // stays within 32 registers, which every pixel of the pass would pay for.)
    // (Its place is taken as if it were far away, and worked out anew: what is kept through all that stands above costs registers there.)
    n = fma(gl_FragCoord.xy * SIZE.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)); vec4 f = fma(BACK[0], vec4(n.x), fma(BACK[1], vec4(n.y), BACK[3]));
    p = clamp(fma(f.xy / f.w, vec2(0.5, -0.5), vec2(0.5)) * SIZE.xy, vec2(GROW + 0.5), SIZE.xy - GROW - 0.5);
    float many = 0.0; was = 0.0;
    for (int i = 0; i < 4; i++)
    {
        float s = float(i & 1) * (2.0 * GROW) - GROW + min(many, 0.0), a = then_(p + (i < 2 ? vec2(s, 0.0) : vec2(0.0, s))), w = step(0.0, a);
        many += w; was = fma(a, w, was);
    }
    if (many < 0.5) { o = vec4(0.0); o_z = -1.0; }
    else
    {
    n = fma((gl_FragCoord.xy + min(many, 0.0)) * SIZE.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));             // c0 once more: kept through the turns above it was eight registers
    p = clamp(place(fma(BACK[0], vec4(n.x), fma(BACK[1], vec4(n.y), BACK[3])), BACK[2], was / many, z), vec2(GROW + 0.5), SIZE.xy - GROW - 0.5);
    vec4 m = vec4(0.0);
    for (int i = 0; i < 4; i++)
    {
        float s = float(i & 1) * (2.0 * GROW) - GROW + min(m.a, 0.0); vec2 q = p + (i < 2 ? vec2(s, 0.0) : vec2(0.0, s)); float in_ = textureLod(TILES, q * TEXEL.zw, 0.0).x; vec4 a = textureLod(PLATE, q * SIZE.zw, 0.0); vec3 b = textureLod(LAST, q * SIZE.zw, 0.0).rgb;
        m += in_ > 0.5 ? a : vec4(b, 1.0);
    }
    if (m.a > 0.2) { o = vec4(m.rgb / m.a * (1.0 / 3.0), 1.0 / 3.0); o_z = guess_(z); }
    else { o = vec4(0.0); o_z = -1.0; }
    }
    }
    }
}
