#version 460
// P3R fork, gpu_box_blur: gpu_taau3's two box targets lend their memory to the blur's rows. Its second pass reads the box bilinearly,
// so at the picture's last column and row it reaches one texel past the view, which its first pass does not write: those get the
// view's own last column and row here. Drawn into that one column and one row after the first pass.
layout (binding = 0) uniform sampler2D BOXMIN;
layout (binding = 1) uniform sampler2D BOXMAX;
layout (binding = 1, std140) uniform Ours
{
    vec4 OUT_SIZE;
    vec4 FLAGS;
    vec4 LAST;
    vec4 TEXELS;
    vec4 EDGE; // xy: the view's last column and row
};
layout (location = 0) out vec4 o_min;
layout (location = 1) out vec4 o_max;

void main()
{
    ivec2 at = min(ivec2(gl_FragCoord.xy), ivec2(EDGE.xy));
    o_min = texelFetch(BOXMIN, at, 0);
    o_max = texelFetch(BOXMAX, at, 0);
}
