#version 450 core
#define ROUND 1
// The tiles of people_plate.glsl (../../menu_blur/console/veil_vsh.glsl: two triangles for each tile the marks name, none for the others), and (sf479) for each whether the light on the ground has changed anywhere in it: a question of the ground a hundred pixels round, which every pixel asked for itself.
layout (binding = 0) uniform sampler2D MASK;
layout (binding = 1) uniform sampler2D CHANGE;   // people_fog.glsl's; bilinear
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0: tile, where the tiles' marks start, 1 / width, 1 / height; 1: tiles across, width, height, 1 / tiles across; 2: xy: 1 / the size of CHANGE in output pixels
layout (location = 0) flat out float flash_;
// Whether the light on the ground has changed since the last picture (people_plate.glsl: light): by how much, from what people_fog.glsl says of the tiles a hundred pixels round. CHANGE: a pixel a tile of 32 x 32: the change times how much of the tile both pictures show, and that; bilinear.
float flash(vec2 x, vec2 e, vec4 l)      // the place, and 48 output pixels, in CHANGE's coordinates; what CHANGE has at the place
{
    vec4 w = l + textureLod(CHANGE, x + e, 0.0) + textureLod(CHANGE, x - e, 0.0) + textureLod(CHANGE, x + vec2(e.x, -e.y), 0.0) + textureLod(CHANGE, x + vec2(-e.x, e.y), 0.0);
    w.rgb = abs(w.rgb) / max(w.a, 0.05); return max(max(w.r, w.g), w.b);
}
// The same for all of a tile, the most of it: its corners and its middle.
#define FLASH_NONE 0.01      // less than that: nowhere in the tile is there a change (half of people_plate.glsl's STEADY)
float flash_tile(vec2 tile, vec2 tiles)      // tiles: 1 / the size of CHANGE in output pixels
{
    float m = 0.0;
    for (int i = 0; i < 5; i++) { vec2 x = (tile + (i == 4 ? vec2(0.5) : vec2(float(i & 1), float(i >> 1)))) * 32.0 * tiles; m = max(m, flash(x, tiles * 48.0, textureLod(CHANGE, x, 0.0))); }
    return m;
}

void main()
{
    float v = float(gl_VertexID);
    float i = floor((v + 0.5) * (1.0 / 6.0)), c = v - i * 6.0;
    float ty = floor((i + 0.5) * num[1].w), tx = i - ty * num[1].x;
    vec2 k = vec2(c == 1.0 || c == 3.0 || c == 4.0 ? 1.0 : 0.0, c == 2.0 || c == 4.0 || c == 5.0 ? 1.0 : 0.0);
    vec2 p = min((vec2(tx, ty) + k) * num[0].x, num[1].yz);
#ifdef ROUND
    // (for people_light.glsl, whose cells are read from the tiles beside as well)
    float m = 0.0; vec2 most = vec2(num[1].x, floor(num[1].z / num[0].x + 0.99)) - 1.0;
    for (int j = 0; j < 9; j++) m = max(m, texelFetch(MASK, ivec2(clamp(vec2(tx, ty) + vec2(float(j % 3), float(j / 3)) - 1.0, vec2(0.0), most)), 0).x);
    bool any = m > 0.5;
#else
    bool any = texelFetch(MASK, ivec2(vec2(tx + num[0].y, ty)), 0).x > 0.5;
#endif
    flash_ = any ? flash_tile(vec2(tx, ty), num[2].xy) : 0.0;
    gl_Position = any ? vec4(p.x * num[0].z * 2.0 - 1.0, 1.0 - p.y * num[0].w * 2.0, 0.0, 1.0) : vec4(2.0, 2.0, 0.0, 1.0);
}
