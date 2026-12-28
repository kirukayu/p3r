#version 450 core
#define PLATE 1
#define STRICT 1
// fga_mark.glsl, and what fga_cells' first step used to work out anew for every cell, here once a texel: its surface's way to the made picture, into a target of the cells' own format (the motion's other one, idle until the next frame's first pass).
// x = 64: the world right beside somebody who goes another way: the second step asks the plate. (Something nearer within reach of a texel, which sent its cell to the second step too, is no question any more: ahead of time there is no other picture to take it from,
// and the second step came to this same way.)
layout (binding = 0) uniform sampler2D MOTION;   // pass 1's
layout (binding = 1) uniform sampler2D DEPTH;    // the nearest depth around a texel; its last bit: it moves by itself
#ifdef PLATE
layout (binding = 3) uniform sampler2D TILES;    // the tiles of 32 x 32 output pixels with somebody in them; point
#endif
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
#ifdef PLATE
// Whether any of the four depths round a place moves by itself. The same target seen as whole numbers: their last bits as they are, not four numbers turned back into halves.
layout (binding = 7) uniform usampler2D RAW;     // DEPTH, R16_Uint; point
uint lives(vec2 at) { uvec4 a = textureGather(RAW, at); return (a.x | a.y | a.z | a.w) & 1u; }
#endif
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // xy: the output, zw: 1 over it
    vec4 VIEW_;     // xy: the view in texels, zw: 1 over it
    vec4 TEXEL;     // xy: 1 / the input-sized targets' size; zw: the jitter, in texels
    vec4 STEP;      // x: how far what moves by itself goes on, in ways of its last frame; y: how far apart two motions may lie, output pixels
    vec4 BACK[4];   // this picture's clip space to the last one's (columns: the view buffer's 122 to 125)
    vec4 AHEAD[4];  // this picture's clip space to the made one's (columns)
    vec4 SCALE;     // xy: pixels of the made picture to the cells' texture coordinates; zw: a way in NDC to one in output pixels
    vec4 REST;      // xy: the last cell's middle in texture coordinates; zw: half a cell back
    vec4 TILE_;     // xy: a texel of the view to the tiles' texture coordinates
    vec4 L0;        // x: 0.004; zw: half of 1 / the output's size
    vec4 L1;        // xy: 2.5 / the output's size
};
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

layout (location = 0) out vec2 o;
#define APART 0.5
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
#ifdef PLATE
bool leaves(vec2 t)
{
    vec2 a = (t - 0.5) * TEXEL.xy, b = (t + 0.5) * TEXEL.xy;
    if ((lives(a) | lives(b)) == 0u) return false;
    vec2 m = textureLod(MOTION, t * TEXEL.xy, 0.0).xy; vec4 x0 = textureGather(MOTION, a, 0), x1 = textureGather(MOTION, b, 0), y0 = textureGather(MOTION, a, 1), y1 = textureGather(MOTION, b, 1);
    return max(most(max(abs(x0 - m.x), abs(x1 - m.x))) * SIZE.x, most(max(abs(y0 - m.y), abs(y1 - m.y))) * SIZE.y) > 2.0 * APART;
}
#endif
vec2 way_from(vec2 n, float z, vec2 m, bool ours)
{
    vec3 to = fma(AHEAD[0].xyw, vec3(n.x), fma(AHEAD[1].xyw, vec3(n.y), fma(AHEAD[2].xyw, vec3(z), AHEAD[3].xyw)));
    vec2 way = to.xy / to.z - n;
    if (ours)
    {
        vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
        vec2 own = m - (n - p.xy / p.z);
        if (max(abs(own.x), abs(own.y)) > 0.0012) way = fma(own, STEP.xx, way);
    }
    return way;
}
void main()
{
    vec2 fc = gl_FragCoord.xy, u = fc * TEXEL.xy, lit = fc - TEXEL.zw;
    float z = textureLod(DEPTH, u, 0.0).x;
    vec2 m = textureLod(MOTION, u, 0.0).xy;
#ifdef PLATE
    float in_ = textureLod(TILES, lit * TILE_.xy, 0.0).x;
#endif
#ifdef STRICT
    vec2 n = fma(u / TEXEL.xy * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));      // (as the cells' pass did: a texel in eight comes out one bit in 24 off its place)
#else
    vec2 n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
#endif
    uint d = packHalf2x16(vec2(z, z)) & 0xffffu;
    bool ours = (d & 1u) != 0u;
    vec2 m_ = m;
    if (ours) m_ = vec2(unlog(m.x), unlog(m.y));
    vec2 at_ = way_from(fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0)), z, m_, ours);      // where the mark goes: from the old mark pass's own place, to the bit
    vec2 way = way_from(n, z, m_, ours);
    vec2 cell = floor(fma(at_ * vec2(0.5, -0.5), VIEW_.xy, lit)), k = fc - 0.5 - cell;
    if (abs(k.x) < 256.0 && abs(k.y) < 128.0) imageAtomicMax(MID, ivec2(cell), (d << 18) | 0x20000u | uint(fma(k.x, 256.0, k.y + 65664.0)));
#ifdef PLATE
    if (!ours && in_ > 0.5) { if (leaves(fc)) way.x = 64.0; }
#endif
    o = way;
}
