#version 460
// gpu_sun_cache, the check modes: one cascade against its store. Three counts, each for what the store misses (the map is nearer
// to the light) and for what it has more (the map is further away):
//   any    the depths are not the same (1.75 steps of 65535 or more);
//   beyond the map's depth lies outside of all the store has in the 3x3 texels around, by more than the design allows: an edge
//          that fell on the other side of a texel's centre is not one of them, a thing one texel wide that came or went is;
//   solid  the same for the map's 3x3 texels too: a place of three texels and more in each direction.
// Of the solid ones the most and the box as well. Fragment stage over the store's window as sun_get, no output written.
// (sf167) What the store has more comes from casters the engine leaves out of the cascade because its volume does not reach them;
// inside counts those of its texels that lie in the volume all the same: there must be none beyond and none solid.
layout (binding = 0) uniform sampler2D map;
layout (binding = 1) uniform sampler2D store;
layout (std140, binding = 0) uniform Sun {
    vec4 d;
    ivec4 o;
    vec4 e; // x: how far the flattened and the cut casters may be off (SunPlan.slack); y: the cascade's texels a side; z: planes; w: the least depth there is in the map (sun_put)
    vec4 p[10]; // the cascade's volume: inside where dot(p.xyz, (absolute texel, the store's depth)) <= p.w for each
} u;
layout (std430, binding = 0) buffer Found {
    uint any[2];     // 0 missing, 1 more
    uint worst[2];   // in 1/65535, of the solid ones
    uint x0[2], y0[2], x1[2], y1[2]; // their box, from the window's corner
    uint beyond[2], solid[2];
    uint inside[2];  // of the "more" ones in the cascade's volume: beyond, solid
} f;
layout (location = 0) out float s;

void main()
{
    ivec2 t = ivec2(gl_FragCoord.xy);
    ivec2 p = (t - u.o.xy) & 1023;
    float v = texelFetch(map, p + u.o.zw, 0).x;
    float h = clamp(texelFetch(store, t, 0).x + u.d.x, u.e.w, 1.0);
    if (abs(v - h) * 65535.0 >= 1.75 && max(v, h) >= u.d.y) {
        int k = v < h ? 0 : 1;
        atomicAdd(f.any[k], 1u);
        float slo = 1.0, shi = 0.0, mlo = 1.0, mhi = 0.0;
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                float a = clamp(texelFetch(store, (t + ivec2(x, y)) & 1023, 0).x + u.d.x, u.e.w, 1.0);
                float b = texelFetch(map, clamp(p + ivec2(x, y), ivec2(0), ivec2(u.e.y) - 1) + u.o.zw, 0).x;
                slo = min(slo, a);
                shi = max(shi, a);
                mlo = min(mlo, b);
                mhi = max(mhi, b);
            }
        }
        bool within = k == 1;
        if (within) {
            vec3 at = vec3(vec2(u.o.xy + p) + 0.5, texelFetch(store, t, 0).x);
            for (int i = 0; i < int(u.e.z); i++) {
                within = within && dot(u.p[i].xyz, at) <= u.p[i].w;
            }
        }
        if (k == 0 ? v < slo - u.e.x : v > shi + u.e.x) {
            atomicAdd(f.beyond[k], 1u);
            if (within) {
                atomicAdd(f.inside[0], 1u);
            }
        }
        float off = k == 0 ? slo - mhi : mlo - shi;
        if (off > u.e.x) {
            atomicAdd(f.solid[k], 1u);
            if (within) {
                atomicAdd(f.inside[1], 1u);
            }
            atomicMax(f.worst[k], uint(off * 65535.0));
            atomicMin(f.x0[k], uint(p.x));
            atomicMin(f.y0[k], uint(p.y));
            atomicMax(f.x1[k], uint(p.x));
            atomicMax(f.y1[k], uint(p.y));
        }
    }
    discard;
}
