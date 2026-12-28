#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define PASS 2
#define TAPS 1
#define BOX_TAPS 5
#define FRAG
#define SHARP FLAGS.y
#define SHARP_ROOM 0.0
#define LOCK 1
#define RIDGE 0.04
#define LOCK_FIT 0.04
#define KEEP 1.0
#define LOCK_SOFT 0.6
#define LOCK_MOVE 2.0
#define LOCK_UP 0.5
#define LATE 1
#define SLIM 1
#define EDGE 1.0
#define EDGE_A 0.4
// P3R temporal upscaler, version 3: after the tone mapper, in place of FXAA and FUpscalePS (v3-after-tonemap.md).
// Written by make_v3.py from version 2. Everything is in display values: no exposure, no tone mapping.
//
//   PASS 1, at the input resolution: motion of the nearest surface, the colour, the box the history has to fit in.
//           One RGBA16F target (motion, uncovered, depth; two used in turn) and two RGB10A2 (box).
//   PASS 2, at the output resolution: o_result is shown, o_history is our own history for the next frame.
//
// VIEW is the game's View buffer of the frame's main view: 122..125 ClipToPrevClip (columns), 129.xy the view's first texel,
// 130 its size and inverse, 132 the scene textures' size and inverse, 144.y the frame index, 152.zw the jitter in input
// pixels (read off exp137's frame). The rest comes from the runtime in Ours.

#ifdef FRAG
#define OUT(N, NAME, FMT) layout (location = N) out vec4 NAME;
#define TEXEL ivec2(gl_FragCoord.xy)
#else
layout (local_size_x = 8, local_size_y = 8) in;
#define TEXEL ivec2(gl_GlobalInvocationID.xy)
#endif

layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours
{
    vec4 OUT_SIZE;      // the output's size and its inverse
    vec4 FLAGS;         // x != 0: no usable history (first frame, camera cut, the frame before did not run these passes)
};

const vec3 LUMA = vec3(0.25, 0.5, 0.25);

// Tuned with tune_gl.py.
#ifndef A_STILL
#define A_STILL 0.3      // how much of the current frame a still pixel takes, at most
#define A_MOVE 0.35      // the same from 20 output pixels a frame on
#define FALL 9.0         // how fast that drops with the sample's distance from the output pixel: exp2(-FALL d2)
#define BOX_STILL 1.75   // half width of the history's box in standard deviations
#define BOX_MOVE 1.0
#endif

#if PASS == 1
// ------------------------------------------------------------------------------------------------- input resolution
layout (binding = 0) uniform sampler2D COLOR;       // display values after the tone mapper
layout (binding = 1) uniform sampler2D DEPTH;       // reversed, point sampler
layout (binding = 2) uniform sampler2D VELOCITY;    // UE's encoding, point sampler
layout (binding = 4) uniform sampler2D STENCIL;
layout (binding = 5) uniform sampler2D BEFORE;      // last frame's o_motion, point sampler
#ifdef SLIM
OUT(0, o_motion, rg16f)
OUT(3, o_depth, r16f)
#else
OUT(0, o_motion, rgba16f)
#endif
OUT(1, o_min, rgb10_a2)
OUT(2, o_max, rgb10_a2)
#ifdef FG
// Frame generation (notes/framegen, goes with SLIM): every texel also marks the cell where its surface was at the made picture's
// time, FLAGS.z of the motion (NDC to view, so half of what is left to this picture's time) back; the nearest surface wins. 14 bits depth (a half
// float's), 1: this picture has it (0: only the last one, fg_older.glsl), the way from the cell to the texel, x + 256 (9 bits) and y + 128 (8).
// FG 2: two made pictures, the second one's time is FLAGS.w back.
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
#if FG > 1
layout (binding = 1, r32ui) uniform coherent uimage2D MID2;
#endif
#endif

#define STAT(C, OX, OY)                                      \
    vec3 C = texelFetchOffset(COLOR, k, 0, ivec2(OX, OY)).rgb; \
    m1 += C;                                                 \
    m2 = fma(C, C, m2);                                      \
    mn = min(mn, C);                                         \
    mx = max(mx, C);

#ifdef BORROW
// An outline that writes no motion lies right beside its body, at nearly the same depth: it takes the body's. The wall behind it is far away in depth.
vec2 borrow(vec2 v, ivec2 k, float d)
{
    if (v.x > 0.0)
        return v;
    const ivec2 o[8] = ivec2[8](ivec2(0, -1), ivec2(-1, 0), ivec2(1, 0), ivec2(0, 1), ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1), ivec2(1, 1));
    for (int r = 1; r <= BORROW; r++)
        for (int i = 0; i < 8; i++)
        {
            ivec2 q = clamp(k + o[i] * r, ivec2(0), ivec2(VIEW[130].xy) - 1);
            vec2 w = texelFetch(VELOCITY, q, 0).xy;
            if (w.x > 0.0 && abs(texelFetch(DEPTH, q, 0).x - d) < 0.05 * d)
                return w;
        }
    return v;
}
#endif

void main()
{
    ivec2 at = TEXEL;                                // relative to the input view
    ivec2 k = clamp(at, ivec2(1), ivec2(VIEW[130].xy) - 2) + ivec2(VIEW[129].xy);
    vec2 kuv = (vec2(k) + 0.5) * VIEW[132].zw;

    vec4 g0 = textureGather(DEPTH, fma(vec2(-0.5), VIEW[132].zw, kuv));
    vec4 g1 = textureGather(DEPTH, fma(vec2(0.5), VIEW[132].zw, kuv));
    float left = max(g0.x, g0.w), up = max(g0.z, g0.w);
    float right = max(g1.z, g1.y), down = max(g1.x, g1.y);
    float z = max(g0.y, max(max(left, up), max(right, down)));
    // step(z, side) is 1 for the side that holds the nearest depth; nothing moves where K itself is the nearest.
    vec2 zo = (step(vec2(z), vec2(right, down)) - step(vec2(z), vec2(left, up))) * (1.0 - step(z, g0.y));

    vec2 uv = (vec2(at) + 0.5) * VIEW[130].zw;
    vec2 screen = fma(uv, vec2(2.0, -2.0), vec2(-1.0, 1.0));
#ifdef EDGE
    vec2 v0 = texelFetch(VELOCITY, k, 0).xy;
#ifdef BORROW
    v0 = borrow(v0, k, g0.y);
#endif
    vec3 prev0 = fma(VIEW[122].xyw, vec3(screen.x), fma(VIEW[123].xyw, vec3(screen.y), fma(VIEW[124].xyw, vec3(g0.y), VIEW[125].xyw)));
    vec2 back0 = v0.x > 0.0 ? fma(v0, vec2(4.00801611), vec2(-2.00397754)) : screen - prev0.xy * (1.0 / prev0.z);
#endif
    vec2 v = textureLod(VELOCITY, fma(zo, VIEW[132].zw, kuv), 0.0).xy;
#ifdef BORROW
    v = borrow(v, k + ivec2(zo), z);
#endif
    vec3 prev = fma(VIEW[122].xyw, vec3(screen.x), fma(VIEW[123].xyw, vec3(screen.y), fma(VIEW[124].xyw, vec3(z), VIEW[125].xyw)));
    vec2 back = v.x > 0.0 ? fma(v, vec2(4.00801611), vec2(-2.00397754)) : screen - prev.xy * (1.0 / prev.z);

    vec2 px = back * OUT_SIZE.xy;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);
#ifdef EDGE
    vec2 apart = (back0 - back) * OUT_SIZE.xy;
    float edge = dot(apart, apart) > EDGE * EDGE ? 1.0 : 0.0;
#endif

    // Uncovered: where this surface was last frame, something clearly nearer stood in front of it. The farthest of the
    // four depths there, so that an edge next to the surface does not count. Depth is reversed: nearer = larger.
    // BEFORE has this frame's size and view; after a change of the dynamic resolution it is off by the ratio for one
    // frame, which the box still catches.
    vec2 puv = fma(screen - back, vec2(0.5, -0.5), vec2(0.5)) * VIEW[130].xy / vec2(textureSize(BEFORE, 0));
#ifdef SLIM
    vec4 was = textureGather(BEFORE, puv);
#else
    vec4 was = textureGather(BEFORE, puv, 3);
#endif
    float w0 = min(min(was.x, was.y), min(was.z, was.w));
    float fresh = clamp((w0 - z * 1.05) * (20.0 / max(z, 1e-6)), 0.0, 1.0);

    vec3 c0 = texelFetch(COLOR, k, 0).rgb;
    vec3 m1 = c0, m2 = c0 * c0, mn = c0, mx = c0;
    STAT(cu, 0, -1)
    STAT(cl, -1, 0)
    STAT(cr, 1, 0)
    STAT(cd, 0, 1)
#if BOX_TAPS == 9
    STAT(c5, -1, -1)
    STAT(c6, 1, -1)
    STAT(c7, -1, 1)
    STAT(c8, 1, 1)
#endif
    vec3 mean = m1 * (1.0 / float(BOX_TAPS));
    vec3 dev = sqrt(abs(fma(m2, vec3(1.0 / float(BOX_TAPS)), -mean * mean)));
    // Wide for still pixels, one sigma when moving; half for what asks to be responsive (particles).
    bool answer = (floatBitsToUint(texelFetch(STENCIL, k, 0).y) & 8u) != 0u;
    float width = answer ? 0.5 : mix(BOX_STILL, BOX_MOVE, moving);
    vec3 bmin = max(mn, fma(dev, vec3(-width), mean));
    vec3 bmax = min(mx, fma(dev, vec3(width), mean));
#ifdef SLIM
#ifdef FG
    // Uncovered texels keep their motion, x in a range pass 2 takes for "no history" (4 and up), as 8.0 below.
    float far_x = exp2(fma(min(abs(back.x), 2.2), 6.0, 2.0));
    o_motion = vec4(fresh >= 0.5 ? (back.x < 0.0 ? -far_x : far_x) : back.x, back.y, 0.0, 0.0);
    vec2 path = back * vec2(-VIEW[130].x, VIEW[130].y), here = vec2(at) + 0.5 - VIEW[152].zw;
    uint mark = (packHalf2x16(vec2(z, 0.0)) << 18) | 0x20000u;
    ivec2 cell = ivec2(floor(fma(path, FLAGS.zz, here))), way = at - cell;
    if (abs(way.x) < 256 && abs(way.y) < 128) imageAtomicMax(MID, cell, mark | uint((way.x + 256) << 8) | uint(way.y + 128));
#if FG > 1
    cell = ivec2(floor(fma(path, FLAGS.ww, here))); way = at - cell;
    if (abs(way.x) < 256 && abs(way.y) < 128) imageAtomicMax(MID2, cell, mark | uint((way.x + 256) << 8) | uint(way.y + 128));
#endif
#else
    o_motion = vec4(fresh >= 0.5 ? vec2(8.0) : back, 0.0, 0.0);
#endif
    o_depth = vec4(z);
#else
    o_motion = vec4(back, fresh, z);
#endif
#ifdef EDGE
    o_min = vec4(bmin, edge);
#else
    o_min = vec4(bmin, 0.0);
#endif
#ifdef LOCK
    float l0 = dot(c0, LUMA);
    vec2 a0 = vec2(dot(cl, LUMA), dot(cu, LUMA)) - l0, a1 = vec2(dot(cr, LUMA), dot(cd, LUMA)) - l0;
    // Both neighbours across the line differ the same way.
    vec2 ridge = max(min(a0, a1), min(-a0, -a1));
    o_max = vec4(bmax, (max(ridge.x, ridge.y) > RIDGE && !answer) ? 1.0 : 0.0);
#else
    o_max = vec4(bmax, 0.0);
#endif
}

#else
// ------------------------------------------------------------------------------------------------ output resolution
layout (binding = 0) uniform sampler2D MOTION;      // pass 1's four; their views start at texel 0
layout (binding = 1) uniform sampler2D TONED;       // the input colour itself, bilinear
layout (binding = 2) uniform sampler2D BOXMIN;      // bilinear
layout (binding = 3) uniform sampler2D BOXMAX;      // bilinear
layout (binding = 4) uniform sampler2D HISTORY;     // last frame's o_history, bilinear
OUT(0, o_result, rgb10_a2)
OUT(1, o_history, rgb10_a2)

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
    ivec2 at = TEXEL;
    vec2 uv = (vec2(at) + 0.5) * OUT_SIZE.zw;
    vec2 o = fma(uv, VIEW[130].xy, VIEW[152].zw);
    ivec2 k = clamp(ivec2(o), ivec2(1), ivec2(VIEW[130].xy) - 2);
    vec2 ko = o - vec2(k) - 0.5;

#ifdef SLIM
    vec2 back = texelFetch(MOTION, k, 0).xy;
    vec2 hs = fma(uv, vec2(2.0, -2.0), vec2(-1.0, 1.0)) - back;
    // No usable history: a camera cut, outside the last picture, or just uncovered.
    bool cut = FLAGS.x != 0.0 || max(abs(hs.x), abs(hs.y)) >= 1.0;
#else
    vec3 mo = texelFetch(MOTION, k, 0).xyz;
    vec2 back = mo.xy;
    vec2 hs = fma(uv, vec2(2.0, -2.0), vec2(-1.0, 1.0)) - back;
    // No usable history: a camera cut, outside the last picture, or just uncovered.
    bool cut = FLAGS.x != 0.0 || max(max(abs(hs.x), abs(hs.y)), mo.z * 2.0) >= 1.0;
#endif
    vec2 px = back * OUT_SIZE.xy;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);

#ifndef LATE
#if TAPS == 1
    // The nearest sample alone: over the jitter's frames the history puts the filter together. Where there is no
    // history, or the pixel moves, the bilinear one, so input pixels don't show as blocks.
    vec2 tsz = 1.0 / vec2(textureSize(TONED, 0));
    float d2 = dot(ko, ko);
    float wsum = exp2(-FALL * d2);
    vec3 soft = textureLod(TONED, o * tsz, 0.0).rgb;
    vec3 cur = mix(texelFetch(TONED, k, 0).rgb, soft, cut ? 1.0 : moving);
#else
    float s = cut ? (OUT_SIZE.x * VIEW[130].z) : fma(moving, 0.5 * (OUT_SIZE.x * VIEW[130].z) - 0.5, 1.0);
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

#else
    float d2 = dot(ko, ko);
#endif
    vec2 huv = fma(hs, vec2(0.5, -0.5), vec2(0.5));
    vec2 hp = fma(huv, OUT_SIZE.xy, vec2(-0.5));
    vec2 near_texel = abs(hp - round(hp));
    vec3 h;
    float held = 0.0;
    if (max(near_texel.x, near_texel.y) < 0.004)
    {
        // Nothing moves: the history lands on its own texels, one read is exact.
        vec4 q = textureLod(HISTORY, huv, 0.0);
        h = q.rgb;
        held = q.w;
    }
    else
    {
        vec2 hb = floor(hp);
        vec2 f = hp - hb;
        vec2 w0 = f * fma(f, fma(f, vec2(-0.5), vec2(1.0)), vec2(-0.5));
        vec2 w3 = f * f * fma(f, vec2(0.5), vec2(-0.5));
        vec2 w2 = f * fma(f, fma(f, vec2(-1.5), vec2(2.0)), vec2(0.5));
        vec2 w12 = 1.0 - w0 - w3;
        vec2 t12 = (hb + 0.5 + w2 * (1.0 / w12)) * OUT_SIZE.zw;
        vec2 t0 = (hb - 0.5) * OUT_SIZE.zw;
        vec2 t3 = (hb + 2.5) * OUT_SIZE.zw;
        vec4 hw = vec4(w12.x * w0.y, w0.x * w12.y, w3.x * w12.y, w12.x * w3.y);
        float h0 = w12.x * w12.y;
#ifdef LOCK_MOVE
        // The count travels with the picture; the faster it moves, the less it holds.
        vec4 q = textureLod(HISTORY, t12, 0.0);
        h = q.rgb * h0;
        held = q.w * clamp(1.0 - moving * LOCK_MOVE, 0.0, 1.0);
#else
        h = textureLod(HISTORY, t12, 0.0).rgb * h0;
#endif
        h = fma(textureLod(HISTORY, vec2(t12.x, t0.y), 0.0).rgb, hw.xxx, h);
        h = fma(textureLod(HISTORY, vec2(t0.x, t12.y), 0.0).rgb, hw.yyy, h);
        h = fma(textureLod(HISTORY, vec2(t3.x, t12.y), 0.0).rgb, hw.zzz, h);
        h = fma(textureLod(HISTORY, vec2(t12.x, t3.y), 0.0).rgb, hw.www, h);
        h = max(h * (1.0 / (h0 + hw.x + hw.y + hw.z + hw.w)), vec3(0.0));
    }

    vec2 buv = o * (1.0 / vec2(textureSize(BOXMIN, 0)));
    vec4 lo4 = textureLod(BOXMIN, buv, 0.0);
    vec3 lo = lo4.rgb;
#ifdef EDGE
    float lost = cut ? 0.0 : clamp(lo4.w * 2.0, 0.0, 1.0);
    if (lost > 0.0) held = 0.0;
#endif
    vec4 hi4 = textureLod(BOXMAX, buv, 0.0);
    vec3 hi = hi4.rgb;
    vec3 hc = min(max(h, lo), hi);
#ifdef LOCK
    vec3 off = abs(h - hc);
    // Marked and fitting: three more frames. Otherwise one fewer.
#ifdef LOCK_UP
    // One frame of credit for each frame that fitted, so something that only passes by is not held on to.
    float left = clamp((hi4.w > 0.25 && max(off.x, max(off.y, off.z)) < LOCK_FIT) ? held + 0.3333 : held - 0.3333, 0.0, 1.0);
    if (held > LOCK_UP) hc = mix(hc, h, KEEP);
#else
    float left = (hi4.w > 0.25 && max(off.x, max(off.y, off.z)) < LOCK_FIT) ? 1.0 : max(held - 0.3333, 0.0);
    if (held > 0.2) hc = mix(hc, h, KEEP);
#endif
#endif

#ifdef LATE
#if TAPS == 1
    // The nearest sample alone: over the jitter's frames the history puts the filter together. Where there is no
    // history, or the pixel moves, the bilinear one, so input pixels don't show as blocks.
    vec2 tsz = 1.0 / vec2(textureSize(TONED, 0));
    ivec2 k2 = ivec2(clamp(o, vec2(1.0), VIEW[130].xy - 2.0));         // k again, in a form the compiler does not keep
    float wsum = exp2(-FALL * d2);
    vec3 soft = textureLod(TONED, o * tsz, 0.0).rgb;
    vec3 cur = mix(texelFetch(TONED, k2, 0).rgb, soft, cut ? 1.0 : moving);
#else
    float s = cut ? (OUT_SIZE.x * VIEW[130].z) : fma(moving, 0.5 * (OUT_SIZE.x * VIEW[130].z) - 0.5, 1.0);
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

#endif
    float near = clamp(wsum, 0.02, 1.0);
#ifdef EDGE
    cur = mix(cur, soft, lost);
#endif
    vec3 moved = abs(h - hc);
    float alpha = mix(A_STILL * near, A_MOVE, moving);
    alpha = max(alpha, clamp(2.0 * max(moved.x, max(moved.y, moved.z)), 0.0, 0.25) * near);
#ifdef EDGE
    alpha = mix(alpha, EDGE_A, lost);
#endif
    vec3 col = cut ? cur : mix(hc, cur, alpha);
#ifdef SHARP
    // Sharpening for the picture only, the history stays as it is: away from the middle of the neighbourhood's box, not past it by
    // more than a little. No extra reads.
    float sharpen = SHARP;
#ifdef EDGE
    sharpen *= 1.0 - lost;
#endif
#ifdef LOCK
    // The box of a held line comes and goes with the jitter, so it is no measure there.
    sharpen *= 1.0 - LOCK_SOFT * held;
#endif
    vec3 mid = (lo + hi) * 0.5, room = (hi - lo) * SHARP_ROOM;
    o_result = vec4(clamp(fma(col - mid, vec3(sharpen), col), min(lo, col) - room, max(hi, col) + room), 1.0);
#else
    o_result = vec4(col, 1.0);
#endif

    // The history keeps 10 bits: a random part of a step, moved along each frame, so that slow blends don't stick.
    vec2 np = vec2(at) + float(floatBitsToInt(VIEW[144].y) & 7) * 5.588238;
    float noise = fract(52.9829189 * fract(dot(np, vec2(0.06711056, 0.00583715))));
#ifdef LOCK
    o_history = vec4(col + (noise - 0.5) * (1.0 / 1023.0), cut ? 0.0 : left);
#else
    o_history = vec4(col + (noise - 0.5) * (1.0 / 1023.0), 1.0);
#endif
}
#endif
