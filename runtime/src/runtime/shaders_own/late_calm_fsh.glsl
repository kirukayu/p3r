#version 450 core
// People between two poses (sf358), pass "calm" (a pixel a tile of 32 x 32 output pixels), behind late_fx.glsl: the tiles somebody is in, but for those where the light has changed since the last picture, or beside such a one. There the world right beside
// somebody is taken from the picture itself, with whatever of their smooth edge it holds, and not from the plate: that still has the light of before, and round everybody lay a dark line, a pixel or two wide, in every second picture of a flash (a blow in
// battle, recording 929, 2026-12-24). fga_cells.glsl reads this map as its TILES.
layout (binding = 0) uniform sampler2D TILES;    // pass 1's; point
layout (binding = 1) uniform sampler2D FX;       // late_fx.glsl's; point
layout (location = 0) out vec4 o;
#define FLASH 0.3       // so much of a tile: a flash, a shadow's whole width; not the thin edge of one
void main()
{
    ivec2 t = ivec2(gl_FragCoord.xy); vec2 s = 1.0 / vec2(textureSize(FX, 0)), u = gl_FragCoord.xy * s;
    vec4 a = textureGather(FX, u - s * 0.5), b = textureGather(FX, u + s * 0.5);      // the tile and the six around it that lie to the lower left, the upper right; the other two corners
    float c = max(textureLod(FX, u + vec2(s.x, -s.y), 0.0).x, textureLod(FX, u + vec2(-s.x, s.y), 0.0).x);
    float most = max(max(max(max(a.x, a.y), max(a.z, a.w)), max(max(b.x, b.y), max(b.z, b.w))), c);
    o = vec4(texelFetch(TILES, t, 0).x > 0.5 && most < FLASH ? 1.0 : 0.0);
}
