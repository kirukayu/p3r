#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define REDUCE
// Frame generation, pass "even" (input resolution, one byte a cell; sf229): 1 where the four cells c, c + (1,0), (0,1), (1,1) hold nearly one motion and this picture shows all of them: there
// fg_out reads one place with the motion the texture unit mixes. Once a cell instead of once a pixel of the made picture.
layout (binding = 0) uniform sampler2D CELLS;    // fg_cells.glsl's
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS, LAST, TEXEL; };
layout (location = 0) out vec4 o;
#ifndef SPLIT
#define SPLIT 1.0      // output pixels (half of the motion apart): less is one motion
#endif
void main()
{
    vec2 at = min(gl_FragCoord.xy + 0.5, VIEW[130].xy - 1.0) * TEXEL.xy;       // the corner the four share; in the view's last column and row the one before
    vec4 x = textureGather(CELLS, at, 0), y = textureGather(CELLS, at, 1);
    vec2 hi = vec2(max(max(x.x, x.y), max(x.z, x.w)), max(max(y.x, y.y), max(y.z, y.w))), lo = vec2(min(min(x.x, x.y), min(x.z, x.w)), min(min(y.x, y.y), min(y.z, y.w)));
    vec2 apart = (hi - lo) * OUT_SIZE.xy * 0.25, most = max(hi, -lo);
    // 1: one motion, and both pictures show all four; 0.75: one motion alone
    bool both = ((packHalf2x16(y.xy) & packHalf2x16(y.zw)) & 0x10001u) == 0x10001u;
    o = vec4(max(most.x, most.y) < 4.0 && max(apart.x, apart.y) <= SPLIT ? (both ? 1.0 : 0.75) : 0.0);
}
