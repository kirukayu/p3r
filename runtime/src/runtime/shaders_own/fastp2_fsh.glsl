#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
// The upscaler's second pass (../p3r_taau3.glsl, PASS 2 with TAPS 1, SHARP, LOCK, LOCK_MOVE 2, LOCK_UP 0.5, LATE, SLIM, EDGE), written for the machine (sf230): the same
// picture (same_gl.py), fewer steps.  Every pixel used to ask for two textures' sizes, divide by them and turn whole numbers into floats and back nineteen times; all of that
// runs at a quarter of the speed of a multiplication.  What is the same for the whole picture the runtime works out once (Fast).
layout (binding = 0) uniform sampler2D MOTION;      // point
layout (binding = 1) uniform sampler2D TONED;       // the input colour, bilinear
layout (binding = 2) uniform sampler2D BOXMIN;      // bilinear
layout (binding = 3) uniform sampler2D BOXMAX;      // bilinear
layout (binding = 4) uniform sampler2D HISTORY;     // bilinear
layout (binding = 5) uniform sampler2D TEXEL;       // the input colour, point
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS; };      // FLAGS.x: no usable history, .y: the sharpening's strength
layout (binding = 2, std140) uniform Fast
{
    vec4 INPUT;     // xy: the view's size over the output's; zw: 1 / the size of pass 1's targets
    vec4 COLOUR;    // xy: the view's size less 1.001; zw: 1 / the colour texture's size
    vec4 MORE;      // x: the noise's shift in this frame; zw: 2 / the output's size
};
layout (location = 0) out vec4 o_result;
layout (location = 1) out vec4 o_history;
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

void main()
{
    vec2 fc = gl_FragCoord.xy, o = fma(fc, INPUT.xy, VIEW[152].zw), oc = clamp(o, vec2(1.0), COLOUR.xy);
    vec2 back = textureLod(MOTION, oc * INPUT.zw, 0.0).xy, px = back * OUT_SIZE.xy, hp = fma(px, vec2(-0.5, 0.5), fc);   // hp: this pixel in the last picture
    vec2 e = abs(fma(hp, MORE.zw, vec2(-1.0)));
    // No usable history: a camera cut, outside the last picture, or just uncovered (pass 1 sends those far out).
    bool cut = max(max(e.x, e.y), FLAGS.x) >= 1.0;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);
    vec3 h;
    float held;
    if (max(abs(px.x), abs(px.y)) < 0.008)
    {
        // Nothing moves: the history lands on its own texels, one read is exact.
        vec4 q = textureLod(HISTORY, hp * OUT_SIZE.zw, 0.0);
        h = q.rgb;
        held = q.w;
    }
    else
    {
        // Catmull-Rom in five reads (notes/framegen/console/fg_out.glsl has the weights' short form; here with -0.5: the middle two's place to 0.0013 of a texel).
        hp -= 0.5;
        vec2 hb = floor(hp), f = hp - hb, p = fma(-f, f, f), s = p * -0.5, w3 = s * f, w0 = s - w3, w12 = 1.0 - s;
        vec2 t0 = hb * OUT_SIZE.zw, t12 = fma(fma(p * 0.4618, fma(f, vec2(2.0), vec2(-1.0)), f), OUT_SIZE.zw, fma(OUT_SIZE.zw, vec2(0.5), t0)), t3 = fma(OUT_SIZE.zw, vec2(2.5), t0);
        t0 = fma(OUT_SIZE.zw, vec2(-0.5), t0);
        vec4 q = textureLod(HISTORY, t12, 0.0);
        h = q.rgb * (w12.x * w12.y);
        held = q.w * clamp(fma(moving, -2.0, 1.0), 0.0, 1.0);          // the count travels with the picture; the faster it moves, the less it holds
        h = fma(textureLod(HISTORY, vec2(t12.x, t0.y), 0.0).rgb, vec3(w12.x * w0.y), h);
        h = fma(textureLod(HISTORY, vec2(t0.x, t12.y), 0.0).rgb, vec3(w0.x * w12.y), h);
        h = fma(textureLod(HISTORY, vec2(t3.x, t12.y), 0.0).rgb, vec3(w3.x * w12.y), h);
        h = fma(textureLod(HISTORY, vec2(t12.x, t3.y), 0.0).rgb, vec3(w12.x * w3.y), h);
        h = fma(h, vec3(s.x * s.y), h);
    }
    vec2 o2 = gl_FragCoord.xy * INPUT.xy + VIEW[152].zw, b = o2 * INPUT.zw;
    vec4 lo = textureLod(BOXMIN, b, 0.0), hi = textureLod(BOXMAX, b, 0.0);
    float lost = cut ? 0.0 : clamp(lo.w * 2.0, 0.0, 1.0);
    if (lost > 0.0) held = 0.0;
    vec3 hc = min(max(h, lo.rgb), hi.rgb), off = abs(h - hc);
    float most = max(off.x, max(off.y, off.z));
    // One frame of credit for each frame that fitted, so something that only passes by is not held on to.
    float left = clamp(held + (hi.w > 0.25 && (most < LOCK_FIT || CREDIT_ANY) ? CREDIT : -0.3333), 0.0, 1.0);
    if (held > 0.5) { hc = h; most = 0.0; }
#ifdef THIN
    // (a trial, sf264) A thin thing in motion: the last frames saw a line here (the count in the history's alpha, which travels with the picture), this one's samples went past it: the history keeps most of it.
    else if (!cut && max(abs(px.x), abs(px.y)) >= 0.008) { float k = THIN * clamp(held * 3.0, 0.0, 1.0); hc = mix(hc, h, k); most *= 1.0 - k; }
#endif
    // The nearest sample alone: over the jitter's frames the history puts the filter together. Where there is no history, or the pixel moves, the bilinear one, so input
    // pixels don't show as blocks.
    vec2 k2 = min(max(o2, vec2(1.0)), COLOUR.xy), ko = o2 - floor(k2) - 0.5;
    float near = clamp(exp2(-FALL * dot(ko, ko)), 0.02, 1.0);
    vec3 soft = textureLod(TONED, o2 * COLOUR.zw, 0.0).rgb, cur = textureLod(TEXEL, k2 * COLOUR.zw, 0.0).rgb;
    float m = cut ? 1.0 : fma(lost, 1.0 - moving, moving);
    cur = fma(soft - cur, vec3(m), cur);
#ifdef FRESH_AA
    // (a trial, sf264) Ground just uncovered has one frame's samples, and their edges are stairs two pixels wide: smoothed along the edge (FXAA's short form), only there.
    if (cut)
    {
        vec2 q = o2 * COLOUR.zw, h_ = COLOUR.zw * 0.5; const vec3 LU = vec3(0.25, 0.5, 0.25);
        float a_ = dot(textureLod(TONED, q - h_, 0.0).rgb, LU), b_ = dot(textureLod(TONED, vec2(q.x + h_.x, q.y - h_.y), 0.0).rgb, LU), c_ = dot(textureLod(TONED, vec2(q.x - h_.x, q.y + h_.y), 0.0).rgb, LU), d_ = dot(textureLod(TONED, q + h_, 0.0).rgb, LU);
        vec2 dir = vec2((c_ + d_) - (a_ + b_), (a_ + c_) - (b_ + d_)); float rest = max((a_ + b_ + c_ + d_) * 0.03125, 0.0078125);
        dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + rest), -FRESH_AA, FRESH_AA) * COLOUR.zw;
        vec3 A = (textureLod(TONED, fma(dir, vec2(-0.16667), q), 0.0).rgb + textureLod(TONED, fma(dir, vec2(0.16667), q), 0.0).rgb) * 0.5;
        vec3 B_ = A * 0.5 + (textureLod(TONED, fma(dir, vec2(-0.5), q), 0.0).rgb + textureLod(TONED, fma(dir, vec2(0.5), q), 0.0).rgb) * 0.25; float l_ = dot(B_, LU), m_ = dot(soft, LU);
        cur = l_ < min(min(min(a_, b_), min(c_, d_)), m_) || l_ > max(max(max(a_, b_), max(c_, d_)), m_) ? A : B_;
    }
#endif
    float alpha = mix(A_STILL * near, A_MOVE, moving);
    alpha = max(alpha, min(2.0 * most, 0.25) * near);
    alpha = mix(alpha, EDGE_A, lost);
    vec3 col = cut ? cur : fma(cur - hc, vec3(alpha), hc);
    // Sharpening for the picture only: away from the middle of the neighbourhood's box, not past it.
    float sharpen = FLAGS.y * (1.0 - lost) * fma(held, -LOCK_SOFT, 1.0);
    vec3 r = fma(fma(lo.rgb + hi.rgb, vec3(-0.5), col), vec3(sharpen), col);
    o_result = vec4(min(max(r, min(lo.rgb, col)), max(hi.rgb, col)), 1.0);
    // The history keeps 10 bits: a random part of a step, moved along each frame, so that slow blends don't stick.
    float noise = fract(52.9829189 * fract(fma(fc.x, 0.06711056, fma(fc.y, 0.00583715, MORE.x))));
    o_history = vec4(fma(noise, 1.0 / 1023.0, -0.5 / 1023.0) + col, cut ? 0.0 : left);
}
