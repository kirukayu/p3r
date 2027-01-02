#version 450 core
#define ROUND 1
// The tiles of people_plate.glsl (../../menu_blur/console/veil_vsh.glsl: two triangles for each tile the marks name, none for the others), and (sf479) for each whether the light on the ground has changed anywhere in it: a question of the ground a hundred pixels round, which every pixel asked for itself.
layout (binding = 0) uniform sampler2D MASK;
layout (binding = 1) uniform sampler2D CHANGE;   // people_fog.glsl's; bilinear
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0: tile, where the tiles' marks start, 1 / width, 1 / height; 1: tiles across, width, height, 1 / tiles across; 2: xy: 1 / the size of CHANGE in output pixels; zw: (7.32) 0: what is remembered deep inside of somebody always counts; so much of all the ground in the picture has to have become another one, and nothing that is remembered counts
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

#ifndef ROUND
layout (binding = 2) uniform sampler2D FOG_Z;    // people_fog.glsl's; point; zw: how much of the tile is ground that has taken another one's place, how much is ground
layout (binding = 3) uniform sampler2D FOG2_Z;   // people_fog2.glsl's; point; yz: the same two; from x = 12 on six that are all of the picture
layout (binding = 4) uniform sampler2D BLAST;    // people_cover.glsl's: one pixel
layout (binding = 5) uniform sampler2D CROWD_Z;  // people_fog.glsl's who_z; point; w: 1: the tile has become another colour at once
// A blast, and it is here or two tiles from here: what is remembered behind somebody is what was there before the smoke, and in the made pictures it stood round him as black crumbs (film all.n3b, 17791 to 17793). The smooth ground of now is the smoke.
bool struck(ivec2 t)
{
    if (texelFetch(BLAST, ivec2(0), 0).x <= 0.0) return false;
    ivec2 most = textureSize(CROWD_Z, 0) - 1; float w = 0.0;
    for (int i = 0; i < 25; i++) w = max(w, texelFetch(CROWD_Z, clamp(t + ivec2(i % 5, i / 5) - 2, ivec2(0), most), 0).w);
    return w > 0.5;
}
// All over the picture at once: then it is another place, whoever stands before it. (The wall behind the common attack gives way in four frames: beside the hero's head a piece of it stayed, for the camera stands, and what stands is where it was.)
bool everywhere(float part) { vec2 g = vec2(0.0); for (int i = 0; i < 6; i++) g += texelFetch(FOG2_Z, ivec2(12 + i % 3, i / 3), 0).yz; return g.x > part * max(g.y, 0.2); }
// (7.32) Deep inside of somebody no ground is near enough to say that the light has changed, and what is remembered there kept its old colours for as long as somebody stood before it. Behind the common attack a light blue wall gives way to the dark hall behind it, in six frames, and whoever went
// aside a second later left light blue rags and a light blue line behind him (film all.now, 181 to 192). The nearest tile that nobody is in, eight ways, says it: any way it is another ground than a frame ago. (Two ways at once were too much to ask: the circle's edge comes by one after the other. And a tile that somebody's outline runs through never says it, for of what comes out there nobody knows whether he had stood on it: rags stayed between two who stand close.) (Not its light: on a floor that goes by fast that changes as much, from tile to tile.)
bool deep(vec2 tile, vec2 tiles)
{
    vec2 at = fma(tile, vec2(32.0), vec2(16.0)); float n = 0.0; vec4 z;
    for (int i = 0; i < 8; i++)
    {
        vec2 d = vec2(i < 3 ? 32.0 : i < 5 ? 0.0 : -32.0, i == 0 || i == 3 || i == 5 ? 32.0 : i == 1 || i == 6 ? 0.0 : -32.0); bool found = false;
        for (int j = 1; j < 13 && !found; j++)
        {
            vec2 x = fma(d, vec2(float(j)), at); z = textureLod(FOG_Z, x * tiles, 0.0);
            if (z.w > 0.5 && texelFetch(MASK, ivec2(x * (1.0 / 32.0)), 0).x < 0.5) { found = true; if (z.z > 0.5 * z.w) n = 1.0; }
        }
    }
    return n > 0.5;
}
#endif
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
#ifndef ROUND
    if (any && num[2].w > 0.0) { if (everywhere(num[2].w)) flash_ = 4.0; }
    if (any && num[2].z > 0.0 && flash_ < 4.0) { if (struck(ivec2(vec2(tx, ty)))) flash_ = 4.0; }
    if (any && num[2].z > 0.0 && flash_ < 4.0) { if (deep(vec2(tx, ty), num[2].xy)) flash_ = 4.0; }        // (more than any change can be)
#endif
    gl_Position = any ? vec4(p.x * num[0].z * 2.0 - 1.0, 1.0 - p.y * num[0].w * 2.0, 0.0, 1.0) : vec4(2.0, 2.0, 0.0, 1.0);
}
