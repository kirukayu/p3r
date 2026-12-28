#version 460
#define N 5
// P3R fork, gpu_box_blur (notes/box_blur), pass 1 of 2: for every texel of the picture that pass 2 can read, the sum of the
// game's reads along its row, a (2N + 1)th of it, into an RGBA16_Unorm target; alpha: how many of them count, in the same unit.
// The game's shader (MM_EN_P_FLD_GaussianBlur, 33ee9bcf486c6486) reads the whole square for every pixel. A bilinear read is a mix
// along x and then one along y, so the square's sum is a sum along the column over sums along the rows.
layout (binding = 0) uniform sampler2D SRC; // the game's texture with the game's own sampler
layout (std140, binding = 0) uniform Box
{
    precise vec4 STEP;  // xy: from one read to the next (1 / view size), zw: a texel (1 / buffer size)
    precise vec4 SIZE;  // x: N, y: 1 / (2N + 1)
    precise vec4 VIEW;
    precise vec4 PIX;
    precise vec4 EDGE;  // xy: a read past it does not count (the game's: 1), zw: the last place read (the game's: no limit)
};
layout (location = 0) out vec4 o_sum;

void main()
{
    vec2 at = gl_FragCoord.xy * STEP.zw;
    vec4 sum = vec4(0.0);
#ifdef N
#define READ(I) { precise float u = fma(float(I), STEP.x, at.x); if (!(u < 0.0 || u > EDGE.x)) sum += vec4(textureLod(SRC, vec2(min(u, EDGE.z), at.y), 0.0).rgb, 1.0); }
    READ(-5) READ(-4) READ(-3) READ(-2) READ(-1) READ(0) READ(1) READ(2) READ(3) READ(4) READ(5)
#else
    for (float i = -SIZE.x; i <= SIZE.x; i += 1.0)
    {
        precise float u = fma(i, STEP.x, at.x);
        if (!(u < 0.0 || u > EDGE.x))
            sum += vec4(textureLod(SRC, vec2(min(u, EDGE.z), at.y), 0.0).rgb, 1.0);
    }
#endif
    o_sum = sum * SIZE.y;
}
