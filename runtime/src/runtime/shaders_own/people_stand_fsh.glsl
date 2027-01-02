#version 450 core
// People between two poses (7.32), instead of the marks and the cells' two steps (../ahead/fga_cells.glsl, DRAWN) where the camera stands: nothing of the world goes anywhere, and all there is to say of a cell is whether somebody who is drawn once more stands before it, or right beside it, in
// the newest picture: then the world there is what is remembered behind him. A way of nothing is 0, 0; the plate's, 4, 0 (from 4 on it is the plate's, and 4 is no way at all: unlog); of ground that nobody has seen 4, 4.
// Until 7.31 the picture ahead of time was the newest one as it is while the camera stood, people and all. Now they go on, and the whole search ran for a world that stood still: 1.1 ms.
layout (binding = 2) uniform sampler2D DEPTH;    // pass 1's; the last bits: who it is; point
layout (binding = 4) uniform sampler2D BEHIND_Z; // the depth behind people; less than 0: nobody knows; point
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

layout (location = 0) out vec2 o;
// The marks as well, as fga_mark.glsl leaves them (DRAWN): all of the world lies where it lay. Until sf771 they stayed those of the last picture whose camera moved, and whoever is drawn once more is asked by them what stands before him: behind a cut, in a new place, until the camera first went, pieces were
// cut out of everybody in every made picture, in the shape of what had stood there before (the lounge behind a load: legs, half a jacket; film blink1).
layout (location = 1) out uint o_mark;
uint once_more(vec4 z) { uvec2 k = uvec2(packHalf2x16(z.xy), packHalf2x16(z.zw)); k &= k >> 1; return (k.x | k.y) & 0x10001u; }
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
void main()
{
    vec2 fc = min(gl_FragCoord.xy, VIEW_.xy - 0.5), t = (fc + TEXEL.zw) * TEXEL.xy, h = TEXEL.xy * 0.5;      // (seven texels round the place: what somebody's outline has left in the picture goes with him: fga_cells.glsl, leaves)
    uint d = packHalf2x16(vec2(textureLod(DEPTH, fc * TEXEL.xy, 0.0).x, 0.0));
    o_mark = (d & 3u) == 3u ? 0u : (d << 18) | 0x30080u;
    o = vec2(0.0);
    if ((once_more(textureGather(DEPTH, t - h)) | once_more(textureGather(DEPTH, t + h))) != 0u) o = most(textureGather(BEHIND_Z, fc * VIEW_.zw)) < 0.0 ? vec2(4.0) : vec2(4.0, 0.0);
}
