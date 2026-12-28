#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define PASS 1
#define TAPS 5
#define BOX_TAPS 5
#define FRAG
// P3R temporal upscaler, version 2: two passes run by the runtime in place of the game's MainUpsampling dispatch.
//
//   PASS 1, at the input resolution: motion of the nearest surface, the scene tone-mapped, and the box the history has
//           to fit in. Writes one RGBA16F target (motion, uncovered, depth) and three R11G11B10F ones, the runtime's
//           own. The RGBA16F one is read again next frame, so it needs two copies used in turn.
//   PASS 2, at the output resolution: the current frame's samples around the output pixel, the history, the blend.
//           Writes the game's own output texture, which is also the next frame's history, so the runtime keeps none.
//           Sharpening comes after both (RCAS on display values): the picture is meant to be sharpened.
//
// Both read the game's uniform buffers as they are bound for the dispatch (bank 3: P, bank 4: VIEW; layout in
// gen_taau.py). Build: -D through a prelude (PASS 1|2, FRAG or a compute shader, TAPS, BOX_TAPS); see build2.py.
// Sources of the ideas: see p3r_taau.glsl.

#ifdef FRAG
#define OUT(N, NAME, FMT) layout (location = N) out vec4 NAME;
#define TEXEL ivec2(gl_FragCoord.xy)
#else
layout (local_size_x = 8, local_size_y = 8) in;
#define TEXEL ivec2(gl_GlobalInvocationID.xy)
#endif

layout (binding = 0, std140) uniform Pass { vec4 P[16]; };
layout (binding = 1, std140) uniform View { vec4 VIEW[160]; };

const vec3 LUMA = vec3(0.25, 0.5, 0.25);

// Tuned with tune_gl.py.
#ifndef A_STILL
#define A_STILL 0.3      // how much of the current frame a still pixel takes, at most
#define A_MOVE 0.35      // the same from 20 output pixels a frame on
#define FALL 9.0         // how fast that drops with the sample's distance from the output pixel: exp2(-FALL d2)
#define BOX_STILL 1.75   // half width of the history's box in standard deviations
#define BOX_MOVE 1.0
#endif

// Writing to R11G11B10F drops the bits that don't fit (17 of the mantissa for red and green, 18 for blue): every write
// darkens a little, and the history feeds on it. Adding to the value's bits first makes that a rounding: half a step for
// the nearest value, almost a whole one to round up, a random part of one to dither.
const uvec3 STEP = uvec3(0x20000u, 0x20000u, 0x40000u);
vec3 add_bits(vec3 c, uvec3 n) { return uintBitsToFloat(floatBitsToUint(c) + n); }

#if PASS == 1
// ------------------------------------------------------------------------------------------------- input resolution
layout (binding = 0) uniform sampler2D COLOR;       // linear scene colour
layout (binding = 1) uniform sampler2D DEPTH;       // reversed, point sampler
layout (binding = 2) uniform sampler2D VELOCITY;    // UE's encoding, point sampler
layout (binding = 3) uniform sampler2D EXPOSURE;
layout (binding = 4) uniform sampler2D STENCIL;
layout (binding = 5) uniform sampler2D BEFORE;      // last frame's o_motion, point sampler
#ifdef FRAG
OUT(0, o_motion, rgba16f)
OUT(1, o_color, r11f_g11f_b10f)
OUT(2, o_min, r11f_g11f_b10f)
OUT(3, o_max, r11f_g11f_b10f)
#else
layout (binding = 0, rgba16f) uniform writeonly image2D o_motion;
layout (binding = 1, r11f_g11f_b10f) uniform writeonly image2D o_color;
layout (binding = 2, r11f_g11f_b10f) uniform writeonly image2D o_min;
layout (binding = 3, r11f_g11f_b10f) uniform writeonly image2D o_max;
#endif

#define STAT(OX, OY)                                                                   \
    {                                                                                  \
        vec3 c = texelFetchOffset(COLOR, k, 0, ivec2(OX, OY)).rgb;                      \
        c *= 1.0 / fma(dot(c, LUMA), e, 1.0);                                          \
        m1 += c;                                                                       \
        m2 = fma(c, c, m2);                                                            \
        mn = min(mn, c);                                                               \
        mx = max(mx, c);                                                               \
    }

void main()
{
    ivec2 at = TEXEL;                                // relative to the input view
    ivec2 k = clamp(at + floatBitsToInt(P[4].xy), floatBitsToInt(P[4].xy) + 1, floatBitsToInt(P[4].zw) - 1);
    vec2 kuv = (vec2(k) + 0.5) * P[3].zw;

    vec4 g0 = textureGather(DEPTH, fma(vec2(-0.5), P[3].zw, kuv));
    vec4 g1 = textureGather(DEPTH, fma(vec2(0.5), P[3].zw, kuv));
    float left = max(g0.x, g0.w), up = max(g0.z, g0.w);
    float right = max(g1.z, g1.y), down = max(g1.x, g1.y);
    float z = max(g0.y, max(max(left, up), max(right, down)));
    // step(z, side) is 1 for the side that holds the nearest depth; nothing moves where K itself is the nearest.
    vec2 zo = (step(vec2(z), vec2(right, down)) - step(vec2(z), vec2(left, up))) * (1.0 - step(z, g0.y));

    vec2 uv = (vec2(at) + 0.5) * P[11].zw;
    vec2 screen = fma(uv, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec2 v = textureLod(VELOCITY, fma(zo, P[3].zw, kuv), 0.0).xy;
    vec3 prev = fma(VIEW[122].xyw, vec3(screen.x), fma(VIEW[123].xyw, vec3(screen.y), fma(VIEW[124].xyw, vec3(z), VIEW[125].xyw)));
    vec2 back = v.x > 0.0 ? fma(v, vec2(4.00801611), vec2(-2.00397754)) : screen - prev.xy * (1.0 / prev.z);

    vec2 px = back * P[7].xy;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);

    // Uncovered: where this surface was last frame, something clearly nearer stood in front of it. The farthest of the
    // four depths there, so that an edge next to the surface does not count. Depth is reversed: nearer = larger.
    // BEFORE has this frame's size and view; after a change of the dynamic resolution it is off by the ratio for one
    // frame, which the box still catches.
    vec2 puv = fma(screen - back, vec2(0.5, -0.5), vec2(0.5)) * P[11].xy / vec2(textureSize(BEFORE, 0));
    vec4 was = textureGather(BEFORE, puv, 3);
    float w0 = min(min(was.x, was.y), min(was.z, was.w));
    float fresh = clamp((w0 - z * 1.05) * (20.0 / max(z, 1e-6)), 0.0, 1.0);

    float e = texelFetch(EXPOSURE, ivec2(0), 0).x * VIEW[135].z;
    vec3 c0 = texelFetch(COLOR, k, 0).rgb;
    c0 *= 1.0 / fma(dot(c0, LUMA), e, 1.0);
    vec3 m1 = c0, m2 = c0 * c0, mn = c0, mx = c0;
    STAT(0, -1)
    STAT(-1, 0)
    STAT(1, 0)
    STAT(0, 1)
#if BOX_TAPS == 9
    STAT(-1, -1)
    STAT(1, -1)
    STAT(-1, 1)
    STAT(1, 1)
#endif
    vec3 mean = m1 * (1.0 / float(BOX_TAPS));
    vec3 dev = sqrt(abs(fma(m2, vec3(1.0 / float(BOX_TAPS)), -mean * mean)));
    // Wide for still pixels, one sigma when moving; half for what asks to be responsive (particles).
    float width = (floatBitsToUint(texelFetch(STENCIL, k, 0).y) & 8u) != 0u ? 0.5 : mix(BOX_STILL, BOX_MOVE, moving);
    vec3 bmin = max(mn, fma(dev, vec3(-width), mean));
    vec3 bmax = min(mx, fma(dev, vec3(width), mean));
    c0 = add_bits(c0, STEP / 2u);
    bmin = max(bmin, vec3(0.0));
    bmax = add_bits(bmax, STEP - 1u);
#ifdef FRAG
    o_motion = vec4(back, fresh, z);
    o_color = vec4(c0, 0.0);
    o_min = vec4(bmin, 0.0);
    o_max = vec4(bmax, 0.0);
#else
    imageStore(o_motion, at, vec4(back, fresh, z));
    imageStore(o_color, at, vec4(c0, 0.0));
    imageStore(o_min, at, vec4(bmin, 0.0));
    imageStore(o_max, at, vec4(bmax, 0.0));
#endif
}

#else
// ------------------------------------------------------------------------------------------------ output resolution
layout (binding = 0) uniform sampler2D MOTION;      // pass 1's four; their views start at texel 0
layout (binding = 1) uniform sampler2D TONED;       // bilinear
layout (binding = 2) uniform sampler2D BOXMIN;      // bilinear
layout (binding = 3) uniform sampler2D BOXMAX;      // bilinear
layout (binding = 4) uniform sampler2D HISTORY;     // bilinear
layout (binding = 5) uniform sampler2D EXPOSURE;
#ifdef FRAG
OUT(0, o_result, r11f_g11f_b10f)
#else
layout (binding = 0) uniform writeonly image2D o_result;
#endif

#if TAPS > 1
#define SAMPLE(OX, OY)                                                                 \
    {                                                                                  \
        vec3 c = texelFetchOffset(TONED, k, 0, ivec2(OX, OY)).rgb;                      \
        vec2 d = vec2(OX, OY) - ko;                                                    \
        float x2 = min(dot(d, d) * sharp2, 4.0);                                       \
        float a = fma(x2, 0.4, -1.0);                                                  \
        float b = fma(x2, 0.25, -1.0);                                                 \
        float w = fma(a * a, 1.5625, -0.5625) * (b * b);                               \
        sum = fma(c, vec3(w), sum);                                                    \
        wsum += w;                                                                     \
        mn = min(mn, c);                                                               \
        mx = max(mx, c);                                                               \
    }
#endif

void main()
{
    ivec2 at = TEXEL;                                // relative to the output view
#ifdef FRAG
    at -= ivec2(P[8].xy);                            // the viewport is the output rectangle inside the texture
#endif
    vec2 uv = (vec2(at) + 0.5) * P[7].zw;
    vec2 o = fma(uv, P[11].xy, P[12].xy);
    ivec2 k = clamp(ivec2(o), ivec2(1), ivec2(P[11].xy) - 2);
    vec2 ko = o - vec2(k) - 0.5;

    vec3 mo = texelFetch(MOTION, k, 0).xyz;
    vec2 back = mo.xy;
    vec2 hs = fma(uv, vec2(2.0, -2.0), vec2(-1.0, 1.0)) - back;
    // No usable history: a camera cut, outside the last picture, or just uncovered.
    bool cut = floatBitsToInt(P[0].z) != 0 || max(max(abs(hs.x), abs(hs.y)), mo.z * 2.0) >= 1.0;
    vec2 px = back * P[7].xy;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);

#if TAPS == 1
    // The nearest sample alone: over the jitter's frames the history puts the filter together. Where there is no
    // history, or the pixel moves, the bilinear one, so input pixels don't show as blocks.
    vec2 tsz = 1.0 / vec2(textureSize(TONED, 0));
    float d2 = dot(ko, ko);
    float wsum = exp2(-FALL * d2);
    vec3 cur = mix(texelFetch(TONED, k, 0).rgb, textureLod(TONED, o * tsz, 0.0).rgb, cut ? 1.0 : moving);
#else
    float s = cut ? P[12].z : fma(moving, 0.5 * P[12].z - 0.5, 1.0);
    float sharp2 = s * s;
    vec3 sum = vec3(0.0), mn = vec3(1e9), mx = vec3(0.0);
    float wsum = 0.0;
    SAMPLE(0, 0)
    SAMPLE(0, -1)
    SAMPLE(-1, 0)
    SAMPLE(1, 0)
    SAMPLE(0, 1)
#if TAPS == 9
    SAMPLE(-1, -1)
    SAMPLE(1, -1)
    SAMPLE(-1, 1)
    SAMPLE(1, 1)
#endif
    vec3 cur = clamp(sum * (1.0 / max(wsum, 1e-4)), mn, mx);
#endif

    float e = texelFetch(EXPOSURE, ivec2(0), 0).x * VIEW[135].z;
    vec2 hp = fma(clamp(fma(hs, P[2].xy, P[2].zw), P[6].xy, P[6].zw), P[5].xy, vec2(-0.5));
    vec2 hb = floor(hp);
    vec2 f = hp - hb;
    vec2 w0 = f * fma(f, fma(f, vec2(-0.5), vec2(1.0)), vec2(-0.5));
    vec2 w3 = f * f * fma(f, vec2(0.5), vec2(-0.5));
    vec2 w2 = f * fma(f, fma(f, vec2(-1.5), vec2(2.0)), vec2(0.5));
    vec2 w12 = 1.0 - w0 - w3;
    vec2 t12 = (hb + 0.5 + w2 * (1.0 / w12)) * P[5].zw;
    vec2 t0 = max((hb - 0.5) * P[5].zw, P[6].xy);
    vec2 t3 = min((hb + 2.5) * P[5].zw, P[6].zw);
    vec4 hw = vec4(w12.x * w0.y, w0.x * w12.y, w3.x * w12.y, w12.x * w3.y);
    float h0 = w12.x * w12.y;
    vec3 h = textureLod(HISTORY, t12, 0.0).rgb * h0;
    h = fma(textureLod(HISTORY, vec2(t12.x, t0.y), 0.0).rgb, hw.xxx, h);
    h = fma(textureLod(HISTORY, vec2(t0.x, t12.y), 0.0).rgb, hw.yyy, h);
    h = fma(textureLod(HISTORY, vec2(t3.x, t12.y), 0.0).rgb, hw.zzz, h);
    h = fma(textureLod(HISTORY, vec2(t12.x, t3.y), 0.0).rgb, hw.www, h);
    h = max(h * (P[0].x * (1.0 / (h0 + hw.x + hw.y + hw.z + hw.w))), vec3(0.0));
    h *= 1.0 / fma(dot(h, LUMA), e, 1.0);

    vec2 buv = o * (1.0 / vec2(textureSize(BOXMIN, 0)));
    vec3 hc = min(max(h, textureLod(BOXMIN, buv, 0.0).rgb), textureLod(BOXMAX, buv, 0.0).rgb);

    float near = clamp(wsum, 0.02, 1.0);
    vec3 moved = abs(h - hc);
    // Not the game's CurrentFrameWeight (P[0].y): Atlus sets 0.2, against ghosts its own TAA cannot avoid.
    float alpha = mix(A_STILL * near, A_MOVE, moving);
    alpha = max(alpha, clamp(2.0 * max(moved.x, max(moved.y, moved.z)), 0.0, 0.25) * near);
    vec3 col = cut ? cur : mix(hc, cur, alpha);
    col *= 1.0 / (1.0 - min(dot(col, LUMA) * e, 0.9998));

    // Interleaved gradient noise, moved along each frame.
    vec2 np = vec2(at) + float(floatBitsToInt(VIEW[144].y) & 7) * 5.588238;
    float noise = fract(52.9829189 * fract(dot(np, vec2(0.06711056, 0.00583715))));
    col = min(max(vec3(0.0), col), vec3(64000.0));
#ifdef HISTORY_11F           // an R11G11B10F history needs dithering, and shows it as grain in bright skies
    col = add_bits(col, uvec3(noise * vec3(STEP)));
#endif
#ifdef FRAG
    o_result = vec4(col, 0.0);
#else
    ivec2 pos = at + ivec2(P[8].xy);
    if (pos.x < int(P[8].z) && pos.y < int(P[8].w))
        imageStore(o_result, pos, vec4(col, 0.0));
#endif
}
#endif
