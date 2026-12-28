#version 460
// P3R fork (sf265), gpu_menu_blur: one texel for each tile of 16 x 16 pixels, beside the cells (their first texel at num[0].x): 1 where a cell of the tile or one next to it is
// marked. The blur reaches 8 pixels at the most.
layout (binding = 0) uniform sampler2D CELLS;
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0: where the tiles start, -, 1 / the marks' width, 1 / their height; 1: the last cell's middle
layout (location = 0) out vec4 o_any;
void main()
{
    vec2 t = floor(gl_FragCoord.xy - vec2(num[0].x, 0.0)) * 2.0, far_ = min(t + 2.0, num[1].xy);
    // Between four cells each: 2t - 1 and 2t, 2t + 1 and 2t + 2. At the picture's end the last cell alone: what lies past it is not a mark.
    float a = textureLod(CELLS, t * num[0].zw, 0.0).x, b = textureLod(CELLS, vec2(far_.x, t.y) * num[0].zw, 0.0).x;
    float c = textureLod(CELLS, vec2(t.x, far_.y) * num[0].zw, 0.0).x, d = textureLod(CELLS, far_ * num[0].zw, 0.0).x;
    o_any = vec4(a + b + c + d > 0.0 ? 1.0 : 0.0);
}
