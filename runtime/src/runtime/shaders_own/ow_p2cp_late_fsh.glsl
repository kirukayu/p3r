#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define INNER 1
#define CLEAN 1
#define PLATE 1
#define KEEP_O 1
#define WATCH_LATE 1
// The upscaler's second pass (pass2_calm.glsl with CLEAN, and PLATE), the same numbers with fewer instructions on the way that most pixels take.
//   INNER       for the picture without its rim of 4 pixels: there none of the clamps to the view does anything (the rim is drawn by the old module)
//   WATCH_LATE  while the camera moves: the map of what is calm is asked only by a pixel that stands still
// Numbers that need all 32 bits come from the uniform block (K): in the code each is an instruction of its own.
layout (binding = 0) uniform sampler2D MOTION;      // point
layout (binding = 1) uniform sampler2D TONED;       // the input colour, bilinear
layout (binding = 2) uniform sampler2D BOXMIN;      // bilinear
layout (binding = 3) uniform sampler2D BOXMAX;      // bilinear
layout (binding = 4) uniform sampler2D HISTORY;     // bilinear
layout (binding = 5) uniform sampler2D TEXEL;       // the input colour, point
layout (binding = 6) uniform sampler2D WATCH;       // watch.glsl's, bilinear
#ifdef PLATE
layout (binding = 7) uniform sampler2D BEHIND;      // the world behind people in the last picture, bilinear
#endif
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS; };
layout (binding = 2, std140) uniform Fast
{
    vec4 INPUT, COLOUR, MORE, SHARE, PAST;
    vec4 K0;        // x: 0.008; y: 0.99; zw: half of 1 / the output's size
    vec4 K1;        // xy: 2.5 / the output's size; z: 0.04, LOCK_FIT; w: 0.02
    vec4 K2;        // x: 0.00583715; y: -0.5 / 1023; z: 0.3333; w: -0.3333
    vec4 K3;        // x: 0.9; y: 1; z: -LOCK_SOFT
};
layout (location = 0) out vec4 o_result;
layout (location = 1) out vec4 o_history;
#ifdef CLEAN
layout (location = 2) out vec4 o_clean;         // the picture once more: the interface is drawn over the first one
#endif
#define FALL 9.0
#define A_STILL 0.3
#define A_MOVE 0.35
#define LOCK_SOFT 0.6
#define EDGE_A 0.4
#define MORE_ 3.25
#define WIDE 0.5

float noise(vec2 fc) { return fma(fract(52.9829189 * fract(fma(fc.x, 0.06711056, fma(fc.y, K2.x, MORE.x)))), 1.0 / 1023.0, K2.y); }
float calm_at(vec2 u)
{
#ifdef INNER
    return textureLod(WATCH, vec2(u.x, (u.y + SHARE.z) * (1.0 / 32.0)), 0.0).y;
#else
    return textureLod(WATCH, vec2(u.x, (clamp(u.y, 0.5 / 99.0, 98.5 / 99.0) + SHARE.z) * (1.0 / 32.0)), 0.0).y;
#endif
}

#ifdef CLEAN
#define PUT(r_, c_, w_) o_result = vec4(r_, 1.0); o_history = vec4(c_ + noise(gl_FragCoord.xy), w_); o_clean = o_result;
#else
#define PUT(r_, c_, w_) o_result = vec4(r_, 1.0); o_history = vec4(c_ + noise(gl_FragCoord.xy), w_);
#endif

void main()
{
    vec2 fc = gl_FragCoord.xy, o = fma(fc, INPUT.xy, VIEW[152].zw);
#ifdef KEEP_O
#define O2 o
#else
#define O2 fma(gl_FragCoord.xy, INPUT.xy, VIEW[152].zw)      // (worked out anew: what is kept through the reads costs registers there)
#endif
#ifdef KEEP_AT
#define AT_B at
#else
#define AT_B (o2 * INPUT.zw)
#endif
#ifdef ONE_SIZE         // the scene's texture is as large as pass 1's targets
#define AT_C b
#else
#define AT_C (o2 * COLOUR.zw)
#endif
#ifdef INNER
    vec2 at = o * INPUT.zw;
#else
    vec2 oc = clamp(o, vec2(1.0), COLOUR.xy), at = oc * INPUT.zw;
#endif
    vec2 back = textureLod(MOTION, at, 0.0).xy;
#ifndef WATCH_LATE
    float calm = calm_at(fc * OUT_SIZE.zw);
#endif
#ifdef PLATE
    bool behind = abs(back.y) >= 4.0;               // people stood here, or right beside: the world's own memory instead of the picture's
    if (behind) back.y = (log2(abs(back.y)) - 2.0) * (back.y < 0.0 ? -1.0 / 6.0 : 1.0 / 6.0);
#endif
    vec2 px = back * OUT_SIZE.xy; float far_ = max(abs(px.x), abs(px.y));
#ifdef PLATE
    if (behind) far_ = 1.0;
#endif
    bool still = far_ < K0.x;
    if (still)
    {
        vec2 u = fc * OUT_SIZE.zw;
#ifdef WATCH_LATE
        float calm = calm_at(u);
#endif
        if (calm > K0.y)
        {
            // Nothing has happened here for a whole round of the jitter and more: the nearest sample, a little of it, and no box.
#ifdef INNER
            vec2 d = o - floor(o) - 0.5;
#ifndef ONE_SIZE
            at = o * COLOUR.zw;
#endif
#else
            vec2 d = o - floor(oc) - 0.5; at = oc * COLOUR.zw;
#endif
            vec2 a = u + K0.zw, b = u - K0.zw;
            vec4 q = textureLod(HISTORY, u, 0.0);
            vec3 c = textureLod(TEXEL, at, 0.0).rgb, n0 = textureLod(HISTORY, a, 0.0).rgb, n1 = textureLod(HISTORY, b, 0.0).rgb, n2 = textureLod(HISTORY, vec2(a.x, b.y), 0.0).rgb, n3 = textureLod(HISTORY, vec2(b.x, a.y), 0.0).rgb;
            float near = A_STILL / (1.0 + MORE_) * max(exp2(-FALL * dot(d, d)), K1.w);
            vec3 col = vec3(fma(c.x - q.x, near, q.x), fma(c.y - q.y, near, q.y), fma(c.z - q.z, near, q.z));
            vec3 r = clamp(fma(fma(vec3(n0.x + n1.x + n2.x + n3.x, n0.y + n1.y + n2.y + n3.y, n0.z + n1.z + n2.z + n3.z), vec3(-0.25), col), vec3(FLAGS.y * fma(q.w, K3.z, 1.0)), col), 0.0, 1.0);
            PUT(r, col, q.w)
        }
        else
        {
            vec2 e = fma(fma(px, vec2(-0.5, 0.5), fc), MORE.zw, vec2(-1.0));
            float edge = max(max(abs(e.x), abs(e.y)), FLAGS.x);
            if (edge >= 1.0) calm = 0.0;
            float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);
            // Nothing moves: the history lands on its own texels, one read is exact.
            vec4 q = textureLod(HISTORY, u, 0.0); vec3 h = q.rgb; float held = q.w;
            vec2 o2 = O2;
#ifdef INNER
            vec2 k2 = o2, b = AT_B, c_ = AT_C;
            vec4 lo = textureLod(BOXMIN, b, 0.0), hi = textureLod(BOXMAX, b, 0.0);
            vec3 soft = textureLod(TONED, c_, 0.0).rgb, cur = textureLod(TEXEL, c_, 0.0).rgb;
#else
            vec2 o3 = min(o2, COLOUR.xy + 0.5), b = o3 * INPUT.zw, k2 = min(max(o2, vec2(1.0)), COLOUR.xy);
            vec4 lo = textureLod(BOXMIN, b, 0.0), hi = textureLod(BOXMAX, b, 0.0);
            vec3 soft = textureLod(TONED, o3 * COLOUR.zw, 0.0).rgb, cur = textureLod(TEXEL, k2 * COLOUR.zw, 0.0).rgb;
#endif
            bool cut = edge >= 1.0;
            float lost = cut ? 0.0 : clamp(lo.w * 2.0, 0.0, 1.0);
            if (lost > 0.0) held = 0.0;
            float share = A_STILL; vec3 hc = min(max(h, lo.rgb), hi.rgb);
            if (calm > 0.0)
            {
                vec3 grow = (hi.rgb - lo.rgb) * (WIDE * calm); hc = min(max(h, lo.rgb - grow), hi.rgb + grow); share = A_STILL / fma(calm, MORE_, 1.0);
            }
            vec3 off = abs(h - hc);
            float most = max(off.x, max(off.y, off.z));
            // One frame of credit for each frame that fitted, so something that only passes by is not held on to.
            float left = hi.w > 0.25 && most < K1.z ? clamp(held + K2.z, 0.0, 1.0) : clamp(held - K2.z, 0.0, 1.0);
            if (held > 0.5) { hc = h; most = 0.0; }
            vec2 ko = o2 - floor(k2) - 0.5;
            float near = max(exp2(-FALL * dot(ko, ko)), K1.w);
            float m = cut ? 1.0 : fma(lost, 1.0 - moving, moving);
            cur = vec3(fma(soft.x - cur.x, m, cur.x), fma(soft.y - cur.y, m, cur.y), fma(soft.z - cur.z, m, cur.z));
            float alpha = mix(share * near, A_MOVE, moving);
            alpha = max(alpha, min(2.0 * most, 0.25) * near);
            alpha = mix(alpha, EDGE_A, lost);
            vec3 col = cut ? cur : fma(cur - hc, vec3(alpha), hc);
            // Sharpening for the picture only: away from the middle of the neighbourhood's box, not past it.
            float sharpen = FLAGS.y * (1.0 - lost) * fma(held, K3.z, 1.0);
            vec3 r = fma(fma(lo.rgb + hi.rgb, vec3(-0.5), col), vec3(sharpen), col);
            r = min(max(r, min(lo.rgb, col)), max(hi.rgb, col));
            if (calm > 0.0)
            {
                vec2 u = fma(gl_FragCoord.xy, OUT_SIZE.zw, K0.zw), v = fma(gl_FragCoord.xy, OUT_SIZE.zw, -K0.zw);
                vec3 a = textureLod(HISTORY, u, 0.0).rgb, b = textureLod(HISTORY, v, 0.0).rgb, c = textureLod(HISTORY, vec2(u.x, v.y), 0.0).rgb, d = textureLod(HISTORY, vec2(v.x, u.y), 0.0).rgb;
                a = vec3(a.x + b.x + c.x + d.x, a.y + b.y + c.y + d.y, a.z + b.z + c.z + d.z) * 0.25;
                r = mix(r, clamp(fma(col - a, vec3(sharpen), col), 0.0, 1.0), calm);
            }
            PUT(r, col, cut ? 0.0 : left)
        }
    }
    else
    {
        vec2 hp = fma(px, vec2(-0.5, 0.5), fc);   // this pixel in the last picture
        vec2 e = fma(hp, MORE.zw, vec2(-1.0));
        // No usable history: a camera cut, outside the last picture, or just uncovered (pass 1 sends those far out).
        float edge = max(max(abs(e.x), abs(e.y)), FLAGS.x);
        float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0), held;
        vec3 h;
#ifdef PLATE
        if (behind)
        {
            vec4 w = textureLod(BEHIND, hp * OUT_SIZE.zw, 0.0);
            if (w.a < K3.x) edge = 1.0;
            h = w.rgb * (2.0 - w.a); held = 0.0;
        }
        else
#endif
        {
            // Catmull-Rom in five reads: what is the same for a whole texel (t0, t3) and the halves of a texel are numbers of the block
            hp -= 0.5;
            vec2 hb = floor(hp), f = hp - hb, p = fma(-f, f, f), s = p * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s;
            vec2 t0 = hb * OUT_SIZE.zw, t12 = fma(fma(p * (0.4618 * 2.0), f - 0.5, f), OUT_SIZE.zw, t0 + K0.zw), t3 = fma(OUT_SIZE.zw, vec2(2.5), t0);
            t0 -= K0.zw;
            vec4 q = textureLod(HISTORY, t12, 0.0);
            vec3 a = textureLod(HISTORY, vec2(t12.x, t0.y), 0.0).rgb, b = textureLod(HISTORY, vec2(t0.x, t12.y), 0.0).rgb, c = textureLod(HISTORY, vec2(t3.x, t12.y), 0.0).rgb, d = textureLod(HISTORY, vec2(t12.x, t3.y), 0.0).rgb;
            held = q.w * clamp(fma(moving, -2.0, 1.0), 0.0, 1.0);          // the count travels with the picture; the faster it moves, the less it holds
            vec4 w = vec4(w12.x * w0.y, w0.x * w12.y, w3.x * w12.y, w12.x * w3.y);
            float w5 = w12.x * w12.y;
            h.x = fma(d.x, w.w, fma(c.x, w.z, fma(b.x, w.y, fma(a.x, w.x, q.x * w5))));
            h.y = fma(d.y, w.w, fma(c.y, w.z, fma(b.y, w.y, fma(a.y, w.x, q.y * w5))));
            h.z = fma(d.z, w.w, fma(c.z, w.z, fma(b.z, w.y, fma(a.z, w.x, q.z * w5))));
            h = fma(h, vec3(s.x * s.y), h);
        }
        vec2 o2 = O2;
#ifdef INNER
        vec2 k2 = o2, b = AT_B, c_ = AT_C;
        vec4 lo = textureLod(BOXMIN, b, 0.0), hi = textureLod(BOXMAX, b, 0.0);
        vec3 soft = textureLod(TONED, c_, 0.0).rgb, cur = textureLod(TEXEL, c_, 0.0).rgb;
#else
        vec2 o3 = min(o2, COLOUR.xy + 0.5), b = o3 * INPUT.zw, k2 = min(max(o2, vec2(1.0)), COLOUR.xy);
        vec4 lo = textureLod(BOXMIN, b, 0.0), hi = textureLod(BOXMAX, b, 0.0);
        vec3 soft = textureLod(TONED, o3 * COLOUR.zw, 0.0).rgb, cur = textureLod(TEXEL, k2 * COLOUR.zw, 0.0).rgb;
#endif
        bool cut = edge >= 1.0;
        float lost = cut ? 0.0 : clamp(lo.w * 2.0, 0.0, 1.0);
        if (lost > 0.0) held = 0.0;
        vec3 hc = min(max(h, lo.rgb), hi.rgb);
        vec3 off = abs(h - hc);
        float most = max(off.x, max(off.y, off.z));
        // One frame of credit for each frame that fitted, so something that only passes by is not held on to.
        float left = hi.w > 0.25 && most < K1.z ? clamp(held + K2.z, 0.0, 1.0) : clamp(held - K2.z, 0.0, 1.0);
        if (held > 0.5) { hc = h; most = 0.0; }
        vec2 ko = o2 - floor(k2) - 0.5;
        float near = max(exp2(-FALL * dot(ko, ko)), K1.w);
        float m = cut ? 1.0 : fma(lost, 1.0 - moving, moving);
        cur = vec3(fma(soft.x - cur.x, m, cur.x), fma(soft.y - cur.y, m, cur.y), fma(soft.z - cur.z, m, cur.z));
        float alpha = mix(A_STILL * near, A_MOVE, moving);
        alpha = max(alpha, min(2.0 * most, 0.25) * near);
        alpha = mix(alpha, EDGE_A, lost);
        vec3 col = cut ? cur : fma(cur - hc, vec3(alpha), hc);
        // Sharpening for the picture only: away from the middle of the neighbourhood's box, not past it.
        float sharpen = FLAGS.y * (1.0 - lost) * fma(held, K3.z, 1.0);
        vec3 r = fma(fma(lo.rgb + hi.rgb, vec3(-0.5), col), vec3(sharpen), col);
        r = min(max(r, min(lo.rgb, col)), max(hi.rgb, col));
        PUT(r, col, cut ? 0.0 : left)
    }
}
