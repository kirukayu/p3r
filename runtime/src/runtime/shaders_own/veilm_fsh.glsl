#version 460
// P3R fork (sf187, sf265), gpu_menu_blur (nvn_post.c, notes/menu_blur): one texel for each cell of 8 x 8 pixels of the picture: 1 where any of them is not wholly
// zero. A bilinear read between four texels is their mean: zero only if all four are. Sixteen reads side by side; it was a tile and what is round it at once, 196 reads one
// after another in a loop, and took 3 ms, more than the blur it was to spare.
layout (binding = 0) uniform sampler2D SRC;
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0: tile, reach, 1 / width, 1 / height
layout (location = 0) out vec4 o_any;
vec4 at(vec2 p) { return textureLod(SRC, p * num[0].zw, 0.0); }
void main()
{
    vec2 c = floor(gl_FragCoord.xy) * 8.0;
    vec4 a = at(c + vec2(1.0, 1.0)), b = at(c + vec2(3.0, 1.0)), d = at(c + vec2(5.0, 1.0)), e = at(c + vec2(7.0, 1.0));
    vec4 f = at(c + vec2(1.0, 3.0)), g = at(c + vec2(3.0, 3.0)), h = at(c + vec2(5.0, 3.0)), i = at(c + vec2(7.0, 3.0));
    vec4 j = at(c + vec2(1.0, 5.0)), k = at(c + vec2(3.0, 5.0)), l = at(c + vec2(5.0, 5.0)), m = at(c + vec2(7.0, 5.0));
    vec4 n = at(c + vec2(1.0, 7.0)), o = at(c + vec2(3.0, 7.0)), p = at(c + vec2(5.0, 7.0)), q = at(c + vec2(7.0, 7.0));
    vec4 s = a + b + d + e + f + g + h + i + j + k + l + m + n + o + p + q; // nothing is below zero
    o_any = vec4(s.x + s.y + s.z + s.w > 0.0 ? 1.0 : 0.0);
}
