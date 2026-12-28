#version 460
// P3R fork, gpu_menu_lean (nvn_menu.c): the colours of one of the interface's plain quads (FDefaultPS, 5603441cee0facd1) as the bytes the blending takes them for: the game's own vertices and vertex shader, the game's sum, cut to 12
// bits and rounded to 255ths with a half down, as the X1 does it on the way into a target of 8 bits (notes/lean/lights). A quad that is added comes out already times its alpha: the whole number the blending adds.
layout (std140, binding = 0) uniform N { vec4 num[5]; }; // 4.w: 1 a quad that is added
layout (std140, binding = 1) uniform C { vec4 data[1]; }; // the game's own numbers: x: gamma
layout (location = 0) in vec4 in_attr0;
layout (location = 0) out vec4 o_colour;
void main()
{
    precise vec4 v = vec4(exp2(log2(abs(in_attr0.xyz)) * data[0].x), in_attr0.w);
    vec4 b = floor(fma(floor(clamp(v, 0.0, 1.0) * 4096.0), vec4(0.062255859375), vec4(0.4999)));
    vec3 s = num[4].w > 0.0 ? floor(b.xyz * b.w * (1.0 / 255.0) + 0.5) : b.xyz;
    o_colour = vec4(s * (1.0 / 255.0), 1.0);
}
