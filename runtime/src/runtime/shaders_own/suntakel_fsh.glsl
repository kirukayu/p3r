#version 460
#define LONG
#define SPAN 3.0
#define BEFORE 1.0
#define TAKE
// gpu_sun_cache: one cascade's depths back into its store, after the kept casters' draws. Fragment stage into the store (R32F),
// a scissor for each piece of each rectangle. TAKE: the place was emptied, all that lies there now is what the cascade holds.
// Else a new caster's: only what is nearer to the light than the store's own depth. A second trip of an old depth through the
// map's 16 bits would move it by up to half a step every time.
// (sf446) LONG: they were drawn into the runtime's own map (ZF32), whose depths go over SPAN ranges of the cascade, BEFORE of them nearer to the light than its near plane;
// only they lie there, so nothing of the store's own makes a second trip.
layout (binding = 0) uniform sampler2D map;   // the sun's map, D16; LONG: the runtime's own, from its corner
#ifndef TAKE
layout (binding = 1) uniform sampler2D store; // the target itself: every texel is read before it is written, and once
#endif
layout (std140, binding = 0) uniform Sun {
    vec4 d;
    ivec4 o;
} u;
layout (location = 0) out float s;

void main()
{
    ivec2 t = ivec2(gl_FragCoord.xy);
#ifdef LONG
    float v = texelFetch(map, (t - u.o.xy) & 1023, 0).x;
    float z = v * SPAN - BEFORE - u.d.x;
#ifndef TAKE
    if (v >= 1.0 || (texelFetch(store, t, 0).x - z) * 65535.0 < 0.75)
        discard;
#endif
    s = v >= 1.0 ? 1.0e30 : z;
#else
    float v = texelFetch(map, ((t - u.o.xy) & 1023) + u.o.zw, 0).x;
#ifndef TAKE
    float had = clamp(texelFetch(store, t, 0).x + u.d.x, 0.0, 1.0);
    if ((had - v) * 65535.0 < 0.75)
        discard;
#endif
    s = v >= 1.0 ? 1.0e30 : v - u.d.x; // the empty map stays empty wherever the window goes
#endif
}
