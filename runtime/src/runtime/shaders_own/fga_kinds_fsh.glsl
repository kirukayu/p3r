#version 450 core
// A picture ahead of time, pass "kinds" (sf361; a pixel a tile of 32 x 32 output pixels), behind "even": the tiles all of whose cells go the way of their neighbours. There the last pass is one place read sharply, and a short module does it (fga_out.glsl ONE_WAY); the long one,
// with thirty registers for the four ways of an edge, is for the other tiles alone. Two maps, for the two draws (late_vsh.glsl).
layout (binding = 0) uniform sampler2D EVEN;     // through a sampler that takes the smallest of the four around a place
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

layout (location = 0) out float o_plain;
layout (location = 1) out float o_rest;
void main()
{
    // The cells that fga_out.glsl asks for the tile's pixels, two by two; one more at the end at most.
    vec2 t = (gl_FragCoord.xy - 0.5) * 32.0, r = VIEW_.xy * SIZE.zw, a = max(floor(fma(t + 0.5, r, vec2(-0.5))), vec2(0.0)), b = floor(fma(min(t + 32.0, SIZE.xy) - 0.5, r, vec2(-0.5)));
    float least = 1.0;
    for (float y = a.y; y <= b.y; y += 2.0)
        for (float x = a.x; x <= b.x; x += 2.0) least = min(least, textureLod(EVEN, (vec2(x, y) + 1.0) * TEXEL.xy, 0.0).x);
    o_plain = least > 0.5 ? 1.0 : 0.0; o_rest = 1.0 - o_plain;
}
