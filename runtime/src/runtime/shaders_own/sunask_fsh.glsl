#version 450 core
// Would the sun light any pixel of this 2 x 2 block? Drawn at half the view's size, no colour, inside a pair of sample counters.
// The same tests as the light's own short way out (light_exit/39b62a40972f6449.x.glsl): the mask, then the side that faces the light.
layout (binding = 3, std140) uniform _fp_c3 { precise vec4 data[4096]; } fp_c3;   // the View
layout (binding = 4, std140) uniform _fp_c4 { precise vec4 data[4096]; } fp_c4;   // the light
layout (binding = 0) uniform sampler2D t_z;
layout (binding = 1) uniform sampler2D t_b;
layout (binding = 2) uniform sampler2D t_mask;
layout (binding = 3) uniform sampler2D t_n;
layout (location = 0) out vec4 o;
void main()
{
    bool plain = !(0.0 < abs(fp_c4.data[1].z)) && fp_c4.data[0].x == 0.0 && fp_c4.data[0].y == 0.0 && fp_c4.data[0].z == 0.0 && fp_c4.data[0].w == 0.0 && 0.0 != fp_c3.data[156].y
        && !(0.0 < fp_c3.data[156].y && 0.0 < fp_c3.data[207].z) && !(0.0 > fp_c4.data[1].z) && !(0.0 < fp_c4.data[7].w) && 0.0 < fp_c4.data[6].w && !(0.0 != fp_c3.data[207].z) && 0 != floatBitsToInt(fp_c4.data[2].y);
    if (plain)
    {
        ivec2 last = ivec2(fp_c3.data[130].xy) - 1, a = min(ivec2(gl_FragCoord.xy) * 2, last);
        vec2 at = (vec2(a) + 1.0) * fp_c3.data[132].zw;
        // model 1 takes the first channel only (the second is 1 for all that lets no light through); model 0 is never lit
        vec4 x = textureGather(t_mask, at, 0), y = textureGather(t_mask, at, 1), z = textureGather(t_z, at, 0);
        ivec4 m = ivec4(textureGather(t_b, at, 3) * 255.0 + 0.5) & 15;
        bvec4 one = equal(m, ivec4(1)), some = notEqual(m, ivec4(0));
        bvec4 open = greaterThan(mix(max(x, y), x, one) * vec4(some), vec4(0.0));
        float d = min(min(z.x, z.y), min(z.z, z.w));
        float view = d * fp_c3.data[65].x + fp_c3.data[65].y + 1.0 / (d * fp_c3.data[65].z - fp_c3.data[65].w);
        if (!(any(some) && view * fp_c4.data[1].x + fp_c4.data[1].y > -0.01))
        {
            if (!any(open)) discard;
            bool lit = false;
            for (int k = 0; k < 4; k++)
            {
                ivec2 p = min(a + ivec2(k & 1, k >> 1), last);
                vec3 n = texelFetch(t_n, p, 0).xyz * 2.0 - 1.0; int mm = int(texelFetch(t_b, p, 0).w * 255.0 + 0.5) & 15;
                vec2 s = texelFetch(t_mask, p, 0).xy;
                lit = lit || mm == 1 && s.x > 0.0 && dot(n, fp_c4.data[5].xyz) > -0.02 * length(n) * length(fp_c4.data[5].xyz) || mm > 1 && max(s.x, s.y) > 0.0;
            }
            if (!lit) discard;
        }
    }
    o = vec4(0.0);
}
