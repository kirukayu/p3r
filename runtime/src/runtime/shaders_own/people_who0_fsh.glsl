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
