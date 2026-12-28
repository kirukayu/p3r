#version 450 core
// The glow of small bright things, steady (sf242). The game takes its bloom from the scene after its own temporal antialiasing; ours stands at the end of the chain, so the bloom took the raw frame, whose samples
// sit elsewhere every time. A lamp or an eye smaller than a texel was in one frame and not in the next, and its glow, fifty texels wide, went on and off with it.
// Here: half the scene's size, right after the game has made that level (FDownsamplePS); all of the bloom is made of it. Every texel is mixed with what the last frame had there, by the motion of the nearest thing in it.
//   what has become brighter as a whole (all five texels) is so at once: a flash, a light that goes on
//   what is brighter in the last picture than anything around it now goes down by its share a frame: that is what a missed lamp looks like, and one that has gone out. Down by more than it goes up, and the glow
//   of what is missed often would be darker than it is on the mean (glow_gl.py: 89 %)
layout (binding = 0) uniform sampler2D NOW;         // the level the game has just made; point
layout (binding = 1) uniform sampler2D OLD;         // ours of the last frame; bilinear
layout (binding = 2) uniform sampler2D DEPTH;       // the scene's, reversed; point
layout (binding = 3) uniform sampler2D VELOCITY;    // UE's encoding; point
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours
{
    vec4 SIZE;      // xy: the level's view, texels; zw: 1 / the level's texture's size
    vec4 LAST;      // xy: the last frame's view in OLD, texels; zw: 1 / OLD's size
    vec4 FLAGS;     // x: 1 when there is no last frame to use
};
layout (location = 0) out vec4 o;
#ifndef SHARE_
#define SHARE_ 0.2
#endif

#ifndef REACH
#define REACH 3.0
#endif
#ifndef MANY
#define MANY 3.0
#endif
#ifndef PART
#define PART 0.6      // of the brighter one: a plain change ...
#endif
#ifndef LEAST
#define LEAST 0.05    // ... unless both are dark
#endif
#ifndef RIM
#define RIM 1.03      // so much nearer than this surface
#endif
float changed(vec3 a, vec3 b)
{
    float x = max(max(a.r, a.g), a.b), y = max(max(b.r, b.g), b.b);
    return abs(x - y) > max(max(x, y) * PART, LEAST) ? 1.0 : 0.0;
}

void main()
{
    vec2 fc = gl_FragCoord.xy, uv = fc / SIZE.xy, p = fc * SIZE.zw, c = fma(uv, VIEW[130].xy, VIEW[129].xy) * VIEW[132].zw, r = REACH * SIZE.zw, low = 0.5 * SIZE.zw, most = (SIZE.xy - 0.5) * SIZE.zw;
    vec4 d = textureGather(DEPTH, c);
    float z = max(max(d.x, d.y), max(d.z, d.w));
    // the texel that holds it: the gather's order is (0,1), (1,1), (1,0), (0,0) around the corner c
    vec2 at = d.x == z ? vec2(-0.5, 0.5) : d.y == z ? vec2(0.5, 0.5) : d.z == z ? vec2(0.5, -0.5) : vec2(-0.5, -0.5);
    vec2 v = textureLod(VELOCITY, fma(at, VIEW[132].zw, c), 0.0).xy, here = fma(uv, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec3 q = fma(VIEW[122].xyw, vec3(here.x), fma(VIEW[123].xyw, vec3(here.y), fma(VIEW[124].xyw, vec3(z), VIEW[125].xyw)));
    vec2 back = v.x > 0.0 ? fma(v, vec2(4.00801611), vec2(-2.00397754)) : here - q.xy / q.z, was = fma(back, vec2(-0.5, 0.5), uv), w = was * LAST.xy, end = LAST.xy - 0.5;
    // For the next frame, in the last channel: how near the nearest thing here is; below nought when it is one that moves by itself (the game writes a motion for it).
    float mine = v.x > 0.0 ? -z : z;
    // Such a thing stood in front of this surface in the last frame and is not here now: a hand, somebody walking by. What the history holds is its light and no lamp that was missed: the new one alone (sf272).
    // Until then a hand drew eight frames of haze behind it. (A post or a railing that the camera leaves behind is not asked: bright things behind thin bars would blink again, lag_gl.py: 34 -> 61 %.)
    vec4 o0 = textureLod(OLD, min(max(w, vec2(0.5)), end) * LAST.zw, 0.0);
    float many = max(FLAGS.x, 2.0 * max(abs(was.x - 0.5), abs(was.y - 0.5))) >= 1.0 ? 9.0 : 0.0;
    // This level and the last frame's, here and REACH texels to each side: reads that do not need each other, next to each other, five and five (all ten at once take 33 registers; six and four with the last frame's fourth channel 35).
#define OLD_(dx, dy) textureLod(OLD, min(max(w + vec2(dx, dy), vec2(0.5)), end) * LAST.zw, 0.0).rgb
    vec3 n0 = textureLod(NOW, p, 0.0).rgb, n1 = textureLod(NOW, vec2(min(p.x + r.x, most.x), p.y), 0.0).rgb, n2 = textureLod(NOW, vec2(max(p.x - r.x, low.x), p.y), 0.0).rgb;
    vec3 o1 = OLD_(REACH, 0.0);
    // A lamp smaller than a texel comes and goes in two or three texels of this level. Where most of a wider place has changed it is no lamp but a blow, a flame, something that went by: the new one alone.
    // (sf242 to sf255 mixed those too: a battle's glow was a quarter too dark when it came and drew itself out for ten frames when it went.)
    many += (o0.a < -z * RIM ? 9.0 : 0.0) + changed(o0.rgb, n0) + changed(o1, n1);
    vec3 lo = min(min(n0, n1), n2);
    vec3 n3 = textureLod(NOW, vec2(p.x, min(p.y + r.y, most.y)), 0.0).rgb, n4 = textureLod(NOW, vec2(p.x, max(p.y - r.y, low.y)), 0.0).rgb, o2 = OLD_(-REACH, 0.0), o3 = OLD_(0.0, REACH), o4 = OLD_(0.0, -REACH);
    many += changed(o2, n2) + changed(o3, n3) + changed(o4, n4);
    lo = min(lo, min(n3, n4));
    bool none = many >= MANY;
    o = vec4(none ? n0 : mix(max(o0.rgb, lo), n0, SHARE_), mine);
}
