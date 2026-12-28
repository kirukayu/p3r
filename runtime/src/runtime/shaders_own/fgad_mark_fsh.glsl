#version 450 core
#define DRAWN 1
// A picture ahead of time (sf275), pass "mark" (input resolution, no colour target): the game's newest picture is on its way to the screen and the next frame has begun, so its camera is known. Every texel of the picture marks the cell where its
// surface is once the camera has gone part of the way there; the nearest wins. What moves by itself goes on as it went.
//   a mark: 14 bits depth (a half float's), 1: always set, the way from the cell to the texel, x + 256 (9 bits) and y + 128 (8)
layout (binding = 0) uniform sampler2D MOTION;   // pass 1's
layout (binding = 1) uniform sampler2D DEPTH;    // the nearest depth around a texel; its last bit: it moves by itself
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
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
#if defined(LATE) || defined(BODY)
    vec4 LAST_;     // the last picture's view in texels, its jitter
    vec4 MAP_;      // xy: a pixel of the output to the tile maps' texture coordinates; zw: a texel of the view to the velocity's
    vec4 PACE_;     // xy: a texel of the view to late_body.glsl's texture coordinates (STEP.z: how much of the body's mean way they go on by)
#ifdef WAS
    vec4 ON[4];     // the last picture's clip space to this one's (columns)
    vec4 WAS_BACK[4]; // ... and to that of the one before it
#endif
#endif
};
#if defined(LATE) || defined(BODY)
#define FAR 0.75        // NDC a frame, 480 pixels across, 270 down: whoever is that far from where they were has been put there (sf353): nobody is shown half way to it
#endif
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

#ifdef BODY
layout (binding = 2) uniform sampler2D WHOLE;    // the mean way of whoever is there (late_body.glsl); bilinear
#endif
void main()
{
    vec2 fc = gl_FragCoord.xy, n = fma(fc * VIEW_.zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    float z = textureLod(DEPTH, fc * TEXEL.xy, 0.0).x;
    vec2 m = textureLod(MOTION, fc * TEXEL.xy, 0.0).xy;
    vec4 to = fma(AHEAD[0], vec4(n.x), fma(AHEAD[1], vec4(n.y), fma(AHEAD[2], vec4(z), AHEAD[3])));
    vec2 way = to.xy / to.w - n;
    uint d = packHalf2x16(vec2(z, 0.0));
#ifdef DRAWN
    if ((d & 3u) == 3u) discard;        // (sf368) they are drawn over it once more (../people)
#endif
    if ((d & 1u) != 0u)
    {
        vec3 p = fma(BACK[0].xyw, vec3(n.x), fma(BACK[1].xyw, vec3(n.y), fma(BACK[2].xyw, vec3(z), BACK[3].xyw)));
        vec2 own = vec2(unlog(m.x), unlog(m.y)) - (n - p.xy / p.z);
#ifdef BODY
        float far_ = max(abs(own.x), abs(own.y)); if (far_ > 0.0012 && far_ < FAR) way = fma(own, STEP.xx, way);
        if (STEP.z != 0.0) { vec4 b = textureLod(WHOLE, fc * PACE_.xy, 0.0); way = fma(b.xy, vec2(STEP.z / max(b.w, 1e-3)), way); }
#else
        if (max(abs(own.x), abs(own.y)) > 0.0012) way = fma(own, STEP.xx, way);
#endif
    }
    vec2 cell = floor(fma(way * vec2(0.5, -0.5), VIEW_.xy, fc - TEXEL.zw)), k = fc - 0.5 - cell;
    if (abs(k.x) < 256.0 && abs(k.y) < 128.0) imageAtomicMax(MID, ivec2(cell), (d << 18) | 0x20000u | uint(fma(k.x, 256.0, k.y + 65664.0)));
}
