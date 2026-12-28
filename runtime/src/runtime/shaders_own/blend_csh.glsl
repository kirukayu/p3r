#version 450 core
// Blends the bone matrices of a mesh's vertices once a frame (make_blend.py). The sums are those of the vertex shaders: second bone,
// first bone, third, fourth; bones without a weight are not fetched.
layout (local_size_x = 64) in;
layout (binding = 0, std140) uniform Job { uint first; uint count; uint skin_stride; uint pad; };   // vertices; stride in words (2)
layout (binding = 0) uniform samplerBuffer bones;                                                   // RGBA32F, 3 rows a bone
layout (binding = 0, std430) readonly buffer Skin { uint skin[]; };                                 // 4 x u8 index, 4 x unorm8 weight
layout (binding = 1, std430) writeonly buffer Rows { vec4 rows[]; };                                // 3 a vertex

void main()
{
    uint v = gl_GlobalInvocationID.x;
    if (v >= count)
        return;
    uint at = (first + v) * skin_stride;
    uint i = skin[at], u = skin[at + 1u];
    ivec4 b = ivec4(i & 255u, (i >> 8) & 255u, (i >> 16) & 255u, i >> 24) * 3;
    // A weight as the vertex fetch makes it, u / 255 rounded correctly: the plain product is one bit off for many of the 256 values.
    vec4 n = vec4(u & 255u, (u >> 8) & 255u, (u >> 16) & 255u, u >> 24);
    precise vec4 w = n * 0.00392156886;
    w = fma(fma(-w, vec4(255.0), n), vec4(0.00392156886), w);
    precise vec4 r0, r1, r2;
    vec4 x0 = texelFetch(bones, b.x), x1 = texelFetch(bones, b.x + 1), x2 = texelFetch(bones, b.x + 2);
    if (w.y != 0.0)
    {
        r0 = fma(x0, w.xxxx, texelFetch(bones, b.y) * w.y);
        r1 = fma(x1, w.xxxx, texelFetch(bones, b.y + 1) * w.y);
        r2 = fma(x2, w.xxxx, texelFetch(bones, b.y + 2) * w.y);
    }
    else
    {
        r0 = x0 * w.x;
        r1 = x1 * w.x;
        r2 = x2 * w.x;
    }
    if (w.z != 0.0)
    {
        r0 = fma(texelFetch(bones, b.z), w.zzzz, r0);
        r1 = fma(texelFetch(bones, b.z + 1), w.zzzz, r1);
        r2 = fma(texelFetch(bones, b.z + 2), w.zzzz, r2);
    }
    if (w.w != 0.0)
    {
        r0 = fma(texelFetch(bones, b.w), w.wwww, r0);
        r1 = fma(texelFetch(bones, b.w + 1), w.wwww, r1);
        r2 = fma(texelFetch(bones, b.w + 2), w.wwww, r2);
    }
    uint o = v * 3u;
    rows[o] = r0;
    rows[o + 1u] = r1;
    rows[o + 2u] = r2;
}
