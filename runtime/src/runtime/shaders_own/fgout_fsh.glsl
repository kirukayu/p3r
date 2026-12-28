#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define REDUCE
// Frame generation, pass "out" (output resolution): the picture between the last one and this one, at time t (fg_cells.glsl). Every pixel
// reads this picture the rest of its motion on; where only the last one shows the place, that one, the motion so far back.
//
// A cell is nearly two pixels wide and an edge is not. Where the four cells around a pixel do not move alike, each of their ways is tried: it is the
// right one when both pictures show the same thing at its two ends. The four are mixed by how well they agree and how near they are.
// Tried on the PC with fg_try.py and fg_look2.py (RING 1, PICK 2, SOFT 8, TAU 0.2, DIST 0.05, SMOOTH 1).
//
// (sf253) Blows, flames, sparks have no depth and no motion. Where both pictures show the surface behind them, the mean of both by the made picture's time is as near as one gets; where only one
// shows it, its colour is given the light of the other's time (fg_light.glsl): there were dark seams around everything that moved in front of a flash.
layout (binding = 0) uniform sampler2D CELLS;    // the pass before
layout (binding = 1) uniform sampler2D NEWER;    // this frame's picture, before the interface; bilinear
layout (binding = 2) uniform sampler2D OLDER;    // the last frame's (the upscaler's history); bilinear
layout (binding = 3) uniform sampler2D EVEN;     // fg_even.glsl's: 1 where the four cells around a pixel are of one motion
layout (binding = 4) uniform sampler2D MIXED;    // the cells again, bilinear
layout (binding = 5) uniform sampler2D LIGHT;    // fg_light2.glsl's: how much brighter this picture is than the last one around here, an eighth of the output; a: whether they differ at all; bilinear
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours
{
    vec4 OUT_SIZE, FLAGS, LAST, TEXEL, NOT_HERE[9];
    vec4 SCALE;     // xy: pixels of the made picture to the cells' texture coordinates; zw: a motion (NDC) to the pixels from the made picture's place to this picture's
    vec4 REST;      // xy: the last cell's middle in texture coordinates; zw: half a cell back
};
layout (location = 0) out vec4 o;

#ifndef FX_FROM
#define FX_FROM 0.06      // both pictures' colours at one surface: less apart is the same thing ...
#endif
#ifndef FX_GAIN
#define FX_GAIN 12.0      // ... and from 0.143 on it is not
#endif
#ifndef LIGHT_AT
#define LIGHT_AT 1.0      // the PC's bench draws the light into a corner of a larger target
#endif
#define TIME (TEXEL.w * 2.0)                 // the made picture's time, 0 the last one's, 1 this one's
#define BACK (TEXEL.w / TEXEL.z)             // of the way on to this picture, the way back to the last
#define SPLIT 1.0      // output pixels (half of the motion apart): less is one motion
#define TAU 0.2        // what a way counts for that only the last picture can show
#define DIST 0.05
#define SOFT 8.0
#ifndef BLUR
#define BLUR 2.5
#endif

// Between texels a bilinear read is soft, and made pictures would take turns with sharp ones 30 times a second: Catmull-Rom in five reads, as the upscaler
// reads its history.
#ifndef CUBE
// measured with flicker_gl.py: made and real pictures equally sharp
#define CUBE (-0.75)
#endif
//
// The weights of the four texels in a row are w0 = s (1 - f), w1 + w2 = 1 - s, w3 = s f with s = CUBE f (1 - f), and w2 / (w1 + w2), where one bilinear read finds the
// middle two, is f + f (1 - f) (2 f - 1) MIDDLE to 0.0009 of a texel (for CUBE -0.75); the five reads' weights add up to 1 - sx sy.
#define MIDDLE 0.2225
vec3 sharp(sampler2D T, vec2 hp)
{
    vec2 hb = floor(hp), f = hp - hb, p = fma(-f, f, f), s = p * CUBE, w3 = s * f, w0 = s - w3, w12 = 1.0 - s;
    vec2 t0 = hb * OUT_SIZE.zw, t12 = fma(fma(p * MIDDLE, fma(f, vec2(2.0), vec2(-1.0)), f), OUT_SIZE.zw, fma(OUT_SIZE.zw, vec2(0.5), t0)), t3 = fma(OUT_SIZE.zw, vec2(2.5), t0);
    t0 = fma(OUT_SIZE.zw, vec2(-0.5), t0);
    vec3 c = textureLod(T, t12, 0.0).rgb * (w12.x * w12.y);
    c = fma(textureLod(T, vec2(t12.x, t0.y), 0.0).rgb, vec3(w12.x * w0.y), c);
    c = fma(textureLod(T, vec2(t0.x, t12.y), 0.0).rgb, vec3(w0.x * w12.y), c);
    c = fma(textureLod(T, vec2(t3.x, t12.y), 0.0).rgb, vec3(w3.x * w12.y), c);
    c = fma(textureLod(T, vec2(t12.x, t3.y), 0.0).rgb, vec3(w12.x * w3.y), c);
    return fma(c, vec3(s.x * s.y), c);                  // over 1 - sx sy, which is 0.965 at least; below 0 the target cuts
}

vec3 soft(sampler2D T, vec2 u)
{
    vec2 d = OUT_SIZE.zw * BLUR;
    return (textureLod(T, u + vec2(d.x, 0.0), 0.0).rgb + textureLod(T, u - vec2(d.x, 0.0), 0.0).rgb + textureLod(T, u + vec2(0.0, d.y), 0.0).rgb + textureLod(T, u - vec2(0.0, d.y), 0.0).rgb) * 0.25;
}

float unlog(float x) { return (log2(abs(x)) - 2.0) * (sign(x) * (1.0 / 6.0)); }
vec4 unlog(vec4 x) { return mix(x, (log2(abs(x)) - 2.0) * (sign(x) * (1.0 / 6.0)), greaterThanEqual(abs(x), vec4(4.0))); }

// The light around a pixel, this picture's less the last one's; nothing where there is hardly any.
vec3 light(vec3 l)
{
    float k = max(max(abs(l.r), abs(l.g)), abs(l.b));
    return l * clamp(fma(k, 25.0, -0.5), 0.0, 1.0);
}

void main()
{
    // Nearly everywhere: one motion.
    vec2 fc = gl_FragCoord.xy, e = fc * SCALE.xy;
    float same = textureLod(EVEN, e + REST.zw, 0.0).x;
    vec2 m = textureLod(MIXED, min(e, REST.xy), 0.0).xy;                  // all at once: one wait (sf240)
    vec4 lit4 = textureLod(LIGHT, fc * OUT_SIZE.zw * LIGHT_AT, 0.0);
    if (same > 0.5)
    {
        m *= SCALE.zw;
        bool stands = max(abs(m.x), abs(m.y)) < 0.004;                    // what stands still lies on its own pixels: one read is exact
        if (lit4.a < 0.2)
        {
            // Nearly everywhere: both pictures show the same.
            o = vec4(stands ? textureLod(NEWER, fc * OUT_SIZE.zw, 0.0).rgb : sharp(NEWER, m + (fc - 0.5)), 1.0);
            return;
        }
        vec3 a = textureLod(OLDER, fma(-m * BACK, OUT_SIZE.zw, fc * OUT_SIZE.zw), 0.0).rgb, b = stands ? textureLod(NEWER, fc * OUT_SIZE.zw, 0.0).rgb : sharp(NEWER, m + (fc - 0.5));
        // Both pictures show the surface here, and yet not the same thing: something in front of it that has no depth and no motion, a blow, a flame, sparks, or light that
        // changes. What was half way between them is neither, but nearest to the mean of both.
        if (same > 0.9)
        {
            vec3 d = abs(a - b);
            b = mix(b, a, clamp(fma(max(max(d.r, d.g), d.b), FX_GAIN, -FX_FROM * FX_GAIN), 0.0, 1.0) * (1.0 - TIME));
        }
        else b = fma(light(lit4.rgb), vec3(TIME - 1.0), b);      // this picture alone shows the place
        o = vec4(b, 1.0);
        return;
    }
    vec3 lit = light(lit4.rgb);
    vec2 uv = gl_FragCoord.xy * OUT_SIZE.zw, g = fma(uv, VIEW[130].xy, vec2(-0.5));
    vec2 c0 = clamp(floor(g), vec2(0.0), VIEW[130].xy - 2.0), f = clamp(g - c0, 0.0, 1.0), at = (c0 + 1.0) * TEXEL.xy;
    // the cells (0,1), (1,1), (1,0), (0,0): |x| >= 4 only the last picture shows it, |y| >= 4 a guess (fg_cells.glsl)
    vec4 rx = textureGather(CELLS, at, 0), ry = textureGather(CELLS, at, 1), t = abs(rx);
    float most_x = max(max(t.x, t.y), max(t.z, t.w)), least_x = min(min(t.x, t.y), min(t.z, t.w)), most_y = max(max(abs(ry.x), abs(ry.y)), max(abs(ry.z), abs(ry.w)));
    vec3 c;
    if (max(most_x, most_y) < 4.0 || (least_x >= 4.0 && most_y < 4.0))
    {
        // All of one picture. One motion, or edges to look at?
        vec4 mx = least_x >= 4.0 ? unlog(rx) : rx;
        vec2 hi = vec2(max(max(mx.x, mx.y), max(mx.z, mx.w)), max(max(ry.x, ry.y), max(ry.z, ry.w)));
        vec2 lo = vec2(min(min(mx.x, mx.y), min(mx.z, mx.w)), min(min(ry.x, ry.y), min(ry.z, ry.w)));
        vec2 apart = (hi - lo) * OUT_SIZE.xy * 0.25;
        if (max(apart.x, apart.y) <= SPLIT)
        {
            vec4 near = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y));
            vec2 m = vec2(dot(mx, near), dot(ry, near));
            o = vec4(least_x >= 4.0 ? textureLod(OLDER, fma(m, vec2(-TEXEL.w, TEXEL.w), uv), 0.0).rgb + lit * TIME : sharp(NEWER, fma(fma(m, vec2(TEXEL.z, -TEXEL.z), uv), OUT_SIZE.xy, vec2(-0.5))) - lit * (1.0 - TIME), 1.0);
            return;
        }
    }
    int j = f.x > 0.5 ? (f.y > 0.5 ? 1 : 2) : (f.y > 0.5 ? 0 : 3);
    if (abs(ry[j]) >= 4.0)
    {
        // A guess: soft, so that fine lines from another place do not flash there.
        float x = rx[j], y = unlog(ry[j]);
        c = abs(x) >= 4.0 ? soft(OLDER, fma(vec2(unlog(x), y), vec2(-TEXEL.w, TEXEL.w), uv)) + lit * TIME : soft(NEWER, fma(vec2(x, y), vec2(TEXEL.z, -TEXEL.z), uv)) - lit * (1.0 - TIME);
    }
    else
    {
        vec4 sum = vec4(0.0);
        for (int i = 0; i < 4; i++)
        {
            vec2 m = vec2(rx[i], ry[i]);
            bool old = abs(m.x) >= 4.0;
            if (old) m.x = unlog(m.x);
            if (abs(m.y) >= 4.0) m.y = unlog(m.y);
            vec3 b = textureLod(NEWER, fma(m, vec2(TEXEL.z, -TEXEL.z), uv), 0.0).rgb, a = textureLod(OLDER, fma(m, vec2(-TEXEL.w, TEXEL.w), uv), 0.0).rgb;
            vec3 e = abs(a + lit - b);
            float near = (i == 1 || i == 2 ? f.x : 1.0 - f.x) * (i < 2 ? f.y : 1.0 - f.y);
            float w = fma(near, exp2(-SOFT * ((old ? TAU : e.r + e.g + e.b) + DIST * (1.0 - near))), 1e-6);
            sum += vec4(old ? a + lit * TIME : b - lit * (1.0 - TIME), 1.0) * w;
        }
        c = sum.rgb * (1.0 / sum.w);
    }
    o = vec4(c, 1.0);
}
