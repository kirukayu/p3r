#version 450 core
/* facemask: one pixel for each cell of 16 x 16 texels of a portrait's texture, into R8: what is in the cell, as facecut.h has it (bits of a byte).
   Drawn once for a texture (viewport: its size / 16). size: the texture's, x and y. */
layout (binding = 0) uniform sampler2D t;
layout (binding = 0, std140) uniform U { vec4 size; } u;
layout (location = 0) out vec4 o;

void main()
{
    vec2 at = floor(gl_FragCoord.xy) * 16.0 + 1.0;
    vec4 lo = vec4(1.0), hi = vec4(0.0);
    vec3 c = vec3(0.0);
    for (int y = 0; y < 8; y++)
    {
        for (int x = 0; x < 8; x++)
        {
            vec2 p = (at + vec2(float(x), float(y)) * 2.0) * u.size.zw;
            vec4 a = textureGather(t, p, 3);
            lo = min(lo, a);
            hi = max(hi, a);
            c = max(c, textureLod(t, p, 0.0).xyz);
        }
    }
    float l = min(min(lo.x, lo.y), min(lo.z, lo.w)), h = max(max(hi.x, hi.y), max(hi.z, hi.w));
    float b = (h > 0.0 ? 1.0 : 0.0) + (l < 0.5 ? 2.0 : 0.0) + (h > 0.6098 ? 4.0 : 0.0) + (c.x > 0.0 ? 8.0 : 0.0) + (c.y > 0.0 ? 16.0 : 0.0) + (c.z > 0.0 ? 32.0 : 0.0);
    o = vec4(b * 0.00392156863, 0.0, 0.0, 1.0);
}
