#version 450 core
// The light that changes on the ground behind people (people_plate.glsl: light), a pixel a cell of 8 x 8 output pixels, in the tiles that somebody is in and a little round them: by how much the ground there has changed since the last picture without having moved, times how many of the four places asked are ground
// that both pictures show; and that. (sf479) Only in the tiles where the light changes at all (people_plate_vsh.glsl, ROUND); elsewhere it says which cells have any ground, no more: to look for a change it went over all of both pictures in every frame. (sf408) people_fog.glsl says the same a tile of 32 x 32: a sword's trail is as wide as that, and the blade that stood in it as wide as a third of it (film zq.att0.2).
#ifdef BENCH
layout (binding = 0) uniform sampler2D MOTION_;
uvec2 theirs(vec2 t) { vec4 a = textureGather(MOTION_, t, 0); uvec4 k = uvec4(packHalf2x16(vec2(a.x, 0.0)), packHalf2x16(vec2(a.y, 0.0)), packHalf2x16(vec2(a.z, 0.0)), packHalf2x16(vec2(a.w, 0.0))); return uvec2(k.x | k.y | k.z | k.w, k.x & k.y & k.z & k.w) & 1u; }
vec2 way(vec2 t) { return textureLod(MOTION_, t, 0.0).xy; }
#else
layout (binding = 0) uniform usampler2D MOTION;  // pass 1's, seen as whole numbers (R16G16_Uint); the last bit of x: somebody is within a texel; point
uvec2 theirs(vec2 t) { uvec4 k = textureGather(MOTION, t, 0); return uvec2(k.x | k.y | k.z | k.w, k.x & k.y & k.z & k.w) & 1u; }       // any of the four, all of them
vec2 way(vec2 t) { uvec2 k = textureLod(MOTION, t, 0.0).xy; return unpackHalf2x16(k.x | (k.y << 16)); }
#endif
layout (binding = 1) uniform sampler2D NOW;      // this frame's picture, as the history has it; bilinear
layout (binding = 2) uniform sampler2D LAST;     // the last frame's; bilinear
layout (binding = 3) uniform sampler2D TILES;    // the tiles somebody is in; point
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // the output; 1 / it
    vec4 HERE;      // xy: texels of the view to a pixel of the output; zw: the jitter, texels
    vec4 THERE;     // the last frame's
    vec4 TEXEL;     // xy: 1 / the size of the depths' textures; zw: 1 / the size of the tiles' texture in pixels
    vec4 BACK[4];   // this frame's clip space to the last one's (the view buffer's 122 to 125)
    vec4 WHAT;      // x: 1: there is no last frame
#ifndef BENCH
    vec4 HALF;      // x: 1: what shows through whoever fades is there (sf437); y: 1: a guess goes on with what lies beside it (sf470), and so many more as places of its line in the last picture are looked at first (sf471); zw: half of 1 / the output's size
#endif
};
#ifdef BENCH
#define HALF (SIZE * 0.5)
#endif

#ifdef BENCH
layout (binding = 4) uniform sampler2D CHANGE;   // people_fog.glsl's; bilinear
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

#define FLASH_ flash_tile(floor(gl_FragCoord.xy * 0.25), TEXEL.zw)
#else
#define FLASH_NONE 0.01                          // flash.glsl's
layout (location = 0) flat in float flash_;      // by how much the light changes in this tile
#define FLASH_ flash_
#endif
layout (location = 0) out vec4 o;
#define ROUND_ 14.0      // output pixels
#define ANY_ 6e-5        // so little that who goes by how much there is does not notice
void main()
{
    vec2 c = gl_FragCoord.xy * 8.0; vec4 s = vec4(0.0); o = s; float any_ = 0.0;
#ifdef BENCH
    if (max(max(textureLod(TILES, (c + vec2(ROUND_, ROUND_)) * TEXEL.zw, 0.0).x, textureLod(TILES, (c + vec2(-ROUND_, ROUND_)) * TEXEL.zw, 0.0).x), max(textureLod(TILES, (c + vec2(ROUND_, -ROUND_)) * TEXEL.zw, 0.0).x, textureLod(TILES, (c - vec2(ROUND_, ROUND_)) * TEXEL.zw, 0.0).x)) < 0.5) return;       // (on the console only these tiles and those round them are drawn)
#endif
    bool changes_ = FLASH_ > FLASH_NONE;
    for (float i = 0.0; i < 4.0; i += 1.0)
    {
        vec2 p = c + vec2(mod(i, 2.0), floor(i * 0.5)) * 4.0 - 2.0, t = fma(p, HERE.xy, HERE.zw) * TEXEL.xy;
        uvec2 k_ = theirs(t); if (k_.y == 0u) any_ = ANY_;
        if (!changes_ || k_.x != 0u) continue;
        vec2 m = way(t);
        if ((packHalf2x16(vec2(m.y, 0.0)) & 1u) == 0u || max(abs(m.x), abs(m.y)) >= 4.0) continue;      // (both pictures show the place; 4 and more: no history)
        s += vec4(textureLod(NOW, p * SIZE.zw, 0.0).rgb - textureLod(LAST, fma(m, vec2(-0.5, 0.5), p * SIZE.zw), 0.0).rgb, 1.0);
    }
    o = s * 0.25; o.a = max(o.a, any_);      // (sf476) more than nothing: some ground lies in this cell, whether or not the last picture showed it (people_plate.glsl, BESIDE)
}
