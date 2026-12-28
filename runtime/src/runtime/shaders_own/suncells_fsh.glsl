#version 460
// gpu_sun_cull (runtime/src/runtime/nvn_sun.c): the largest depth of each cell of 4x4 texels of a store, for the CPU. Fragment
// stage, one fragment a cell (gl_FragCoord is the cell), no output written.
layout (binding = 0) uniform sampler2D store; // R32F, 1024x1024, nearest, repeated
layout (std430, binding = 0) writeonly buffer Cells {
    float c[]; // 256 a row
};
layout (location = 0) out float s;

void main()
{
    const float k = 1.0 / 1024.0;
    ivec2 t = ivec2(gl_FragCoord.xy);
    vec2 p = vec2(t) * (4.0 * k);
    // each gather's place is the corner its four texels share
    vec4 a = max(textureGather(store, p + vec2(1.0, 1.0) * k), textureGather(store, p + vec2(3.0, 1.0) * k));
    vec4 b = max(textureGather(store, p + vec2(1.0, 3.0) * k), textureGather(store, p + vec2(3.0, 3.0) * k));
    a = max(a, b);
    c[t.y * 256 + t.x] = max(max(a.x, a.y), max(a.z, a.w));
    discard;
}
