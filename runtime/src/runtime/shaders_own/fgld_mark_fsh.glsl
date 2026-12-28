#version 450 core
#define PLATE 1
#define DRAWN 1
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
// (sf497) whoever is drawn over the picture once more as well (../../../framegen/people): the line where they had stood (sf391) was still there in this form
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
    vec4 PULL0;     // (sf519) the rim that gives way (../../../framegen/people/people_out.glsl)
    vec4 PULL1;
    vec4 PULL2;
    vec4 LOOKED;    // cells farther out than that nobody looks at then: left, top, right, bottom
};
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

layout (location = 0) out vec2 o;
#define APART 0.5
#define FRONT 0.94
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
#ifdef PLATE
bool leaves(vec2 t)
{
    vec2 a = (t - 0.5) * TEXEL.xy, b = (t + 0.5) * TEXEL.xy, c_ = fma(t, TEXEL.xy, vec2(TEXEL.x, -TEXEL.y)), e_ = fma(t, TEXEL.xy, vec2(-TEXEL.x, TEXEL.y));
    // (sf496) The two corners the gathers leave out: pass 1 widens whoever moves by the same seven texels, and beside an edge that runs down to the right the reach was too short: a line of a sign's outline stood where the sign had been, in every made picture of a turn (film n34.r4.24000).
    // (sf359) Nor somebody who is clearly behind this place, seen past its edge: a petal, a door frame in front of them. Nothing of them lies over it, and the plate has only what the thing in front hides now. (Halves as whole numbers grow as they do.)
    // (sf391) Whoever is drawn over the picture once more as well. They were left out (sf368: a texel beside them nothing of them is in the picture, bleed.py): true of the cell's own place, but the pixels between that cell and the next one, which comes from the plate, take its way and lie
    // up to a cell nearer to them: a line one pixel wide in the colour of their hair and skin, all along where they had stood a frame ago, in every made picture of a turn (film zj.man).
    uvec4 a_ = textureGather(RAW, a), b_ = textureGather(RAW, b); uvec2 k_ = uvec2(textureLod(RAW, c_, 0.0).x, textureLod(RAW, e_, 0.0).x); uint n_ = 0u;
#define LIVE(v) n_ = max(n_, v & (0u - (v & 1u)));
    LIVE(a_.x) LIVE(a_.y) LIVE(a_.z) LIVE(a_.w) LIVE(b_.x) LIVE(b_.y) LIVE(b_.z) LIVE(b_.w) LIVE(k_.x) LIVE(k_.y)
    if (n_ == 0u) return false;
    vec2 d_ = unpackHalf2x16(n_ | (a_.y << 16));
    if (d_.x < d_.y * FRONT) return false;
    // (sf512) Seven reads at once, then one after the other: the farthest any of them goes another way.
    vec4 x0 = textureGather(MOTION, a, 0), x1 = textureGather(MOTION, b, 0), y0 = textureGather(MOTION, a, 1), y1 = textureGather(MOTION, b, 1); vec4 f_ = vec4(textureLod(MOTION, c_, 0.0).xy, textureLod(MOTION, e_, 0.0).xy); vec2 m = vec2(x0.y, y0.y), far_ = vec2(0.0);      // (the first of the seven is one of the gathers' own)
#define APART_(v, w) far_ = max(far_, abs(vec2(v, w) - m));
    APART_(x0.x, y0.x) APART_(x0.z, y0.z) APART_(x0.w, y0.w) APART_(x1.x, y1.x) APART_(x1.y, y1.y) APART_(x1.z, y1.z) APART_(x1.w, y1.w) APART_(f_.x, f_.y) APART_(f_.z, f_.w)
    return max(far_.x * SIZE.x, far_.y * SIZE.y) > 2.0 * APART;
}
#endif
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
    vec3 to = fma(AHEAD[0].xyw, vec3(n.x), fma(AHEAD[1].xyw, vec3(n.y), fma(AHEAD[2].xyw, vec3(z), AHEAD[3].xyw)));
    vec2 way = to.xy / to.z - n;
    uint d = packHalf2x16(vec2(z, z)) & 0xffffu;
    bool ours = (d & 1u) != 0u;
    if (ours)
    {
        vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
        vec2 own = vec2(unlog(m.x), unlog(m.y)) - (n - p.xy / p.z);
        if (max(abs(own.x), abs(own.y)) > 0.0012) way = fma(own, STEP.xx, way);
    }
    vec2 cell = floor(fma(way * vec2(0.5, -0.5), VIEW_.xy, lit)), k = fc - 0.5 - cell;
#ifdef DRAWN
    if ((d & 3u) != 3u)     // they leave no marks
#endif
    if (abs(k.x) < 256.0 && abs(k.y) < 128.0) imageAtomicMax(MID, ivec2(cell), (d << 18) | 0x20000u | uint(fma(k.x, 256.0, k.y + 65664.0)));
#ifdef PLATE
    if (!ours && in_ > 0.5) { if (leaves(fc)) way.x = 64.0; }
#endif
    o = way;
}
