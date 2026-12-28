#version 460
// Two triangles for each tile of 16 x 16 texels fade_tiles.glsl has found a mark in, none for the others: ../menu_blur/console/veil_vsh.glsl with its numbers at the end of the upscaler's own block (nvn_taau.c, TA_O_UBO3). In floats: uam's integer division is wrong.
layout (binding = 0) uniform sampler2D TILES;
layout (std140, binding = 0) uniform N { vec4 other[14]; vec4 n0, n1; }; // n0: a tile's size, -, 1 / the view's width, 1 / its height; n1: tiles across, the view's width, height, 1 / tiles across
void main()
{
    float v = float(gl_VertexID);
    float i = floor((v + 0.5) * (1.0 / 6.0)), c = v - i * 6.0;
    float ty = floor((i + 0.5) * n1.w), tx = i - ty * n1.x;
    vec2 k = vec2(c == 1.0 || c == 3.0 || c == 4.0 ? 1.0 : 0.0, c == 2.0 || c == 4.0 || c == 5.0 ? 1.0 : 0.0);
    vec2 p = min((vec2(tx, ty) + k) * n0.x, n1.yz);
    bool any = texelFetch(TILES, ivec2(vec2(tx, ty)), 0).x > 0.5;
    gl_Position = any ? vec4(p.x * n0.z * 2.0 - 1.0, 1.0 - p.y * n0.w * 2.0, 0.0, 1.0) : vec4(2.0, 2.0, 0.0, 1.0);
}
