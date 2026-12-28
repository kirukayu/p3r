#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define PLATE 1
#define LAYERS 1
#define MINE 1
// The upscaler's second pass (../p3r_taau3.glsl, PASS 2 with TAPS 1, SHARP, LOCK, LOCK_MOVE 2, LOCK_UP 0.5, LATE, SLIM, EDGE), written for the machine (sf230): the same
// picture (same_gl.py), fewer steps.  Every pixel used to ask for two textures' sizes, divide by them and turn whole numbers into floats and back nineteen times; all of that
// runs at a quarter of the speed of a multiplication.  What is the same for the whole picture the runtime works out once (Fast).
layout (binding = 0) uniform sampler2D MOTION;      // point
layout (binding = 1) uniform sampler2D TONED;       // the input colour, bilinear
layout (binding = 2) uniform sampler2D BOXMIN;      // bilinear
layout (binding = 3) uniform sampler2D BOXMAX;      // bilinear
layout (binding = 4) uniform sampler2D HISTORY;     // bilinear
layout (binding = 5) uniform sampler2D TEXEL;       // the input colour, point
layout (binding = 6) uniform sampler2D WATCH;       // watch.glsl's, bilinear
#ifdef PLATE
#ifndef BEHIND_UNIT
#define BEHIND_UNIT 7
#endif
layout (binding = BEHIND_UNIT) uniform sampler2D BEHIND;      // the world behind people in the last picture (../plate), bilinear
#endif
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS; };      // FLAGS.x: no usable history, .y: the sharpening's strength
layout (binding = 2, std140) uniform Fast
{
    vec4 INPUT;     // xy: the view's size over the output's; zw: 1 / the size of pass 1's targets
    vec4 COLOUR;    // xy: the view's size less 1.001; zw: 1 / the colour texture's size
    vec4 MORE;      // x: the noise's shift in this frame; zw: 2 / the output's size
    vec4 SHARE;     // z: this frame's place among WATCH's 32
};
#ifdef LIGHT
// Frame generation's map of the light that has no depth (../../framegen/README.md, sf255): one pixel in 8x8 leaves behind how much brighter this picture is than the last one at the same surface, and whether both
// show it. Both are here anyway; a pass of its own had to fetch them again, 0.7 ms.
layout (binding = 0, rgba16f) writeonly uniform image2D LIGHT_MAP;
void light(vec3 d, float both)
{
    vec2 g = fract(gl_FragCoord.xy * 0.125) - 0.5625;
    if (max(abs(g.x), abs(g.y)) < 0.01) imageStore(LIGHT_MAP, ivec2(gl_FragCoord.xy * 0.125), vec4(d, both));
}
#else
#define light(d, both)
#endif
layout (location = 0) out vec4 o_result;
layout (location = 1) out vec4 o_history;
#ifdef CLEAN
layout (location = 2) out vec4 o_clean;         // (sf275) the picture once more: the interface is drawn over the first one
#endif
#define FALL 9.0
#define A_STILL 0.3
#define A_MOVE 0.35
#define LOCK_FIT 0.04
#ifndef CREDIT
#define CREDIT 0.3333
#endif
#ifndef CREDIT_ANY
#define CREDIT_ANY false
#endif
#define LOCK_SOFT 0.6
#define EDGE_A 0.4
// The calm picture (sf239; README.md): where nothing at all has happened for a while (watch.glsl counts), every new sample counts less, the more there are; the box, which is of one frame's samples and goes with the
// jitter, is held looser and at last not asked; and the sharpening takes the picture off its own history, not off that box.
#define MORE_ 3.25        // a sample's share after 31 frames: A_STILL / (1 + MORE_)
#define WIDE 0.5
#define REACH_ 0.5

// The history keeps 10 bits: a random part of a step, moved along each frame, so that slow blends don't stick.
float noise(vec2 fc) { return fma(fract(52.9829189 * fract(fma(fc.x, 0.06711056, fma(fc.y, 0.00583715, MORE.x)))), 1.0 / 1023.0, -0.5 / 1023.0); }

// The history's mean around a pixel that stands still. (Component by component: the compiler carries a read whose result is used once to that place, and the GPU would wait for each of them alone.)
vec3 around(vec2 fc)
{
    vec2 u = fma(fc, OUT_SIZE.zw, OUT_SIZE.zw * REACH_), v = fma(fc, OUT_SIZE.zw, OUT_SIZE.zw * -REACH_);
    vec3 a = textureLod(HISTORY, u, 0.0).rgb, b = textureLod(HISTORY, v, 0.0).rgb, c = textureLod(HISTORY, vec2(u.x, v.y), 0.0).rgb, d = textureLod(HISTORY, vec2(v.x, u.y), 0.0).rgb;
    return vec3(a.x + b.x + c.x + d.x, a.y + b.y + c.y + d.y, a.z + b.z + c.z + d.z) * 0.25;
}

void main()
{
    vec2 fc = gl_FragCoord.xy, o = fma(fc, INPUT.xy, VIEW[152].zw), oc = clamp(o, vec2(1.0), COLOUR.xy);
    // Reads that do not need each other stand next to each other: the GPU sends them off together and waits once.
    vec2 u = fc * OUT_SIZE.zw, back = textureLod(MOTION, oc * INPUT.zw, 0.0).xy;
    float calm = textureLod(WATCH, vec2(u.x, (clamp(u.y, 0.5 / 99.0, 98.5 / 99.0) + SHARE.z) * (1.0 / 32.0)), 0.0).y;
#ifdef PLATE
    bool behind = abs(back.y) >= 4.0;               // people stood here, or right beside: the world's own memory instead of the picture's
    if (behind) back.y = (log2(abs(back.y)) - 2.0) * (back.y < 0.0 ? -1.0 / 6.0 : 1.0 / 6.0);
#endif
    vec2 px = back * OUT_SIZE.xy, hp = fma(px, vec2(-0.5, 0.5), fc);   // hp: this pixel in the last picture
    bool still = max(abs(px.x), abs(px.y)) < 0.008;
#ifdef PLATE
    if (behind) { still = false; calm = 0.0; }
#endif
    if (still && calm > 0.99)
    {
        // Nothing has happened here for a whole round of the jitter and more: the nearest sample, a little of it, and no box.
        vec2 k = min(max(o, vec2(1.0)), COLOUR.xy), d = o - floor(k) - 0.5, r = OUT_SIZE.zw * REACH_;
        vec4 q = textureLod(HISTORY, u, 0.0);
        vec3 c = textureLod(TEXEL, k * COLOUR.zw, 0.0).rgb, n0 = textureLod(HISTORY, u + r, 0.0).rgb, n1 = textureLod(HISTORY, u - r, 0.0).rgb, n2 = textureLod(HISTORY, vec2(u.x + r.x, u.y - r.y), 0.0).rgb;
        vec3 n3 = textureLod(HISTORY, vec2(u.x - r.x, u.y + r.y), 0.0).rgb;
        float near = A_STILL / (1.0 + MORE_) * clamp(exp2(-FALL * dot(d, d)), 0.02, 1.0);
        vec3 col = vec3(fma(c.x - q.x, near, q.x), fma(c.y - q.y, near, q.y), fma(c.z - q.z, near, q.z));
        o_result = vec4(clamp(fma(fma(vec3(n0.x + n1.x + n2.x + n3.x, n0.y + n1.y + n2.y + n3.y, n0.z + n1.z + n2.z + n3.z), vec3(-0.25), col), vec3(FLAGS.y * fma(q.w, -LOCK_SOFT, 1.0)), col), 0.0, 1.0), 1.0);
        o_history = vec4(col + noise(fc), q.w);
#ifdef CLEAN
        o_clean = o_result;
#endif
        light(vec3(0.0), 1.0);
        return;
    }
    vec2 e = abs(fma(hp, MORE.zw, vec2(-1.0)));
    // No usable history: a camera cut, outside the last picture, or just uncovered (pass 1 sends those far out).
    bool cut = max(max(e.x, e.y), FLAGS.x) >= 1.0;
    if (cut || !still) calm = 0.0;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0), held;
    vec3 h;
    if (still)
    {
        // Nothing moves: the history lands on its own texels, one read is exact.
        vec4 q = textureLod(HISTORY, u, 0.0);
        h = q.rgb;
        held = q.w;
    }
#ifdef PLATE
    else if (behind)
    {
        vec4 w = textureLod(BEHIND, hp * OUT_SIZE.zw, 0.0);      // colour times whether it is known, and that (1/3: a guess, good for a sixtieth of a second and not for a history)
        cut = cut || w.a < 0.9; h = w.rgb * (2.0 - w.a); held = 0.0;
    }
#endif
    else
    {
        // Catmull-Rom in five reads (notes/framegen/console/fg_out.glsl has the weights' short form; here with -0.5: the middle two's place to 0.0013 of a texel).
        hp -= 0.5;
        vec2 hb = floor(hp), f = hp - hb, p = fma(-f, f, f), s = p * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s;
        vec2 t0 = hb * OUT_SIZE.zw, t12 = fma(fma(p * 0.4618, fma(f, vec2(2.0), vec2(-1.0)), f), OUT_SIZE.zw, fma(OUT_SIZE.zw, vec2(0.5), t0)), t3 = fma(OUT_SIZE.zw, vec2(2.5), t0);
        t0 = fma(OUT_SIZE.zw, vec2(-0.5), t0);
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
    // Not past the view's last texel: what lies there is of some earlier, larger view, and the picture's last column and row blinked with it.
    vec2 o2 = gl_FragCoord.xy * INPUT.xy + VIEW[152].zw, o3 = min(o2, COLOUR.xy + 0.5), b = o3 * INPUT.zw;
    vec2 k2 = min(max(o2, vec2(1.0)), COLOUR.xy);
    vec4 lo = textureLod(BOXMIN, b, 0.0), hi = textureLod(BOXMAX, b, 0.0);
    vec3 soft = textureLod(TONED, o3 * COLOUR.zw, 0.0).rgb, cur = textureLod(TEXEL, k2 * COLOUR.zw, 0.0).rgb;
    float lost = cut ? 0.0 : clamp(lo.w * 2.0, 0.0, 1.0);
    if (lost > 0.0) held = 0.0;
    vec3 grow = (hi.rgb - lo.rgb) * (WIDE * calm), hc = min(max(h, lo.rgb - grow), hi.rgb + grow), off = abs(h - hc);
    float most = max(off.x, max(off.y, off.z));
    // One frame of credit for each frame that fitted, so something that only passes by is not held on to.
    float left = clamp(held + (hi.w > 0.25 && (most < LOCK_FIT || CREDIT_ANY) ? CREDIT : -0.3333), 0.0, 1.0);
    if (held > 0.5) { hc = h; most = 0.0; }
#ifdef THIN
    // (a trial, sf264) A thin thing in motion: the last frames saw a line here (the count in the history's alpha, which travels with the picture), this one's samples went past it: the history keeps most of it.
    else if (!cut && !still) { float k = THIN * clamp(held * 3.0, 0.0, 1.0); hc = mix(hc, h, k); most *= 1.0 - k; }
#endif
    // The nearest sample alone: over the jitter's frames the history puts the filter together. Where there is no history, or the pixel moves, the bilinear one, so input
    // pixels don't show as blocks.
    vec2 ko = o2 - floor(k2) - 0.5;
    float near = clamp(exp2(-FALL * dot(ko, ko)), 0.02, 1.0);
    float m = cut ? 1.0 : fma(lost, 1.0 - moving, moving);
    cur = vec3(fma(soft.x - cur.x, m, cur.x), fma(soft.y - cur.y, m, cur.y), fma(soft.z - cur.z, m, cur.z));
#ifdef FRESH_AA
    // (a trial, sf264) Ground just uncovered has one frame's samples, and their edges are stairs two pixels wide: smoothed along the edge (FXAA's short form), only there.
    if (cut)
    {
        vec2 q = o3 * COLOUR.zw, h_ = COLOUR.zw * 0.5; const vec3 LU = vec3(0.25, 0.5, 0.25);
        float a_ = dot(textureLod(TONED, q - h_, 0.0).rgb, LU), b_ = dot(textureLod(TONED, vec2(q.x + h_.x, q.y - h_.y), 0.0).rgb, LU), c_ = dot(textureLod(TONED, vec2(q.x - h_.x, q.y + h_.y), 0.0).rgb, LU), d_ = dot(textureLod(TONED, q + h_, 0.0).rgb, LU);
        vec2 dir = vec2((c_ + d_) - (a_ + b_), (a_ + c_) - (b_ + d_)); float rest = max((a_ + b_ + c_ + d_) * 0.03125, 0.0078125);
        dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + rest), -FRESH_AA, FRESH_AA) * COLOUR.zw;
        vec3 A = (textureLod(TONED, fma(dir, vec2(-0.16667), q), 0.0).rgb + textureLod(TONED, fma(dir, vec2(0.16667), q), 0.0).rgb) * 0.5;
        vec3 B_ = A * 0.5 + (textureLod(TONED, fma(dir, vec2(-0.5), q), 0.0).rgb + textureLod(TONED, fma(dir, vec2(0.5), q), 0.0).rgb) * 0.25; float l_ = dot(B_, LU), m_ = dot(soft, LU);
        cur = l_ < min(min(min(a_, b_), min(c_, d_)), m_) || l_ > max(max(max(a_, b_), max(c_, d_)), m_) ? A : B_;
    }
#endif
    float alpha = mix(A_STILL / fma(calm, MORE_, 1.0) * near, A_MOVE, moving);
    alpha = max(alpha, min(2.0 * most, 0.25) * near);
    alpha = mix(alpha, EDGE_A, lost);
    vec3 col = cut ? cur : fma(cur - hc, vec3(alpha), hc);
    // Sharpening for the picture only: away from the middle of the neighbourhood's box, not past it.
    float sharpen = FLAGS.y * (1.0 - lost) * fma(held, -LOCK_SOFT, 1.0);
    vec3 r = fma(fma(lo.rgb + hi.rgb, vec3(-0.5), col), vec3(sharpen), col);
    r = min(max(r, min(lo.rgb, col)), max(hi.rgb, col));
    if (calm > 0.0) r = mix(r, clamp(fma(col - around(fc), vec3(sharpen), col), 0.0, 1.0), calm);
    o_result = vec4(r, 1.0);
    o_history = vec4(col + noise(fc), cut ? 0.0 : left);
#ifdef CLEAN
    o_clean = o_result;
#endif
    light(cut ? vec3(0.0) : col - h, cut ? 0.0 : 1.0);
}
