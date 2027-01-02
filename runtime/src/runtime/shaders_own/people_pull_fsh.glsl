#version 450 core
#define PULL 1
#define PLATE 1
#ifndef PULL
#define INNER 1
#endif
// (sf416) For people drawn once more: ../../lean/parts/wave5/own/deliver/glsl/out_lean.glsl, and what will be behind somebody is not worked out (ed_hide.py).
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
layout (binding = 12) uniform sampler2D KNOWN;   // (7.32) the tiles in which UI began as CLEAN, not black: 40 x 30 of the picture; point
#endif
#ifdef PLATE
layout (binding = 8) uniform sampler2D BEHIND;   // the world behind people in the newest picture; bilinear
#ifndef PLATE_D
#define PLATE_D 0.1                              // what of the plate shows gives way to somebody's own picture that agrees with the one before by less than this
#endif
#endif
layout (binding = 9) uniform sampler2D WHO;      // people_fsh.glsl's, of this picture; point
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
#ifdef PULL
    vec4 PULL0;     // where the rim begins on the left, at the top, on the right, at the bottom; output pixels
    vec4 PULL1;     // by how much it gives way for every pixel farther out, squared, where the side begins (its top, its left)
    vec4 PULL2;     // ... and by how much more with every pixel along the side
#endif
};
// (7.32) What the game lays over its whole picture and that hangs on the place on the screen, not on what is shown there: the darkening towards the rim in its last pass (the light times (1 + k r^2)^-2), the dark hour's own circle of darkness with its haze, a gradient of three colours on top (the last two are materials behind that pass,
// 3b743df6 and 9e8fa74e, 41e4d744, 6b6c1d19). A made picture is the last one moved on, and all that went with it: while the camera turned both sides of every made picture were lighter or darker than the own ones round it, thirty times a second: by 1.3 of 255 by day (films bs1, rk1), by 4 in the dark hour (film
// st1.F204_101). So it is taken off where a colour lay in the newest picture, and laid on where it is shown. How strong each of them is the runtime reads out of the constants the game draws them with (nvn_dk.c, rims_seen).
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
layout (binding = 20) uniform sampler2D RIMS;    // people_rims.glsl's; bilinear. By day x: 2.2 times the logarithm of what the light is taken times towards the rim. In the dark hour x: the clouds, y: how much of the haze, a: the darkness, times the colour
vec4 rims_at(vec2 u) { return textureLod(RIMS, fma(u, vec2(62.0 / 64.0, 34.0 / 36.0), vec2(1.0 / 64.0, 1.0 / 36.0)), 0.0); }
vec3 rims_over(vec2 u) { return fma(ACROSS_.rgb, vec3(fma(u.x, -u.y, u.x)), fma(DOWN_.rgb, vec3(u.y), LEFT_.rgb)); }
vec3 hour_on(vec3 c, vec4 m) { return fma(CLOUD_.rgb * m.x, min(c, 1.0 - c), fma(GLOW_.rgb, vec3(m.y), c)) * m.a; }      // (an overlay, as painters' programs have it: a dark colour times so much, a light one's distance to white)
// From one place to another. Where the clouds are thick a colour times so much is less than nothing, the picture has black there, and what was under it nobody knows: it stays black. (Taken back and laid on anew it was divided by next to nothing along the clouds' edge: a string of red and blue dots, film rt3.F206_101.)
vec3 hour(vec3 c, vec4 m, vec4 n)
{
    vec3 s = CLOUD_.rgb * m.x, t = CLOUD_.rgb * n.x, f = 1.0 + s; c = fma(GLOW_.rgb, vec3(-m.y), c / m.a);
    vec3 i = c * (max(1.0 + t, vec3(0.15)) / max(f, vec3(0.15))), j = fma((c - s) / max(1.0 - s, vec3(0.15)), 1.0 - t, t);
    return fma(GLOW_.rgb, vec3(n.y), mix(i, j, step(max(f * 0.5, vec3(0.02)), c))) * n.a;
}
// c: a colour of the newest picture; at: where it lies there, to: where it is shown; output pixels.
// (A hundredth more light is 0.022 c c (1 - c) more on the screen: measured on films of the lounge, next/vig2.py. The game's own curve and its grading are a table.)
vec3 rim(vec3 c, vec2 at, vec2 to)
{
    vec2 a = at * SIZE.zw, b = to * SIZE.zw;
    if (RIMS_.z > 0.5) c -= rims_over(a);
    if (RIMS_.x > 0.5)
    {
        vec4 m = rims_at(a), n = rims_at(b);
        if (RIMS_.x > 1.5) c = hour(c, m, n);
        else c *= fma(fma(-c, c, c), vec3(n.x - m.x), vec3(1.0));
    }
    if (RIMS_.z > 0.5) c += rims_over(b);
    return c;
}

// (sf519) PULL: the picture's rim, on the sides where the camera brings in ground that nobody has seen (README.md, "The edge of a turn"). It is not made up any more: over the last eight widths of such a strip the picture gives way a little, the more the farther out, so that
// its last column is the last one the newest picture has. The place whose world is shown here:
#ifdef PULL
vec2 here() { vec2 p = gl_FragCoord.xy; vec4 d = max(vec4(PULL0.xy - p, p - PULL0.zw), vec4(0.0)), k = d * d * max(fma(PULL2, p.yxyx, PULL1), vec4(0.0)); return p + k.xy - k.zw; }
#define SEEN(uv) (gl_FragCoord.xy * SIZE.zw)        // people are drawn where they are seen (people_arc_vsh.glsl)
#else
#define here() gl_FragCoord.xy
#define SEEN(uv) uv
#endif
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
float ways(float y) { float v = fma(log2(max(abs(y), 4.0)), 1.0 / 6.0, -1.0 / 3.0); return y < 0.0 ? -v : v; }      // unlog, of what counts
vec3 together(vec2 c0)
{
    vec4 s = vec4(0.0);
    for (int i = 0; i < 4; i++)
    {
        // (sf512) Four cells at once, two and two, by the texture unit's own four; then their four places.
        vec2 fc = here() + min(s.a, 0.0), c = c0 + min(s.a, 0.0) + vec2(float(i & 1) * 2.0 - 1.0, float(i >> 1) * 2.0 - 1.0);      // the first of the four
        vec4 x = textureGather(CELLS, (c + 1.0) * TEXEL.xy, 0), y = textureGather(CELLS, (c + 1.0) * TEXEL.xy, 1), k;      // (0,1), (1,1), (1,0), (0,0)
        c -= fma(fc * SIZE.zw, VIEW_.xy, vec2(-0.5));
#define CELL(n, X, Y) { float u_ = c.x + X, v_ = c.y + Y; k.n = abs(y.n) >= 4.0 && abs(x.n) < 4.0 ? 1.0 / fma(fma(u_, u_, v_ * v_), 0.25, 1.0) : 0.0; x.n = fma(x.n, -0.5, fma(u_, VIEW_.z, fc.x * SIZE.z)); y.n = fma(ways(y.n), 0.5, fma(v_, VIEW_.w, fc.y * SIZE.w)); }
        CELL(x, 0.0, 1.0) CELL(y, 1.0, 1.0) CELL(z, 1.0, 0.0) CELL(w, 0.0, 0.0)
        vec3 a = textureLod(CLEAN, vec2(x.x, y.x), 0.0).rgb, b = textureLod(CLEAN, vec2(x.y, y.y), 0.0).rgb, d = textureLod(CLEAN, vec2(x.z, y.z), 0.0).rgb, f = textureLod(CLEAN, vec2(x.w, y.w), 0.0).rgb;
        s = vec4(fma(f.r, k.w, fma(d.r, k.z, fma(b.r, k.y, fma(a.r, k.x, s.r)))), fma(f.g, k.w, fma(d.g, k.z, fma(b.g, k.y, fma(a.g, k.x, s.g)))), fma(f.b, k.w, fma(d.b, k.z, fma(b.b, k.y, fma(a.b, k.x, s.b)))), s.a + k.x + k.y + k.z + k.w);
    }
    return s.rgb / max(s.a, 1e-4);
}
#ifdef INNER
#define RIGHT(e) e
#else
#define RIGHT(e) min(e, REST.xy)
#endif
vec2 way_ = vec2(0.0);      // (7.32) output pixels: how far what is shown here has come since the newest picture
vec3 world(vec2 fc)
{
    vec2 e = fc * SCALE.xy;
    float same = textureLod(EVEN, e + REST.zw, 0.0).x;
    vec2 w = textureLod(MIXED, RIGHT(e), 0.0).xy;
    if (same > 0.5)
    {
        w *= SCALE.zw; way_ = w;
        return max(abs(w.x), abs(w.y)) < L0.x ? textureLod(CLEAN, fc * SIZE.zw, 0.0).rgb : sharp(fc - 0.5 - w);
    }
    vec2 uv = fc * SIZE.zw, g = fma(uv, VIEW_.xy, vec2(-0.5)), c0 = clamp(floor(g), vec2(0.0), VIEW_.xy - 2.0), f = clamp(g - c0, 0.0, 1.0), at = (c0 + 1.0) * TEXEL.xy;
    vec4 rx = textureGather(CELLS, at, 0), ry = textureGather(CELLS, at, 1), a_ = textureGather(WHO, SEEN(uv) - L0.zw, 3), b_ = textureGather(WHO, SEEN(uv) + L0.zw, 3);          // the cells (0,1), (1,1), (1,0), (0,0); whether people hide the place
    if (min(min(min(a_.x, a_.y), min(a_.z, a_.w)), min(min(b_.x, b_.y), min(b_.z, b_.w))) > 0.9999) return vec3(0.0);
    if (abs(f.x > 0.5 ? (f.y > 0.5 ? ry.y : ry.z) : (f.y > 0.5 ? ry.x : ry.w)) >= 4.0) return together(c0);
    // (sf512) A read that waits for another one is what this pass spends its time on: what the plate has of the four is asked at once (its weight is known before), the others' two a turn, and only where there are any.
    // of_: a bit for each of the four that is the plate's.     The log range is rare: asked once for eight numbers, not worked out for all of them (unlog: ten instructions a number).
    vec4 sum = vec4(0.0); uint of_ = 0u;
#define N0 ((1.0 - f.x) * f.y)
#define N1 (f.x * f.y)
#define N2 (f.x * (1.0 - f.y))
#define N3 ((1.0 - f.x) * (1.0 - f.y))
    if (max(max(max(abs(rx.x), abs(rx.y)), max(abs(rx.z), abs(rx.w))), max(max(abs(ry.x), abs(ry.y)), max(abs(ry.z), abs(ry.w)))) >= 4.0)
    {
#ifdef PLATE
        of_ = (abs(rx.x) >= 4.0 ? 1u : 0u) | (abs(rx.y) >= 4.0 ? 2u : 0u) | (abs(rx.z) >= 4.0 ? 4u : 0u) | (abs(rx.w) >= 4.0 ? 8u : 0u);
#endif
        rx.x = unlog(rx.x); rx.y = unlog(rx.y); rx.z = unlog(rx.z); rx.w = unlog(rx.w); ry.x = unlog(ry.x); ry.y = unlog(ry.y); ry.z = unlog(ry.z); ry.w = unlog(ry.w);
    }
    way_ = vec2(rx.x + rx.z, ry.x + ry.z) * SCALE.zw * 0.5;      // (two of the four, across)
    rx = fma(rx, vec4(-0.5), uv.xxxx); ry = fma(ry, vec4(0.5), uv.yyyy);
#ifdef PLATE
    if (of_ != 0u)      // colour and whether it is known: what is not adds nothing
    {
        vec4 a = textureLod(BEHIND, vec2(rx.x, ry.x), 0.0), b = textureLod(BEHIND, vec2(rx.y, ry.y), 0.0), c = textureLod(BEHIND, vec2(rx.z, ry.z), 0.0), d = textureLod(BEHIND, vec2(rx.w, ry.w), 0.0);
#define OF(b_, n, v) { float k_ = (of_ & b_) != 0u ? fma(n, exp2(fma(n, SOFT * DIST, -SOFT * (DIST + PLATE_D))), 1e-6) : 0.0; sum = vec4(fma(v.x, k_, sum.x), fma(v.y, k_, sum.y), fma(v.z, k_, sum.z), fma(v.w, k_, sum.w)); }
        OF(1u, N0, a) OF(2u, N1, b) OF(4u, N2, c) OF(8u, N3, d)
    }
#endif
#define TWO(b0, b1, n0, n1, X0, X1) if ((of_ & (b0 | b1)) != (b0 | b1)) {         vec4 q = vec4(rx.X0, ry.X0, rx.X1, ry.X1), p = min(fma(q * VIEW_.xyxy, vec4(1.0), TEXEL.zwzw), VIEW_.xyxy - 0.5) * TEXEL.xyxy;         vec4 m = vec4(textureLod(MOTION, p.xy, 0.0).xy, textureLod(MOTION, p.zw, 0.0).xy);         if (max(max(abs(m.x), abs(m.y)), max(abs(m.z), abs(m.w))) >= 4.0) { m.x = unlog(m.x); m.y = unlog(m.y); m.z = unlog(m.z); m.w = unlog(m.w); }         m = fma(m, vec4(-0.5, 0.5, -0.5, 0.5), q);         vec3 a = textureLod(CLEAN, q.xy, 0.0).rgb, b = textureLod(CLEAN, q.zw, 0.0).rgb, a_ = textureLod(OLDER, m.xy, 0.0).rgb, b_ = textureLod(OLDER, m.zw, 0.0).rgb;         ONE(b0, n0, a, a_) ONE(b1, n1, b, b_) }
#define ONE(b_, n, v, t_) { float k_ = abs(v.r - t_.r) + abs(v.g - t_.g) + abs(v.b - t_.b), n_ = n; k_ = (of_ & b_) != 0u ? 0.0 : fma(n_, exp2(-SOFT * (k_ + DIST * (1.0 - n_))), 1e-6); sum = vec4(fma(v.r, k_, sum.x), fma(v.g, k_, sum.y), fma(v.b, k_, sum.z), sum.w + k_); }
    TWO(1u, 2u, N0, N1, x, y)
    TWO(4u, 8u, N2, N3, z, w)
#ifdef PLATE
    if (sum.w < 1e-7)       // (nearly never: all is asked anew, so that nothing is kept for it through the reads)
    {
        fc = here() + min(sum.w, 0.0); uv = fc * SIZE.zw; g = fma(uv, VIEW_.xy, vec2(-0.5)); c0 = clamp(floor(g), vec2(0.0), VIEW_.xy - 2.0); f = clamp(g - c0, 0.0, 1.0);
        vec2 w_ = textureLod(CELLS, (c0 + 0.5 + step(vec2(0.500001), f)) * TEXEL.xy, 0.0).xy; return soft(uv - vec2(unlog(w_.x), unlog(w_.y)) * vec2(0.5, -0.5));
    }
#endif
    return sum.rgb * (1.0 / sum.w);
}
#if !defined(NO_UI) && !defined(ALONE)
// (7.32) What the interface adds. A colour that goes over 1 in the frame's own picture is cut there before the next draw; over black nothing goes over 1, and a dialogue's window, what shines under its dark pane, came out 4 to 15 of 255 bluer here, thirty times a second.
// So the first layer does not begin black where the interface was in the last frame (KNOWN): there it begins as this very picture and is drawn over, and cut, as the frame's own is. What was added is that, less what was let through of the picture: where the world under
// the interface stands still, this picture has to the bit what the frame's own has.
vec3 adds(vec3 u_, vec3 t_, vec2 at_)
{
    if (t_.r + t_.g + t_.b > 2.999 && u_.r + u_.g + u_.b < 0.001) return u_;
    return fma(textureLod(CLEAN, at_, 0.0).rgb * (textureLod(KNOWN, at_, 0.0).x * STEP.w), -t_, u_);
}
#endif
void main()
{
    vec2 fc = here();
    vec3 c = world(fc);
    if (RIMS_.x + RIMS_.z > 0.5 && dot(way_, way_) > 0.0025) c = rim(c, fc - way_, fc);      // (7.32) what does not move is left as it is, to the bit
#if !defined(NO_UI) && !defined(ALONE)
    // What the interface adds, and how much of the world it lets through: a pane, a glow, a colour multiplied, whatever the draws did.
    vec2 uv = gl_FragCoord.xy * SIZE.zw;      // (asked anew: two registers fewer through all the reads of the world)
    vec3 t_ = textureLod(THROUGH, uv, 0.0).rgb;
    c = fma(c, t_, adds(textureLod(UI, uv, 0.0).rgb, t_, uv));
#endif
    o = vec4(c, 1.0);
}
