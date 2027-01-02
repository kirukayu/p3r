#version 450 core
// The world behind people, where nobody has seen it (people_plate.glsl), pass 2: the same ground four times and sixteen times smaller, for what lies deep inside of somebody close by. Both in the upper six rows of one picture of 16 x 16: 10 x 6 of 128 pixels, and from x = 12 on 3 x 2 of 512.
layout (binding = 0) uniform sampler2D FOG;      // people_fog.glsl's two; bilinear
layout (binding = 1) uniform sampler2D FOG_Z;
layout (binding = 2) uniform sampler2D CROWD_Z;  // ... who_z; w: the tile has become another colour at once
layout (location = 0) out vec4 o;
layout (location = 1) out vec4 o_z;              // x: the depth; (7.32) yz: how much is ground that has taken another one's place, how much is ground at all (people_plate_vsh.glsl); w: how much has become another colour at once (people_cover.glsl)
void main()
{
    ivec2 k = ivec2(gl_FragCoord.xy); bool far = k.x >= 12; if (far) k.x -= 12; int n = far ? 8 : 2, b = far ? 3 : 1; vec2 size = 1.0 / vec2(textureSize(FOG, 0)), at = vec2(k * n * 2) + 1.0;
    vec4 s = vec4(0.0), z = vec4(0.0);
    // (7.32) Four places at a time, all that is asked of them at once: a hundred pixels, and what the pass takes is how many reads one of them waits for one after the other.
    for (int i = 0; i < n * n; i += 4)
    {
        vec2 u0 = (at + vec2(float(i & (n - 1)), float(i >> b)) * 2.0) * size, u1 = (at + vec2(float((i + 1) & (n - 1)), float((i + 1) >> b)) * 2.0) * size, u2 = (at + vec2(float((i + 2) & (n - 1)), float((i + 2) >> b)) * 2.0) * size, u3 = (at + vec2(float((i + 3) & (n - 1)), float((i + 3) >> b)) * 2.0) * size;
        vec4 a0 = textureLod(FOG, u0, 0.0), a1 = textureLod(FOG, u1, 0.0), a2 = textureLod(FOG, u2, 0.0), a3 = textureLod(FOG, u3, 0.0);
        vec4 z0 = vec4(textureLod(FOG_Z, u0, 0.0).xzw, 0.0), z1 = vec4(textureLod(FOG_Z, u1, 0.0).xzw, 0.0), z2 = vec4(textureLod(FOG_Z, u2, 0.0).xzw, 0.0), z3 = vec4(textureLod(FOG_Z, u3, 0.0).xzw, 0.0);
        z0.w = textureLod(CROWD_Z, u0, 0.0).w; z1.w = textureLod(CROWD_Z, u1, 0.0).w; z2.w = textureLod(CROWD_Z, u2, 0.0).w; z3.w = textureLod(CROWD_Z, u3, 0.0).w;
#define IN_(u_, a_, z_) { float in_ = max(u_.x, u_.y) < 1.0 ? 1.0 : 0.0; s += a_ * in_; z += z_ * in_; }
        IN_(u0, a0, z0) IN_(u1, a1, z1) IN_(u2, a2, z2) IN_(u3, a3, z3)
    }
    float w = 1.0 / float(n * n); o = s * w; o_z = z * w;
}
