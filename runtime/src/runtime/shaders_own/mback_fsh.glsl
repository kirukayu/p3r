#version 460
// P3R fork, gpu_menu_lean (nvn_menu.c): the pause menu's water, what the game lays over the picture of the world in eight draws, in one: a colour, two glows, a colour from top to bottom to multiply with, two to add, and two copies: this
// frame's water for the next one, the last one's for this one. Blending into 8 bits is whole numbers: the source as a byte, (S * A + D * (255 - A)) / 255 to the nearest (rop3.py: none of 3,145,728 off), so every step is made here as the
// blending makes it. Each pixel reads only itself in the pictures that are written.
// BIG: a float this large holds whole numbers only, so a sum with it is rounded to the nearest one; a quotient by 255 never lies half way.
layout (binding = 0) uniform sampler2D WATER; // the picture of the world, bent: what the first of the draws finds
layout (binding = 1) uniform sampler2D GLOW1; // and the target of the last water, which goes there through the game's own blending
layout (binding = 2) uniform sampler2D GLOW2;
layout (binding = 3) uniform sampler2D LAST;  // the last frame's water
layout (binding = 4) uniform sampler2D BANDS; // the quads from top to bottom, a column each: 0 and 1 of their left triangles, num[4].yz of their right ones
layout (std140, binding = 0) uniform N { vec4 num[5]; }; // 0: the colour's part of the sum, 255 - its alpha; 1: the glows' alpha, 1 / the width, the row the second of the three quads to add starts at; 2, 3: right of its diagonal a quad's
                                                         // y * x + y is over 0: the one to multiply with, the three to add; 4: the row the third starts at
layout (location = 0) out vec4 o_water;
layout (location = 1) out vec4 o_next;
layout (location = 2) out vec4 o_last;
#define BIG 12582912.0
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    float x = gl_FragCoord.x * num[1].z, y = gl_FragCoord.y;
    vec2 k = y < num[1].w ? num[2].zw : y < num[4].x ? num[3].xy : num[3].zw;
    int c0 = int(fma(y, num[2].x, x) + num[2].y > 0.0 ? num[4].y : 0.0), c1 = int(fma(y, k.x, x) + k.y > 0.0 ? num[4].z : 1.0);
    precise vec3 d = fma(texelFetch(WATER, p, 0).xyz, num[0].www, num[0].xyz) + BIG;
    d = fma(texelFetch(GLOW1, p, 0).xyz, num[1].xxx, d);
    d = min(fma(texelFetch(GLOW2, p, 0).xyz, num[1].yyy, d), BIG + 255.0) - BIG;
    d = fma(d, texelFetch(BANDS, ivec2(c0, p.y), 0).xyz, vec3(BIG));
    d = min(fma(texelFetch(BANDS, ivec2(c1, p.y), 0).xyz, vec3(255.0), d), BIG + 255.0) - BIG;
    o_water = o_next = vec4(d * (1.0 / 255.0), 0.0);
    o_last = texelFetch(LAST, p, 0);
}
