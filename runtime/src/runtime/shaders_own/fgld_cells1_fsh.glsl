#version 450 core
#define REDUCE 1
#define PLATE 1
#define DRAWN 1
#define STEP_ 1
// fga_cells.glsl's first step: which mark counts here (small cracks close), and that one's way, which fga_mark_lean.glsl has left behind for its texel. What it is not for is left out, for the second step (fga_cells2p, the module as it was).
// A crack takes a neighbour's mark, which leads from here to the texel beside that one's: there all is asked as it was. What has a mark is done here, stained by something nearer or not: with no other picture to take it from the second step gave it the same way.
layout (binding = 0) uniform usampler2D MID;
layout (binding = 1) uniform sampler2D MOTION;
layout (binding = 2) uniform sampler2D DEPTH;
layout (binding = 3) uniform sampler2D NEAREST;  // DEPTH through a sampler that takes the maximum
#ifdef PLATE
layout (binding = 5) uniform sampler2D TILES;    // point
#endif
layout (binding = 6) uniform sampler2D WAY;      // fga_mark_lean's; point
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
    vec4 PULL0;     // (sf519) the rim that gives way (../../../framegen/people/people_out.glsl)
    vec4 PULL1;
    vec4 PULL2;
    vec4 LOOKED;    // cells farther out than that nobody looks at then: left, top, right, bottom
};
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

layout (location = 0) out vec2 o;
#define STAIN 1.08
#define APART 0.5
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
#ifdef PLATE
#define FRONT 0.94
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
// The way of the surface at texture coordinate u, from the newest picture to the made one.
vec2 way_at(vec2 u)
{
    float z = textureLod(DEPTH, u, 0.0).x; vec2 m = textureLod(MOTION, u, 0.0).xy, n = fma(u / TEXEL.xy * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec4 to = fma(AHEAD[0], vec4(n.x), fma(AHEAD[1], vec4(n.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
    vec2 way = to.xy / to.w - n;
    if ((packHalf2x16(vec2(z, 0.0)) & 1u) != 0u)
    {
        vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
        vec2 own = vec2(unlog(m.x), unlog(m.y)) - (n - p.xy / p.z);
        if (max(abs(own.x), abs(own.y)) > 0.0012) way = fma(own, STEP.xx, way);
    }
    return way;
}
void main()
{
    vec2 fc = gl_FragCoord.xy, at = fc * TEXEL.xy;
    uvec4 a = textureGather(MID, at + REST.zw), b = textureGather(MID, at - REST.zw);
    uint e = a.y, nearer = e + (16u << 18);
    if (max(max(a.w, b.y), max(max(a.x, b.z), max(a.z, b.x))) >= nearer)
    {
        uint n = max(max(min(a.x, b.z), min(a.z, b.x)), min(a.w, b.y));
        if (n < nearer)
        {
            uint n0 = textureLod(MID, fma(TEXEL.xy, vec2(1.0, -1.0), at), 0.0).x, n1 = textureLod(MID, fma(TEXEL.xy, vec2(-1.0, 1.0), at), 0.0).x;
            n = n0 < n1 ? n0 : n1;
        }
        // (sf502) A crack only where the neighbour's surface goes on: where its mark leads from here something clearly farther is seen, that is a gap between two bars of a sign, two legs of a chair. It took the way of the world in the gap, to a place the sign itself hid: white dashes in every made picture of a turn (film n37.r4.24000).
        if (n >= nearer && textureLod(DEPTH, (fc + (vec2(bitfieldExtract(n, 8, 9), bitfieldExtract(n, 0, 8)) - vec2(256.0, 128.0))) * TEXEL.xy, 0.0).x >= unpackHalf2x16(n >> 18).x * 0.9) e = n;
    }
    if (e == 0u) discard;
    vec2 u = (fc + (vec2(bitfieldExtract(e, 8, 9), bitfieldExtract(e, 0, 8)) - vec2(256.0, 128.0))) * TEXEL.xy, w = textureLod(WAY, u, 0.0).xy;
    if (e != a.y)
    {
        w = way_at(u);
#ifdef PLATE
        if ((e & 0x40000u) == 0u && textureLod(TILES, (u / TEXEL.xy - TEXEL.zw) * TILE_.xy, 0.0).x > 0.5 && leaves(u / TEXEL.xy)) w.x = 64.0;
#endif
        // Out of the view: the second step reads at its edge.
        if (any(lessThan(u, vec2(0.0))) || any(greaterThan(u / TEXEL.xy, VIEW_.xy))) { if (max(textureLod(NEAREST, u + REST.zw, 0.0).x, textureLod(NEAREST, u - REST.zw, 0.0).x) > unpackHalf2x16(e >> 18).x * STAIN) w.x = 64.0; }
    }
    if (w.x >= 32.0) discard;
    o = w;
}
