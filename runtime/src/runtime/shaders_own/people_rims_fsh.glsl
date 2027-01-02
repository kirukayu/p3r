#version 450 core
// (7.32) People drawn once more, pass "rims" (64 x 36, a made picture's): what the game lays over its whole picture by the place on the screen, for rims.glsl to look up. It reaches a texel past the picture on every side, so that its edge is no flat stretch.
layout (binding = 4, std140) uniform Rims
{
    vec4 RIMS_;     // x: 1: the darkening towards the rim; 2: the dark hour; y: a test's; z: 1: there is a gradient; w: k of the darkening
    vec4 HOUR_;     // the dark hour: x: how much is taken of the light at the very edge; y: 1 over how far its haze reaches; z: how sharply that begins; w: how often the clouds' picture stands across the screen
    vec4 CLOUD_;    // ... what the clouds do to a colour; w: how far they have gone by
    vec4 LEFT_;     // the gradient: LEFT_ + ACROSS_ u (1 - v) + DOWN_ v
    vec4 ACROSS_;
    vec4 DOWN_;
    vec4 GLOW_;     // the dark hour: the haze's own light
};
layout (binding = 0) uniform sampler2D CLOUDS;   // the game's own picture of the dark hour's haze
layout (location = 0) out vec4 o;
void main()
{
    vec2 u = fma(gl_FragCoord.xy, vec2(1.0 / 62.0, 1.0 / 34.0), vec2(-1.0 / 62.0, -1.0 / 34.0));
    if (RIMS_.x < 1.5) { vec2 p = fma(u, vec2(2.0, 2.0 * 0.5625), vec2(-1.0, -0.5625)); o = vec4(log2(fma(RIMS_.w, dot(p, p), 1.0)) * (-4.4 * 0.693147), 0.0, 0.0, 1.0); return; }
    // The game's shader 3b743df6, its two textures with the clouds read as coarse as a texel here is wide.
    vec2 d = u - vec2(0.5, 0.55), e = u - vec2(0.5, 0.6);
    float t = max(fma(sqrt(dot(d, d)), -1.0 / 0.7, 1.0), 0.0) * 3.0, h = fma(sqrt(dot(e, e)), -HOUR_.y, 1.0); h = h > 0.0 ? exp2(h * h * HOUR_.z * HOUR_.z * -1.442695) : 1.0;
    vec3 c = vec3(0.0);
    if (CLOUD_.r != 0.0 || CLOUD_.g != 0.0 || CLOUD_.b != 0.0)
    {
        float l = log2(max(float(textureSize(CLOUDS, 0).x) * abs(HOUR_.w) * (1.0 / 62.0), 1.0));
        c = (textureLod(CLOUDS, fract(fma(u, vec2(HOUR_.w), vec2(CLOUD_.w))), l).rgb + textureLod(CLOUDS, fract(fma(u, vec2(-HOUR_.w), vec2(CLOUD_.w))), l).rgb) * h;
    }
    o = vec4(min((c.r + c.g + c.b) * (2.0 / 3.0), 1.9), h, 0.0, fma(HOUR_.x, -exp2(t * t * -1.442695), 1.0));
}
