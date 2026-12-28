#version 460
#define N 5
// P3R fork, gpu_box_blur, pass 2 of 2, into the game's own target: pass 1's sums along the column, then what the game's shader does
// with the mean of its square: mixed with the sharp picture by the distance from the middle.
layout (binding = 0) uniform sampler2D ROWS; // pass 1's target, the game's sampler
layout (binding = 1) uniform sampler2D SRC;  // the game's texture, the game's sampler
layout (std140, binding = 0) uniform Box
{
    precise vec4 STEP;
    precise vec4 SIZE;  // z: 1 / the radius (the material's), w: its hardness
    precise vec4 VIEW;  // the game's c3[0]: the view's place in the texture (first, size)
    precise vec4 PIX;   // c3[1]: the view's first pixel, 1 / its size
    precise vec4 EDGE;  // as in pass 1
    precise vec4 ROW;   // xy: the game's texture's size / pass 1's target's, z: the last place read in that one
};
layout (location = 0) out vec4 o_color;

void main()
{
    vec2 at = gl_FragCoord.xy * STEP.zw;
    float x = at.x * ROW.x;
    vec4 sum = vec4(0.0);
#ifdef N
#define READ(I) { precise float v = fma(float(I), STEP.y, at.y); if (!(v < 0.0 || v > EDGE.y)) sum += textureLod(ROWS, vec2(x, min(min(v, EDGE.w) * ROW.y, ROW.z)), 0.0); }
    READ(-5) READ(-4) READ(-3) READ(-2) READ(-1) READ(0) READ(1) READ(2) READ(3) READ(4) READ(5)
#else
    for (float i = -SIZE.x; i <= SIZE.x; i += 1.0)
    {
        precise float v = fma(i, STEP.y, at.y);
        if (!(v < 0.0 || v > EDGE.y))
            sum += textureLod(ROWS, vec2(x, min(min(v, EDGE.w) * ROW.y, ROW.z)), 0.0);
    }
#endif
    vec3 mean = sum.rgb * (1.0 / sum.a);
    precise vec2 p = (gl_FragCoord.xy - PIX.xy) * PIX.zw;
    vec3 sharp = textureLod(SRC, fma(p, VIEW.zw, VIEW.xy), 0.0).rgb;
    precise vec2 c = p - 0.5;
    precise float d = fma(-sqrt(dot(c, c)), SIZE.z, 1.0);
    precise float k = d * SIZE.w;
    float keep = d > 9.99999975E-06 ? 1.0 - exp2(-(k * k * 1.44269514)) : 0.0;
    o_color = vec4(max(vec3(0.0), fma(vec3(keep), sharp - mean, mean)), 1.0);
}
