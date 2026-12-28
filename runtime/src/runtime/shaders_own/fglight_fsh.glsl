#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define REDUCE
// Frame generation, pass "light" (an eighth of the output each way, 160x90): how much brighter this picture is than the last one, place by place, evened out, and the holes, where only one picture
// shows the place, filled from around.  The upscaler's second pass leaves the raw map behind (../../upscaler/fast/pass2_calm.glsl, LIGHT): one pixel in 8x8.
//
// Blows, flames, sparks, flashes have no depth and no motion; they lie over everything. Where only one of the two pictures shows a surface, that picture's light came with it: dark seams around
// everything that moves in front of a flash that has just begun, bright ones after its end. fg_out.glsl gives such places the light of what lies around them.
//
// (sf263) The raw map knows only what pass 2 knows, a history thrown away. Where somebody's shoe has gone from the floor, it calls the difference light. Pass 1 knows better, by who moves by himself: the last bit of its
// motion's y. Asked here, at 14,400 places, instead of in the second pass, at 921,600.
layout (binding = 0) uniform sampler2D LIGHT;
layout (binding = 1) uniform sampler2D MOTION;   // pass 1's, this frame's
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS, LAST, TEXEL; };
layout (location = 0) out vec4 o;                // rgb: the light; a: 1 where the two pictures plainly differ somewhere around here
#ifndef MOST_FROM
#define MOST_FROM 0.55
#endif
#ifndef PLAIN
#define PLAIN 0.05
#endif
#ifdef BENCH_FULL
#define MAP OUT_SIZE.zw                          // the PC's bench: a corner of a larger target
#else
#define MAP (OUT_SIZE.zw * 8.0)
#endif
vec4 sum = vec4(0.0);
float many = 0.0;
vec2 at, step_, last;                            // the place in the motion's texels, from one of the map's texels to the next, the view's last

void take(vec2 d, float w)
{
    vec4 l = textureLod(LIGHT, (gl_FragCoord.xy + d) * MAP, 0.0);
    float y = textureLod(MOTION, min(fma(d, step_, at), last) * TEXEL.xy, 0.0).y;
    if ((packHalf2x16(vec2(y, 0.0)) & 1u) == 0u) w = 0.0;
    sum = fma(l, vec4(w), sum);
    many += max(max(abs(l.r), abs(l.g)), abs(l.b)) > l.a * PLAIN ? l.a * w : 0.0;
}

void main()
{
    step_ = VIEW[130].xy * OUT_SIZE.zw * 8.0;
    at = floor(fma(floor(gl_FragCoord.xy), step_, 4.5 * VIEW[130].xy * OUT_SIZE.zw + VIEW[152].zw)) + 0.5;      // the pixel that left the texel (8 on, and four and a half), its texel of the motion
    last = VIEW[130].xy - 0.5;
    take(vec2(0.0), 1.0);
    // four times two by two, 1.4 texels away on the diagonals, and four single ones at 4
    for (int i = 0; i < 4; i++)
    {
        vec2 s = vec2((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0);
        take(s, 0.36);
        take(s * vec2(2.0, 1.0), 0.24);
        take(s * vec2(1.0, 2.0), 0.24);
        take(s * 2.0, 0.16);
        take(s * 4.0, 0.15);
    }
    // One wrong place among many is no light: most of what lies around has to say so.
    float k = clamp((many / max(sum.a, 1e-3) - MOST_FROM) * 4.0, 0.0, 1.0);
    o = vec4(sum.rgb / max(sum.a, 1e-3) * k, many > 0.0 ? 1.0 : 0.0);
}
