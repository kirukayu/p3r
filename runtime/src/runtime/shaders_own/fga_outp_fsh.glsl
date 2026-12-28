#version 450 core
#define PLATE 1
#define LAYERS 1
#define MINE 1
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
#ifndef NO_UI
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
#ifdef LATE
layout (binding = 9) uniform sampler2D FX;       // how much of a tile has changed without having moved (late_fx.glsl); bilinear
layout (binding = 10) uniform sampler2D HISTORY; // the upscaler's history of the newest picture: OLDER's next; bilinear
#ifdef RIM
layout (binding = 11) uniform sampler2D VELOCITY; // the game's own: 0 where nobody is; point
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
#if defined(LATE) || defined(BODY)
    vec4 LAST_;     // the last picture's view in texels, its jitter
    vec4 MAP_;      // xy: a pixel of the output to the tile maps' texture coordinates; zw: a texel of the view to the velocity's
    vec4 PACE_;     // xy: a texel of the view to late_body.glsl's texture coordinates (STEP.z: how much of the body's mean way they go on by)
#ifdef WAS
    vec4 ON[4];     // the last picture's clip space to this one's (columns)
    vec4 WAS_BACK[4]; // ... and to that of the one before it
#endif
#endif
};
#if defined(LATE) || defined(BODY)
#define FAR 0.75        // NDC a frame, 480 pixels across, 270 down: whoever is that far from where they were has been put there (sf353): nobody is shown half way to it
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
    vec2 t0 = hb * SIZE.zw, t12 = fma(fma(p * MIDDLE, fma(f, vec2(2.0), vec2(-1.0)), f), SIZE.zw, fma(SIZE.zw, vec2(0.5), t0)), t3 = fma(SIZE.zw, vec2(2.5), t0);
    t0 = fma(SIZE.zw, vec2(-0.5), t0);
    vec3 c = textureLod(CLEAN, t12, 0.0).rgb * (w12.x * w12.y);
    c = fma(textureLod(CLEAN, vec2(t12.x, t0.y), 0.0).rgb, vec3(w12.x * w0.y), c);
    c = fma(textureLod(CLEAN, vec2(t0.x, t12.y), 0.0).rgb, vec3(w0.x * w12.y), c);
    c = fma(textureLod(CLEAN, vec2(t3.x, t12.y), 0.0).rgb, vec3(w3.x * w12.y), c);
    c = fma(textureLod(CLEAN, vec2(t12.x, t3.y), 0.0).rgb, vec3(w12.x * w3.y), c);
    return fma(c, vec3(s.x * s.y), c);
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
#ifdef LATE
// People between two poses (sf352): what changes without moving, a shadow under somebody's feet, a flame, a flash, is on its way as well: the share of the change that is still to come is taken back. The change alone, out of the upscaler's two histories:
// the picture stays as sharp as it is.   u: the place in the newest picture
#define FX_FROM 0.15
vec3 change(vec2 u)
{
    float a = clamp(fma(textureLod(FX, gl_FragCoord.xy * MAP_.xy, 0.0).x, 5.0, -5.0 * FX_FROM), 0.0, 1.0);
    if (a <= 0.0) return vec3(0.0);
    vec2 m = textureLod(MOTION, min(fma(u, VIEW_.xy, TEXEL.zw), VIEW_.xy - 0.5) * TEXEL.xy, 0.0).xy;
    if ((packHalf2x16(vec2(m.y, 0.0)) & 1u) == 0u || max(abs(m.x), abs(m.y)) >= 4.0) return vec3(0.0);
    vec3 d = textureLod(OLDER, fma(m, vec2(-0.5, 0.5), u), 0.0).rgb - textureLod(HISTORY, u, 0.0).rgb;
    return d * (clamp(fma(max(max(abs(d.r), abs(d.g)), abs(d.b)), 12.0, -0.72), 0.0, 1.0) * a * -STEP.x);
}
#endif
#if defined(LATE) && defined(RIM)
// (sf362) How much of the place u of the newest picture is theirs, bilinearly: their edge as the game drew it, and not as the cells have it, a stair of two pixels a step that stood round their legs in every second picture.
float theirs(vec2 u)
{
    vec2 t = fma(u, VIEW_.xy, TEXEL.zw - 0.5), c = floor(t), f = t - c;
    vec4 g = step(vec4(1e-6), textureGather(VELOCITY, (c + 1.0) * MAP_.zw, 0));      // (0,1), (1,1), (1,0), (0,0)
    return mix(mix(g.w, g.z, f.x), mix(g.x, g.y, f.x), f.y);
}
#endif
#ifdef ONE_WAY
// (sf361) A tile in which every cell goes with its neighbours (fga_kinds.glsl).
vec3 world(vec2 fc)
{
    vec2 w = textureLod(MIXED, min(fc * SCALE.xy, REST.xy), 0.0).xy * SCALE.zw;
    return max(abs(w.x), abs(w.y)) < 0.004 ? textureLod(CLEAN, fc * SIZE.zw, 0.0).rgb : sharp(fc - 0.5 - w);
}
#else
vec3 world(vec2 fc)
{
    vec2 e = fc * SCALE.xy;
    float same = textureLod(EVEN, e + REST.zw, 0.0).x;
    vec2 w = textureLod(MIXED, min(e, REST.xy), 0.0).xy;
    if (same > 0.5)
    {
        w *= SCALE.zw;
#ifdef LATE
        return (max(abs(w.x), abs(w.y)) < 0.004 ? textureLod(CLEAN, fc * SIZE.zw, 0.0).rgb : sharp(fc - 0.5 - w)) + change((fc - w) * SIZE.zw);
#else
        return max(abs(w.x), abs(w.y)) < 0.004 ? textureLod(CLEAN, fc * SIZE.zw, 0.0).rgb : sharp(fc - 0.5 - w);
#endif
    }
    vec2 uv = fc * SIZE.zw, g = fma(uv, VIEW_.xy, vec2(-0.5)), c0 = clamp(floor(g), vec2(0.0), VIEW_.xy - 2.0), f = clamp(g - c0, 0.0, 1.0), at = (c0 + 1.0) * TEXEL.xy;
    vec4 rx = textureGather(CELLS, at, 0), ry = textureGather(CELLS, at, 1);          // the cells (0,1), (1,1), (1,0), (0,0)
    int j = f.x > 0.5 ? (f.y > 0.5 ? 1 : 2) : (f.y > 0.5 ? 0 : 3);
#ifdef LATE
    if (abs(ry[j]) >= 4.0 && abs(rx[j]) < 4.0) return together(c0);
#else
    if (abs(ry[j]) >= 4.0) return together(c0);
#endif
    vec4 sum = vec4(0.0);
#if defined(LATE) && defined(RIM)
    vec4 them = vec4(0.0); float rim = 0.0;
#endif
    for (int i = 0; i < 4; i++)
    {
        vec2 q = uv - vec2(unlog(rx[i]), unlog(ry[i])) * vec2(0.5, -0.5);
        float near = (i == 1 || i == 2 ? f.x : 1.0 - f.x) * (i < 2 ? f.y : 1.0 - f.y);
        vec2 m = textureLod(MOTION, min(fma(q * VIEW_.xy, vec2(1.0), TEXEL.zw), VIEW_.xy - 0.5) * TEXEL.xy, 0.0).xy;
        m = vec2(unlog(m.x), unlog(m.y));
        vec4 b = vec4(textureLod(CLEAN, q, 0.0).rgb, 1.0); vec3 d = abs(b.rgb - textureLod(OLDER, fma(m, vec2(-0.5, 0.5), q), 0.0).rgb); float off = d.r + d.g + d.b;
#ifdef PLATE
#ifdef LATE
        if (abs(rx[i]) >= 4.0 && abs(ry[i]) >= 4.0) { b = vec4(textureLod(OLDER, q, 0.0).rgb, 1.0); off = PLATE_D; }      // what only the last picture shows of somebody
        else
#endif
        if (abs(rx[i]) >= 4.0) { b = textureLod(BEHIND, q, 0.0); off = PLATE_D; }      // colour and whether it is known: what is not adds nothing. (One read more and no way out of the loop: with one the compiler leaves it a loop, 0.6 ms)
#endif
#if defined(LATE) && defined(RIM)
        // Whoever has moved, by where their edge is in the picture they come from; the world, and what the plate has of it, by what is left of the pixel.
        if (abs(rx[i]) < 4.0 && abs(ry[i]) < 4.0 && max(abs(rx[i]) * SIZE.x, abs(ry[i]) * SIZE.y) > 0.5) { them += b * fma(near, exp2(-SOFT * (off + DIST * (1.0 - near))), 1e-6); rim = max(rim, theirs(q)); }
        else
#endif
        sum += b * fma(near, exp2(-SOFT * (off + DIST * (1.0 - near))), 1e-6);
    }
#if defined(LATE) && defined(RIM)
    if (them.w > 0.0)
    {
        if (sum.w < 1e-7) return them.rgb / them.w;
        return mix(sum.rgb / sum.w, them.rgb / them.w, clamp(fma(rim, 2.0, -0.5), 0.0, 1.0));
    }
#endif
#ifdef PLATE
    if (sum.w < 1e-7) return soft(uv - vec2(unlog(rx[j]), unlog(ry[j])) * vec2(0.5, -0.5));
#endif
    return sum.rgb * (1.0 / sum.w);
}
#endif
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
#ifndef NO_UI
    // What the interface adds, and how much of the world it lets through: a pane, a glow, a colour multiplied, whatever the draws did.
    vec2 uv = fc * SIZE.zw;
    vec3 t_ = textureLod(THROUGH, uv, 0.0).rgb;
    c = fma(c, t_, stands(textureLod(UI, uv, 0.0).rgb, t_, uv));
#endif
    o = vec4(c, 1.0);
}
