#version 450 core
// The world behind people, where nobody has seen it (people_plate.glsl), pass 2: the same ground four times and sixteen times smaller, for what lies deep inside of somebody close by. Both in the upper six rows of one picture of 16 x 16: 10 x 6 of 128 pixels, and from x = 12 on 3 x 2 of 512.
layout (binding = 0) uniform sampler2D FOG;      // people_fog.glsl's two; bilinear
layout (binding = 1) uniform sampler2D FOG_Z;
layout (location = 0) out vec4 o;
layout (location = 1) out float o_z;
void main()
{
    ivec2 k = ivec2(gl_FragCoord.xy); bool far = k.x >= 12; if (far) k.x -= 12; int n = far ? 8 : 2, b = far ? 3 : 1; vec2 size = 1.0 / vec2(textureSize(FOG, 0)), at = vec2(k * n * 2) + 1.0;
    vec4 s = vec4(0.0); float z = 0.0;
    for (int i = 0; i < n * n; i++) { vec2 u = (at + vec2(float(i & (n - 1)), float(i >> b)) * 2.0) * size; if (max(u.x, u.y) < 1.0) { s += textureLod(FOG, u, 0.0); z += textureLod(FOG_Z, u, 0.0).x; } }
    float w = 1.0 / float(n * n); o = s * w; o_z = z * w;
}
