#version 460
// gpu_sun_cache (runtime/src/runtime/nvn_sun.c): the store's depths into one cascade of the sun's map, before its first draw.
// Fragment stage over the cascade's viewport; depth test always, depth writes on, no colour target.
layout (binding = 0) uniform sampler2D store; // R32F, 1024x1024, nearest, repeated: the absolute texel's low ten bits
layout (std140, binding = 0) uniform Sun {
    vec4 d;  // x: what the store's depths need added; y: quiet; zw: the store's place of the map's pixel 0 0, 0 to 1
    ivec4 o; // xy: the absolute texel of the cascade's first pixel; zw: that pixel's place in the map
    vec4 e;  // w: the least depth there is in the map: with true depths in the store (SUN_SPAN) the engine's bias, where its vertex shader flattens what is nearer than the near plane
} u;

void main()
{
    gl_FragDepth = clamp(textureLod(store, gl_FragCoord.xy * (1.0 / 1024.0) + u.d.zw, 0.0).x + u.d.x, u.e.w, 1.0);
}
