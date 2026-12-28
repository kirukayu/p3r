#version 460
// P3R fork (sf187), gpu_menu_blur: the game's FGaussTexturePS (feb008b6c3de706e) where its reads fall on whole texels: the same nine, the same sums in
// the same order. The sampler takes the nearest texel and goes on with the edge's.
layout (binding = 0) uniform sampler2D SRC;
layout (std140, binding = 0) uniform N { vec4 num[8]; }; // 0.zw: 1 / size; 2..6: the game's five rows; 7: the quad's colour
layout (location = 0) out vec4 o_colour;
void main()
{
    vec2 p = gl_FragCoord.xy, s = num[0].zw;
    float a = num[6].z, b = num[6].w;
    vec3 t4 = textureLod(SRC, vec2(p.x - a, p.y) * s, 0.0).xyz;
    vec4 t5 = textureLod(SRC, p * s, 0.0);
    vec3 t7 = textureLod(SRC, vec2(p.x, p.y - a) * s, 0.0).xyz, t8 = textureLod(SRC, vec2(p.x + a, p.y) * s, 0.0).xyz, t9 = textureLod(SRC, vec2(p.x, p.y + a) * s, 0.0).xyz;
    vec3 t10 = textureLod(SRC, vec2(p.x - b, p.y) * s, 0.0).xyz, t11 = textureLod(SRC, vec2(p.x, p.y - b) * s, 0.0).xyz;
    vec3 t12 = textureLod(SRC, vec2(p.x + b, p.y) * s, 0.0).xyz, t13 = textureLod(SRC, vec2(p.x, p.y + b) * s, 0.0).xyz;
    vec3 w1 = vec3(num[4].y), w2 = vec3(num[5].y);
    precise vec3 z = fma(t13, w2, fma(t12, w2, fma(t11, w2, fma(t10, w2, fma(t9, w1, fma(t8, w1, fma(t7, w1, fma(t5.xyz, vec3(num[4].x), t4 * w1)))))))) * num[6].y;
    vec3 c = num[7].xyz;
    precise vec3 m = fma(c * z, vec3(num[2].y), c * (1.0 - z) * num[2].z);
    o_colour = vec4(exp2(log2(abs(m)) * num[2].x), fma(num[7].w * (1.0 - t5.w), num[3].x, num[7].w * t5.w * num[2].w));
}
