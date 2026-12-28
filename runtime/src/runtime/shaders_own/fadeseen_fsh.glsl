#version 450 core
// Things without depth of their own (a sign's glow) in a frame in which nothing fades: fade_even.glsl's part for them alone, straight into the game's motion and
// depth. It reads those around it while they are written: what it writes there is what it looks for, the solid thing's depth and motion.
layout (binding = 1) uniform sampler2D DEPTH;
layout (binding = 2) uniform sampler2D VELOCITY;
layout (binding = 3) uniform sampler2D MARK;
layout (location = 0) out vec4 o_velocity;
#define LIGHT 252u

void main()
{
    ivec2 k = ivec2(gl_FragCoord.xy);
    vec2 g = vec2(texelFetch(MARK, k, 0).x, texelFetch(DEPTH, k, 0).x); float f = g.x;
    uint code = floatBitsToUint(f) & 0xFFu;
    f *= f < 0.00003 ? 8192.0 : 16.0;        // (the first: the glow of a sign, make_fade.py)
    if (code < LIGHT || f <= g.y * 1.1) discard;
    gl_FragDepth = f;
    o_velocity = vec4(0.0);
    for (int i = 0, d = 2; i < 8; i++, d += d >> 1)
    {
        // (sf512: the eight of a ring at once, not one behind the other: 138 waits for the texture unit; the last of them that fits, as before)
#define Z_(X, Y) texelFetch(DEPTH, k + ivec2(X, Y) * d, 0).x
#define V_(X, Y) texelFetch(VELOCITY, k + ivec2(X, Y) * d, 0).x
        vec4 a = vec4(Z_(0, 1), Z_(0, -1), Z_(1, 0), Z_(-1, 0)), b = vec4(Z_(1, 1), Z_(-1, 1), Z_(1, -1), Z_(-1, -1)), p = vec4(V_(0, 1), V_(0, -1), V_(1, 0), V_(-1, 0)), q = vec4(V_(1, 1), V_(-1, 1), V_(1, -1), V_(-1, -1));
        a = step(abs(a - f), vec4(0.12 * f)) * p; b = step(abs(b - f), vec4(0.12 * f)) * q;
        ivec2 e = b.w > 0.0 ? ivec2(-1, -1) : b.z > 0.0 ? ivec2(1, -1) : b.y > 0.0 ? ivec2(-1, 1) : b.x > 0.0 ? ivec2(1, 1) : a.w > 0.0 ? ivec2(-1, 0) : a.z > 0.0 ? ivec2(1, 0) : a.y > 0.0 ? ivec2(0, -1) : a.x > 0.0 ? ivec2(0, 1) : ivec2(0);
        if (e.x != 0 || e.y != 0) { o_velocity = vec4(texelFetch(VELOCITY, k + e * d, 0).xy, 0.0, 0.0); i = 8; }
    }
}
