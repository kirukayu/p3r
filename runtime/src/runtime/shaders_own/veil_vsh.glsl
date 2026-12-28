#version 460
// P3R fork (sf187), gpu_menu_blur: two triangles for each tile the marks name, none for the others. In floats: uam makes the integer division
// with an IMAD whose sources it lets the next instructions overwrite (sched_check.py).
layout (binding = 0) uniform sampler2D MASK;
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0: tile, where the tiles' marks start, 1 / width, 1 / height; 1: tiles across, width, height, 1 / tiles across
void main()
{
    float v = float(gl_VertexID);
    float i = floor((v + 0.5) * (1.0 / 6.0)), c = v - i * 6.0;
    float ty = floor((i + 0.5) * num[1].w), tx = i - ty * num[1].x;
    vec2 k = vec2(c == 1.0 || c == 3.0 || c == 4.0 ? 1.0 : 0.0, c == 2.0 || c == 4.0 || c == 5.0 ? 1.0 : 0.0);
    vec2 p = min((vec2(tx, ty) + k) * num[0].x, num[1].yz);
    bool any = texelFetch(MASK, ivec2(vec2(tx + num[0].y, ty)), 0).x > 0.5;
    gl_Position = any ? vec4(p.x * num[0].z * 2.0 - 1.0, 1.0 - p.y * num[0].w * 2.0, 0.0, 1.0) : vec4(2.0, 2.0, 0.0, 1.0);
}
