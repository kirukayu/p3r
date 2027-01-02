#version 460
// People between two poses (sf352): two triangles for each tile of 32 x 32 output pixels that its map names; none for the others: there the picture stays as it is. For the marks that is where somebody is (or five texels beside, pass 1's TILES); after them
// where somebody who has moved comes from or lands (late_mark.glsl).
// (sf419) ../ahead/late_vsh.glsl, and it says how much has changed in the tile and round it (people_world.glsl). By ed_worldvs.py.
// In floats, as ../../menu_blur/console/veil_vsh.glsl (the compiler's integer division is wrong).
layout (binding = 1) uniform sampler2D LANDS; // the map: 1 or 0
layout (binding = 2) uniform sampler2D FX;    // how much of a tile has changed without having moved (late_fx.glsl); the largest of the four round a place
layout (binding = 3) uniform sampler2D FOG_Z; // (7.32) people_fog.glsl's; z: how much of the tile's ground has taken another one's place since the last picture: there and beside it nothing is taken half way
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0: tile, 1: FX counts, too (the last pass), 1 / width, 1 / height; 1: tiles across, width, height, 1 / tiles across; 2: 1 / tiles across, 1 / tiles down, how much counts
layout (location = 0) flat out float o_fx;
float most(vec4 v) { return max(max(v.x, v.y), max(v.z, v.w)); }
void main()
{
    float v = float(gl_VertexID);
    float i = floor((v + 0.5) * (1.0 / 6.0)), c = v - i * 6.0;
    float ty = floor((i + 0.5) * num[1].w), tx = i - ty * num[1].x;
    vec2 k = vec2(c == 1.0 || c == 3.0 || c == 4.0 ? 1.0 : 0.0, c == 2.0 || c == 4.0 || c == 5.0 ? 1.0 : 0.0);
    vec2 p = min((vec2(tx, ty) + k) * num[0].x, num[1].yz);
    ivec2 t = ivec2(vec2(tx, ty));
    vec4 u = vec4(tx, ty, tx + 1.0, ty + 1.0) * num[2].xyxy;      // the tile's corners: all nine around it (FX is read bilinearly)
    float fx = most(vec4(textureLod(FX, u.xy, 0.0).x, textureLod(FX, u.zy, 0.0).x, textureLod(FX, u.xw, 0.0).x, textureLod(FX, u.zw, 0.0).x)) * num[0].y;
    float gone = 0.0; for (int j = 0; j < 9; j++) gone = max(gone, texelFetch(FOG_Z, clamp(t + ivec2(j % 3 - 1, j / 3 - 1), ivec2(0), textureSize(FOG_Z, 0) - 1), 0).z);
    if (gone > 0.1) fx = 0.0;
    o_fx = fx;
    bool any = texelFetch(LANDS, t, 0).x > 0.5 || fx > num[2].z;
    gl_Position = any ? vec4(p.x * num[0].z * 2.0 - 1.0, 1.0 - p.y * num[0].w * 2.0, 0.0, 1.0) : vec4(2.0, 2.0, 0.0, 1.0);
}
