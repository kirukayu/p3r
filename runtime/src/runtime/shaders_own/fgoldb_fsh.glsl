#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define FG 2
// Frame generation, pass "older" (the last picture's input resolution, no colour target): what the last picture shows and this one does not, because
// something stands in front of it now or it left the screen, marks the cell where it was at the made picture's time, as pass 1 does for what this
// picture shows. So the cells hold the nearest of both, and nothing behind somebody has to be guessed.
layout (binding = 0) uniform sampler2D BEFORE;   // the last picture's nearest depth
layout (binding = 1) uniform sampler2D WENT;     // its motion, pass 1's
layout (binding = 2) uniform sampler2D DEPTH;    // this picture's nearest depth
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
#if FG > 1
layout (binding = 1, r32ui) uniform coherent uimage2D MID2;
#endif
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours
{
    vec4 OUT_SIZE;
    vec4 FLAGS;     // zw: half of what is left of the way to this picture from the first and the second made one
    vec4 LAST;      // the last picture's view: its size and its jitter, in its texels
    vec4 TEXEL;     // xy: 1 / the input-sized targets' size; zw: the made picture's time, fg_cells.glsl
    vec4 EDGE;
    vec4 FWD[4];    // the last picture's clip space to this one's (columns; the inverse of VIEW[122..125])
    vec4 WAS[4];    // the last picture's clip space to that of the one before (its own VIEW[122..125])
};

float unlog(float x) { return abs(x) >= 4.0 ? (log2(abs(x)) - 2.0) * (x < 0.0 ? -1.0 / 6.0 : 1.0 / 6.0) : x; }

#ifndef FARTHEST
#define FARTHEST 0.3      // NDC a frame: 190 pixels across, 110 up
#endif
// The way of what the last picture shows at its texel k, from that picture to this one, in NDC: where the camera's move puts it (what stands still), and
// what it moved by itself from the picture before to the last one, once more. o_z: its depth in this picture.
vec2 went(ivec2 k, float z, vec2 m, out float o_z, out bool o_still)
{
    vec2 n = fma((vec2(k) + 0.5) / LAST.xy, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec4 now = fma(FWD[0], vec4(n.x), fma(FWD[1], vec4(n.y), fma(FWD[2], vec4(z), FWD[3])));
    vec3 was = fma(WAS[0].xyw, vec3(n.x), fma(WAS[1].xyw, vec3(n.y), fma(WAS[2].xyw, vec3(z), WAS[3].xyw)));
    vec2 own = vec2(unlog(m.x), m.y) - (n - was.xy / was.z);
    o_still = max(abs(own.x), abs(own.y)) < 0.0012;
    if (o_still) own = vec2(0.0);
    // Set down somewhere else, not moved (sf254): somebody who came 300 pixels in a frame does not go on so. It left a second hero beside the first after a change of place.
    o_z = max(abs(own.x), abs(own.y)) > FARTHEST ? -1.0 : now.z / now.w;
    return now.xy / now.w - n + own;
}

#ifndef TOL
#define TOL 1.05        // hidden behind something this much nearer: what stands still ...
#endif
#ifndef BEHIND
#define BEHIND (1.0 / 1.05)     // a mark of the last picture lies this much farther
#endif
#ifndef TOLM
#define TOLM 1.2       // ... and what moves by itself (an arm before its own body is not worth a guess)
#endif

void main()
{
    ivec2 at = ivec2(gl_FragCoord.xy);
    float z = texelFetch(BEFORE, at, 0).x, zn;      // two reads next to each other, one wait (sf240)
    vec2 m = texelFetch(WENT, at, 0).xy;
    bool still;
    vec2 way = went(at, z, m, zn, still) * vec2(0.5, -0.5);                                    // in uv
    vec2 uv = (vec2(at) + 0.5 - LAST.zw) / LAST.xy, to = uv + way;
    vec2 q = fma(to, VIEW[130].xy, VIEW[152].zw);
    vec4 d = textureGather(DEPTH, q * TEXEL.xy);
    bool gone = any(lessThan(to, vec2(0.0))) || any(greaterThanEqual(to, vec2(1.0)));
    // This picture shows it too. One of the four is enough to call it hidden: pass 1's marks end where the nearer thing begins, and no gap may lie between.
    if (!gone && max(max(d.x, d.y), max(d.z, d.w)) <= zn * (still ? TOL : TOLM)) return;
    if (!(zn >= 0.0 && zn <= 1.0)) return;
    // Where this picture shows the same surface, its mark has to win: with the jitter the two depths are a tenth of a per cent apart, and every second edge of what stands still had cells of the last picture, "stained" and
    // guessed (12-23: a grey bar beside a leg, dots around heads).
    uint mark = packHalf2x16(vec2(zn * BEHIND, 0.0)) << 18;
    ivec2 cell = ivec2(floor((to - way * (FLAGS.z * 2.0)) * VIEW[130].xy)), k = at - cell;
    if (abs(k.x) < 256 && abs(k.y) < 128) imageAtomicMax(MID, cell, mark | uint((k.x + 256) << 8) | uint(k.y + 128));
#if FG > 1
    cell = ivec2(floor((to - way * (FLAGS.w * 2.0)) * VIEW[130].xy)); k = at - cell;
    if (abs(k.x) < 256 && abs(k.y) < 128) imageAtomicMax(MID2, cell, mark | uint((k.x + 256) << 8) | uint(k.y + 128));
#endif
}
