#version 450 core
// fga_even.glsl with the four cells' largest and smallest from two reads (samplers that take the maximum and the minimum of a bilinear read's four texels) instead of two gathers and twelve comparisons.
layout (binding = 0) uniform sampler2D MOST;     // the cells, the largest of four
layout (binding = 1) uniform sampler2D LEAST;    // the smallest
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

layout (location = 0) out float o;
void main()
{
    vec2 at = min(gl_FragCoord.xy + 0.5, VIEW_.xy - 1.0) * TEXEL.xy, hi = textureLod(MOST, at, 0.0).xy, lo = textureLod(LEAST, at, 0.0).xy, apart = (hi - lo) * SIZE.xy * 0.5;
    o = float(max(max(hi.y, -lo.y), max(hi.x, -lo.x)) < 4.0 && max(apart.x, apart.y) <= STEP.y);
}
