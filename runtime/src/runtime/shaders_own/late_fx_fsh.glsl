#version 450 core
// People between two poses (sf352), pass "fx" (a pixel a tile of 32 x 32 output pixels): how much of the tile has changed since the last picture without having moved: a shadow that goes with somebody's feet, a flame, a flash. Sixteen places in four rows.
// The upscaler's two histories are asked, not the pictures: those are sharpened, and every edge would count.
layout (binding = 0) uniform sampler2D NEWER;    // the upscaler's history of the newest picture; bilinear
layout (binding = 1) uniform sampler2D OLDER;    // ... of the one before
layout (binding = 2) uniform sampler2D MOTION;   // pass 1's; the last bit of its y: both pictures show the place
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

layout (location = 0) out vec4 o;
#define PLAIN 0.06
#ifndef ROUND
#define ROUND 0.75      // output pixels
#endif
void main()
{
    vec2 c = (gl_FragCoord.xy - 0.5) * 32.0 + 4.5; float n = 0.0;
    for (int i = 0; i < 16; i++)
    {
        vec2 u = (c + vec2(float(i & 3), float(i >> 2)) * 8.0) * SIZE.zw, m = textureLod(MOTION, min(fma(u, VIEW_.xy, TEXEL.zw), VIEW_.xy - 0.5) * TEXEL.xy, 0.0).xy;
        vec2 v = fma(m, vec2(-0.5, 0.5), u); vec3 now = textureLod(NEWER, u, 0.0).rgb, d;
        if (ROUND > 0.0)
        {
            // (sf359) While the camera moves a place falls between other pixels than before, and every edge of a floor's pattern counted as a change: half the screen was drawn once more for nothing. A change lies outside what the last picture shows around the place.
            vec2 e = SIZE.zw * ROUND; vec3 a = textureLod(OLDER, v + e, 0.0).rgb, b = textureLod(OLDER, v - e, 0.0).rgb, c_ = textureLod(OLDER, v + vec2(e.x, -e.y), 0.0).rgb, f = textureLod(OLDER, v + vec2(-e.x, e.y), 0.0).rgb;
            d = max(now - max(max(a, b), max(c_, f)), min(min(a, b), min(c_, f)) - now);
        }
        else d = abs(now - textureLod(OLDER, v, 0.0).rgb);
        n += (packHalf2x16(vec2(m.y, 0.0)) & 1u) != 0u && max(abs(m.x), abs(m.y)) < 4.0 && max(max(d.r, d.g), d.b) > PLAIN ? 1.0 : 0.0;
    }
    o = vec4(n * (1.0 / 16.0));
}
