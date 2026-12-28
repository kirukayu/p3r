#version 450 core
// People drawn once more, behind pass "who": the tiles they are drawn in: those they are in already (pass 1's map, five texels round everybody), and those they reach into beyond that. Whoever reaches into a tile goes in over its edge: the two pixels along it are asked, all round.
// (Until sf381 "who" named these tiles itself. A shader that writes beside its targets gets no depth test before it runs: whatever of a person another part of him hides was worked out for nothing.)
layout (binding = 0) uniform sampler2D TILES;    // point
layout (binding = 1) uniform sampler2D WHO;      // people_fsh.glsl's; point
layout (binding = 2, std140) uniform Ours { vec4 SIZE, VIEW_, TEXEL, LAST_, NEAR_, MAP_; };
layout (location = 0) out vec4 o;
void main()
{
    o = vec4(textureLod(TILES, gl_FragCoord.xy * MAP_.xy * 32.0, 0.0).x);
    if (o.x > 0.5) return;
    vec2 at = floor(gl_FragCoord.xy) * 32.0; vec4 m = vec4(0.0);
    for (int i = 0; i < 16; i++)
    {
        float k = float(i) * 2.0 + 1.0;
        m = max(m, max(textureGather(WHO, (at + vec2(k, 1.0)) * SIZE.zw, 3), textureGather(WHO, (at + vec2(k, 31.0)) * SIZE.zw, 3)));
        m = max(m, max(textureGather(WHO, (at + vec2(1.0, k)) * SIZE.zw, 3), textureGather(WHO, (at + vec2(31.0, k)) * SIZE.zw, 3)));
    }
    o = vec4(max(max(m.x, m.y), max(m.z, m.w)) > 0.0 ? 1.0 : 0.0);
}
