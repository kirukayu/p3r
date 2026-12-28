#version 450 core
#define PLATE 1
#define INNER 1
// (fga_out.glsl with its numbers in the uniform block and, INNER, for the picture without its rim of 4 pixels, no clamp to the view; ALONE: for what the runtime knows to have no interface over it: neither of the two layers is read)
// A picture ahead of time, pass "out" (output resolution): the newest picture, every pixel of it moved on to where its surface will be, and the interface over it.
//
// Where the four cells around a pixel do not go the same way each of their ways is tried: it is the right one when the picture before shows the same thing where that surface was then. The four are mixed by how well the two agree and how near they are.
//
// The interface was drawn over the newest picture and, by the same draws, into two layers: what it adds (over black) and how much of what is under it it lets through (sf289: from 1 down, each blend's own factor; nvn_dk.c fg_through). Until sf283 the second was worked out from
// the newest picture itself, a guess where the world is dark, and wrong where a window moves or fades (that picture has it half way: gpu_ui_even); until sf289 from the interface over white, which cannot get brighter than 1: what shines came out darker.
layout (binding = 0) uniform sampler2D CELLS;    // point
layout (binding = 1) uniform sampler2D CLEAN;    // the newest picture without the interface; bilinear
layout (binding = 2) uniform sampler2D OLDER;    // the one before it (the upscaler's history); bilinear
layout (binding = 3) uniform sampler2D EVEN;     // point
layout (binding = 4) uniform sampler2D MIXED;    // the cells again, bilinear
layout (binding = 5) uniform sampler2D MOTION;   // pass 1's; point
#if !defined(NO_UI) && !defined(ALONE)
layout (binding = 6) uniform sampler2D UI;       // point
layout (binding = 7) uniform sampler2D THROUGH; // how much of what is under them the same draws let through; point
layout (binding = 12) uniform sampler2D SHOWN;   // (sf528) the frame's own picture, the interface over it; point
#endif
#ifdef PLATE
layout (binding = 8) uniform sampler2D BEHIND;   // the world behind people in the newest picture; bilinear
#ifndef PLATE_D
#define PLATE_D 0.1                              // what of the plate shows gives way to somebody's own picture that agrees with the one before by less than this
#endif
#endif
layout (binding = 0, std140) uniform Ours
{
    vec4 SIZE;      // xy: the output, zw: 1 over it
    vec4 VIEW_;     // xy: the view in texels, zw: 1 over it
    vec4 TEXEL;     // xy: 1 / the input-sized targets' size; zw: the jitter, in texels
    vec4 STEP;      // x: how far what moves by itself goes on, in ways of its last frame; y: how far apart two motions may lie, output pixels
    vec4 BACK[4];   // this picture's clip space to the last one's (columns: the view buffer's 122 to 125)
    vec4 AHEAD[4];  // this picture's clip space to the made one's (columns)
    vec4 SCALE;     // xy: pixels of the made picture to the cells' texture coordinates; zw: a way in NDC to one in output pixels
    vec4 REST;      // xy: the last cell's middle in texture coordinates; zw: half a cell back
    vec4 TILE_;     // xy: a texel of the view to the tiles' texture coordinates
    vec4 L0;        // x: 0.004; zw: half of 1 / the output's size
    vec4 L1;        // xy: 2.5 / the output's size
};
float unlog(float x) { return mix(x, sign(x) * fma(log2(max(abs(x), 4.0)), 1.0 / 6.0, -1.0 / 3.0), step(4.0, abs(x))); }     // (no question: the compiler makes a jump of one)

layout (location = 0) out vec4 o;
#define DIST 0.05
#define SOFT 8.0
#define BLUR 2.5
// Catmull-Rom (-0.75) in five reads: made and real pictures equally sharp (../console/fg_out.glsl)
#define CUBE (-0.75)
#define MIDDLE 0.2225
vec3 sharp(vec2 hp)
{
    vec2 hb = floor(hp), f = hp - hb, p = fma(-f, f, f), s = p * CUBE, w3 = s * f, w0 = s - w3, w12 = 1.0 - s;
    vec2 t0 = hb * SIZE.zw, t12 = fma(fma(p * (MIDDLE * 2.0), f - 0.5, f), SIZE.zw, t0 + L0.zw), t3 = fma(SIZE.zw, vec2(2.5), t0);
    t0 -= L0.zw;
    vec3 a = textureLod(CLEAN, t12, 0.0).rgb, b = textureLod(CLEAN, vec2(t12.x, t0.y), 0.0).rgb, c = textureLod(CLEAN, vec2(t0.x, t12.y), 0.0).rgb, d = textureLod(CLEAN, vec2(t3.x, t12.y), 0.0).rgb, e = textureLod(CLEAN, vec2(t12.x, t3.y), 0.0).rgb;
    vec4 w = vec4(w12.x * w0.y, w0.x * w12.y, w3.x * w12.y, w12.x * w3.y); float w5 = w12.x * w12.y;
    vec3 h = vec3(fma(e.x, w.w, fma(d.x, w.z, fma(c.x, w.y, fma(b.x, w.x, a.x * w5)))), fma(e.y, w.w, fma(d.y, w.z, fma(c.y, w.y, fma(b.y, w.x, a.y * w5)))), fma(e.z, w.w, fma(d.z, w.z, fma(c.z, w.y, fma(b.z, w.x, a.z * w5)))));
    return fma(h, vec3(s.x * s.y), h);
}
vec3 soft(vec2 u)
{
    vec2 d = SIZE.zw * BLUR;
    return (textureLod(CLEAN, u + vec2(d.x, 0.0), 0.0).rgb + textureLod(CLEAN, u - vec2(d.x, 0.0), 0.0).rgb + textureLod(CLEAN, u + vec2(0.0, d.y), 0.0).rgb + textureLod(CLEAN, u - vec2(0.0, d.y), 0.0).rgb) * 0.25;
}
// Ground nobody has seen: what the 4 x 4 cells around this place have found for it, all of them together. One by one they took different things, and that was seen as crumbs. (Two cells at a time, then their two places; min(s.a, 0.0) is nothing, for s.a is
// never below 0, but the compiler does not know that and begins no turn before the last is done: 28 registers, where 32 are the most that do not cost every pixel of the pass. A weight for what is no such cell, not a question: with a way out of a loop the
// compiler leaves it a loop.)   c0: the cell above and to the left of the place
vec3 together(vec2 c0)
{
    vec4 s = vec4(0.0);
    for (int i = 0; i < 8; i++)
    {
        vec4 none = min(s.aaaa, vec4(0.0));
        vec2 fc = gl_FragCoord.xy + none.xy, g = fma(fc * SIZE.zw, VIEW_.xy, vec2(-0.5));            // the place in cells, their middles at whole numbers
        vec4 c = c0.xyxy + none + vec4(float(i & 3) - 1.0, float(i >> 2) * 2.0 - 1.0, float(i & 3) - 1.0, float(i >> 2) * 2.0);       // two cells, one above the other
        vec4 w = vec4(textureLod(CELLS, (c.xy + 0.5) * TEXEL.xy, 0.0).xy, textureLod(CELLS, (c.zw + 0.5) * TEXEL.xy, 0.0).xy); c -= g.xyxy;
        vec2 k = step(4.0, abs(w.yw)) * (1.0 - step(4.0, abs(w.xz))) / fma(vec2(dot(c.xy, c.xy), dot(c.zw, c.zw)), vec2(0.25), vec2(1.0));
        w.yw = sign(w.yw) * fma(log2(max(abs(w.yw), 4.0)), vec2(1.0 / 6.0), vec2(-1.0 / 3.0));       // unlog, of what counts
        w = fma(w, vec4(-0.5, 0.5, -0.5, 0.5), fma(c, VIEW_.zwzw, (fc * SIZE.zw).xyxy));
        vec3 a = textureLod(CLEAN, w.xy, 0.0).rgb, b = textureLod(CLEAN, w.zw, 0.0).rgb;
        s = fma(vec4(a, 1.0), k.xxxx, s); s = fma(vec4(b, 1.0), k.yyyy, s);
    }
    return s.rgb / max(s.a, 1e-4);
}
#ifdef INNER
#define RIGHT(e) e
#else
#define RIGHT(e) min(e, REST.xy)
#endif
vec3 world(vec2 fc)
{
    vec2 e = fc * SCALE.xy;
    float same = textureLod(EVEN, e + REST.zw, 0.0).x;
    vec2 w = textureLod(MIXED, RIGHT(e), 0.0).xy;
    if (same > 0.5)
    {
        w *= SCALE.zw;
        return max(abs(w.x), abs(w.y)) < L0.x ? textureLod(CLEAN, fc * SIZE.zw, 0.0).rgb : sharp(fc - 0.5 - w);
    }
    vec2 uv = fc * SIZE.zw, g = fma(uv, VIEW_.xy, vec2(-0.5)), c0 = clamp(floor(g), vec2(0.0), VIEW_.xy - 2.0), f = clamp(g - c0, 0.0, 1.0), at = (c0 + 1.0) * TEXEL.xy;
    vec4 rx = textureGather(CELLS, at, 0), ry = textureGather(CELLS, at, 1);          // the cells (0,1), (1,1), (1,0), (0,0)
    int j = f.x > 0.5 ? (f.y > 0.5 ? 1 : 2) : (f.y > 0.5 ? 0 : 3);
    if (abs(ry[j]) >= 4.0) return together(c0);
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 4; i++)
    {
        // The log range is rare: asked once for two numbers, not worked out for all of them (unlog: ten instructions a number, sixteen numbers a pixel).
        vec2 c = vec2(rx[i], ry[i]); float mark = abs(c.x);
        if (max(mark, abs(c.y)) >= 4.0) c = vec2(unlog(c.x), unlog(c.y));
        vec2 q = uv - c * vec2(0.5, -0.5);
        float near = (i == 1 || i == 2 ? f.x : 1.0 - f.x) * (i < 2 ? f.y : 1.0 - f.y);
        vec2 m = textureLod(MOTION, min(fma(q * VIEW_.xy, vec2(1.0), TEXEL.zw), VIEW_.xy - 0.5) * TEXEL.xy, 0.0).xy;
        if (max(abs(m.x), abs(m.y)) >= 4.0) m = vec2(unlog(m.x), unlog(m.y));
        vec4 b = vec4(textureLod(CLEAN, q, 0.0).rgb, 1.0); vec3 d = abs(b.rgb - textureLod(OLDER, fma(m, vec2(-0.5, 0.5), q), 0.0).rgb); float off = d.r + d.g + d.b;
#ifdef PLATE
        if (mark >= 4.0) { b = textureLod(BEHIND, q, 0.0); off = PLATE_D; }      // colour and whether it is known: what is not adds nothing
#endif
        sum += b * fma(near, exp2(-SOFT * (off + DIST * (1.0 - near))), 1e-6);
    }
#ifdef PLATE
    if (sum.w < 1e-7) return soft(uv - vec2(unlog(rx[j]), unlog(ry[j])) * vec2(0.5, -0.5));
#endif
    return sum.rgb * (1.0 / sum.w);
}
#if !defined(NO_UI) && !defined(ALONE)
// (sf528) What stands on the screen is here exactly what it is in the frame's own picture. The two layers know nothing of a colour that went over 1 there and was cut before the next draw (a dialogue's window: what shines under its dark pane came out 4 of 255 bluer here, thirty times a second).
// So: the frame's own picture is taken at its word, up to 48 steps of 255; where the interface moves it has it half way (gpu_ui_even), and there up to 6.
layout (binding = 3, std140) uniform Moved { vec4 MOVED[8]; };     // the draws that go out twice: left, top, right, bottom; output pixels
vec3 stands(vec3 u_, vec3 t_, vec2 at_)
{
    if (t_.r + t_.g + t_.b > 2.999 && u_.r + u_.g + u_.b < 0.001) return u_;
    vec3 e_ = textureLod(SHOWN, at_, 0.0).rgb - fma(textureLod(CLEAN, at_, 0.0).rgb, t_, u_);
    float far_ = max(max(abs(e_.r), abs(e_.g)), abs(e_.b)); vec2 p_ = gl_FragCoord.xy;
    if (far_ > STEP.w * 8.0) return u_;
    if (far_ > STEP.w)
        for (int i = 0; i < 8; i++)
            if (p_.x > MOVED[i].x && p_.y > MOVED[i].y && p_.x < MOVED[i].z && p_.y < MOVED[i].w) return u_;
    return u_ + e_;
}
#endif
void main()
{
    vec2 fc = gl_FragCoord.xy;
    vec3 c = world(fc);
#if !defined(NO_UI) && !defined(ALONE)
    // What the interface adds, and how much of the world it lets through: a pane, a glow, a colour multiplied, whatever the draws did.
    vec2 uv = fc * SIZE.zw;
    vec3 t_ = textureLod(THROUGH, uv, 0.0).rgb;
    c = fma(c, t_, stands(textureLod(UI, uv, 0.0).rgb, t_, uv));
#endif
    o = vec4(c, 1.0);
}
