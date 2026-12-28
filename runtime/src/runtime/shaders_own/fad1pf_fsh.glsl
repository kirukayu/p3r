#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define FG 1
#define NO_MARKS 1
#define MINE 1
#define TILES 1
#define DRAWN 1
#define FADES 1
#define PLATE 1
// The upscaler's first pass (../p3r_taau3.glsl, PASS 1 with BOX_TAPS 5, LOCK, EDGE, SLIM; FG 1 and 2 with the frame generation's marks), written for the machine (sf230): the same picture
// (same_gl.py), fewer steps: places stay floats, sizes come from the runtime, "uncovered" is asked without a division.
layout (binding = 0) uniform sampler2D COLOR;       // display values after the tone mapper; all point sampled
layout (binding = 1) uniform sampler2D DEPTH;       // reversed
layout (binding = 2) uniform sampler2D VELOCITY;    // UE's encoding
layout (binding = 4) uniform sampler2D STENCIL;
layout (binding = 5) uniform sampler2D BEFORE;      // last frame's o_depth
layout (binding = 3) uniform sampler2D LAST;        // last frame's o_motion
#ifdef KEEP
layout (binding = 6) uniform sampler2D BOXMIN0;     // last frame's o_min and o_max, bilinear
layout (binding = 7) uniform sampler2D BOXMAX0;
#endif
#ifdef PLATE
#ifndef BEHIND_Z_UNIT
#define BEHIND_Z_UNIT 6
#endif
layout (binding = BEHIND_Z_UNIT) uniform sampler2D BEHIND_Z;    // the depth of the world behind people in the last picture (../plate), the output's size, -1: nobody knows; point
#ifndef PLATE_FIT
#define PLATE_FIT 0.06   // the depth remembered may be so far off this surface's
#endif
#endif
#ifdef FADES
layout (binding = 7) uniform sampler2D FADED;       // whoever fades before the camera, all of them (../../fade: their depth; its last byte: how far); a target of its own size; point
#endif
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS; };      // FLAGS.zw: half of what is left of the way to this picture from the first and the second made one
layout (binding = 2, std140) uniform Fast { vec4 INPUT, COLOUR, MORE; vec4 SHARE; vec4 PAST; };      // SHARE.xy: the last view's size over BEFORE's; PAST.xy: its jitter, over BEFORE's size too
layout (location = 0) out vec4 o_motion;
layout (location = 1) out vec4 o_min;
layout (location = 2) out vec4 o_max;
layout (location = 3) out vec4 o_depth;
#ifdef TILES
// (sf285) The tiles of 32 x 32 output pixels that somebody is in, or four texels beside: ../plate draws in those alone. By the way: a pass of its own had to ask for every texel again, in a loop, 1.4 ms.
layout (binding = 0, r8) writeonly uniform image2D TILE_MAP;
#endif
#if defined(FG) && !defined(NO_MARKS)       // NO_MARKS (sf275): the last bits alone, for pictures ahead of time (../../framegen/ahead), which mark later
// Every texel also marks the cell where its surface was at the made picture's time; the nearest surface wins. 14 bits depth (a half float's), 1: this picture has it (0: only the last one,
// fg_older.glsl), the way from the cell to the texel, x + 256 (9 bits) and y + 128 (8).
layout (binding = 0, r32ui) uniform coherent uimage2D MID;
#if FG > 1
layout (binding = 1, r32ui) uniform coherent uimage2D MID2;
#endif
#endif
const vec3 LUMA = vec3(0.25, 0.5, 0.25);
#ifndef SOLE
#define SOLE 0.95        // (sf498) the floor right below somebody's sole in the picture is nearer than the sole, by a hundredth or two: the nearest texel round the sole's last row was the floor's, and so were its motion and its depth. A dash of one pixel stayed under every shoe. As close as that, whoever is drawn once more keeps what is his
#endif
#define BOX_STILL 1.75
#define BOX_MOVE 1.0
#define RIDGE 0.04
#define EDGE 1.0
#ifndef KEEP_KIND
#define KEEP_KIND 0
#endif
#ifndef KEEP_GAIN
#define KEEP_GAIN 1.0
#endif
#ifndef KEEP_AGE
#define KEEP_AGE 0.34
#endif
#ifndef GONE
#define GONE 1.0         // output pixels a frame: the rim of something nearer that moved so much against this surface is not an edge any more where it was
#endif
#ifndef RIM
#define RIM 1.03          // so much nearer in the last picture: the rim of something else
#endif
#ifndef NEARER
#define NEARER 1.03     // what moves by itself: this much nearer in the last picture was something else, an arm, the other leg
#endif

// (sf359) A battle's back wall is a mesh with bones, since its panels slide: the game writes a velocity for it, 40 % of the screen, and all of it was taken for somebody (plate, marks: 2 ms). What is farther than 33 m and goes its own way by less than
// 0.15 of a pixel is the world. (Its motion stays the game's own.)
#ifndef FAR_STILL
#define FAR_STILL 0.003
#endif
#define STANDS 0.3
// (sf410) What is too big for somebody (15 m and more, ../../framegen/people), a battle's back wall whose panels slide, writes the fourth number of the velocity target and not the third. It goes its own way, and all the same it is the ground behind people: the plate has to learn it (it was unknown behind the hero, and a sword stood dark in its own trail,
// film zr.att0.2). The last bit of the way says so; the depth's says that it moves.
#ifndef BIG
#ifdef BENCH_BIG
#define BIG(v, z) (v.z <= 0.0 && z < FAR_STILL)
#else
#define BIG(v, z) (v.z <= 0.0 && v.w > 0.0)
#endif
#endif

void main()
{
#ifdef TILES
    // First of all, while there is nothing else to keep (32 registers).
    vec2 t_ = (min(max(gl_FragCoord.xy, vec2(1.5)), VIEW[130].xy - 1.5) + VIEW[129].xy) * VIEW[132].zw, v_ = textureLod(VELOCITY, t_, 0.0).xy;
    bool there = v_.x > 0.0;
    if (there)
    {
        float z_ = textureLod(DEPTH, t_, 0.0).x;
        if (z_ < FAR_STILL)
        {
            vec2 s_ = fma(gl_FragCoord.xy * VIEW[130].zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
            vec3 p_ = fma(VIEW[124].xyw, vec3(z_), fma(VIEW[122].xyw, vec3(s_.x), fma(VIEW[123].xyw, vec3(s_.y), VIEW[125].xyw)));
            vec2 o_ = abs(fma(v_, vec2(4.00801611), vec2(-2.00397754)) - s_ + p_.xy / p_.z) * OUT_SIZE.xy;
            there = max(o_.x, o_.y) >= STANDS;
        }
    }
    if (there)
    {
        vec2 s = VIEW[130].zw * OUT_SIZE.xy * (1.0 / 32.0); ivec4 k = ivec4(fma(gl_FragCoord.xyxy, s.xyxy, (vec4(-5.0, -5.0, 5.0, 5.0) - VIEW[152].zwzw) * s.xyxy));
        imageStore(TILE_MAP, k.xy, vec4(1.0)); imageStore(TILE_MAP, k.zy, vec4(1.0)); imageStore(TILE_MAP, k.xw, vec4(1.0)); imageStore(TILE_MAP, k.zw, vec4(1.0));
    }
#endif
    vec2 fc = gl_FragCoord.xy, T = VIEW[132].zw, kuv = (min(max(fc, vec2(1.5)), VIEW[130].xy - 1.5) + VIEW[129].xy) * T;
    vec3 c0 = textureLod(COLOR, kuv, 0.0).rgb, cu = textureLodOffset(COLOR, kuv, 0.0, ivec2(0, -1)).rgb, cl = textureLodOffset(COLOR, kuv, 0.0, ivec2(-1, 0)).rgb;
    vec3 cr = textureLodOffset(COLOR, kuv, 0.0, ivec2(1, 0)).rgb, cd = textureLodOffset(COLOR, kuv, 0.0, ivec2(0, 1)).rgb;
    vec3 mean = (c0 + cu + cl + cr + cd) * 0.2, m2 = fma(cd, cd, fma(cr, cr, fma(cl, cl, fma(cu, cu, c0 * c0))));
    vec3 dev = sqrt(abs(fma(m2, vec3(0.2), -mean * mean)));
    // Both neighbours across the line differ the same way.
    float l0 = dot(c0, LUMA);
    vec2 a0 = vec2(dot(cl, LUMA), dot(cu, LUMA)) - l0, a1 = vec2(dot(cr, LUMA), dot(cd, LUMA)) - l0, ridge2 = max(min(a0, a1), min(-a0, -a1));
    if (max(ridge2.x, ridge2.y) > RIDGE) dev.x = -dev.x - 1.0;                 // kept in dev's sign, so that the pass fits into 32 registers
    vec3 least = min(min(min(c0, cu), min(cl, cr)), cd), most = max(max(max(c0, cu), max(cl, cr)), cd);
    // Four reads that do not need each other, next to each other: the GPU waits for them once (sf240; chains.py counts).
    vec4 g0 = textureGather(DEPTH, fma(vec2(-0.5), T, kuv)), g1 = textureGather(DEPTH, fma(vec2(0.5), T, kuv));
#ifdef DRAWN
    // (sf406) The game holds a velocity to two units of clip space. Who goes past close to the camera goes farther in a frame: 0 then, as where none was written, and a piece of his head was a wall that stood there (film zq.left). Who is drawn once more has a third number.
    vec3 vel_ = textureLod(VELOCITY, kuv, 0.0).xyz; vec2 v0 = vec2(max(vel_.x, min(vel_.z, 1e-6)), vel_.y);
#else
    vec2 v0 = textureLod(VELOCITY, kuv, 0.0).xy;
#endif
    float st = textureLod(STENCIL, kuv, 0.0).y;
    float left = max(g0.x, g0.w), up = max(g0.z, g0.w), right = max(g1.z, g1.y), down = max(g1.x, g1.y);
    float z = max(g0.y, max(max(left, up), max(right, down)));
    float round_ = max(z, max(max(g0.x, g0.z), max(g1.x, g1.z)));       // with the corners the two gathers hold
    // step(z, side) is 1 for the side that holds the nearest depth; nothing moves where the texel itself is the nearest.
    vec2 zo = (step(vec2(z), vec2(right, down)) - step(vec2(z), vec2(left, up))) * (1.0 - step(z, g0.y));
    vec2 screen = fma(fc * VIEW[130].zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec3 all_ = fma(VIEW[122].xyw, vec3(screen.x), fma(VIEW[123].xyw, vec3(screen.y), VIEW[125].xyw));
    vec3 p = fma(VIEW[124].xyw, vec3(g0.y), all_);
    vec2 back0 = v0.x > 0.0 ? fma(v0, vec2(4.00801611), vec2(-2.00397754)) : fma(p.xy, vec2(-1.0 / p.z), screen);
    p = fma(VIEW[124].xyw, vec3(z), all_);
#ifdef DRAWN
    // (sf368) Whoever is drawn once more between two poses (../../framegen/people): their draws write all four numbers, those of whoever is not the first two alone.
    vec4 v = textureLod(VELOCITY, fma(zo, T, kuv), 0.0);
    v.x = max(v.x, min(v.z, 1e-6));
    if (v.z <= 0.0 && vel_.z > 0.0 && g0.y >= z * SOLE) { v = vec4(max(vel_.x, 1e-6), vel_.yz, 0.0); z = g0.y; p = fma(VIEW[124].xyw, vec3(z), all_); }        // (sf498)
#else
    vec2 v = textureLod(VELOCITY, fma(zo, T, kuv), 0.0).xy;
#endif
    vec2 back = v.x > 0.0 ? fma(v.xy, vec2(4.00801611), vec2(-2.00397754)) : fma(p.xy, vec2(-1.0 / p.z), screen);
#ifdef DRAWN
    v.x = v.z > 0.0 ? 2.0 : BIG(v, z) ? 1.25 : v.x;               // (one number to keep, not three; w: ../../fade/fade_even.glsl)
#endif
    vec2 px = back * OUT_SIZE.xy, apart = (back0 - back) * OUT_SIZE.xy;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);
    // The box is done before the questions about the last picture: eight numbers to keep meanwhile, not twelve (32 registers).
    // Wide for still pixels, one sigma when moving; half for what asks to be responsive (particles).
    bool ridge = dev.x <= -1.0;
    if (ridge) dev.x = -dev.x - 1.0;
    bool answer = (floatBitsToUint(st) & 8u) != 0u;
    float width = answer ? 0.5 : fma(moving, BOX_MOVE - BOX_STILL, BOX_STILL);
    o_min = vec4(max(least, fma(dev, vec3(-width), mean)), dot(apart, apart) > EDGE * EDGE ? 1.0 : 0.0);
    o_max = vec4(min(most, fma(dev, vec3(width), mean)), ridge && !answer ? 1.0 : 0.0);
    // Uncovered: where this surface was last frame, something clearly nearer stood in front of it. The farthest of the four depths there, so that an edge next to the surface does not count.
    vec4 was = textureGather(BEFORE, fma(screen - back, vec2(0.5, -0.5), vec2(0.5)) * SHARE.xy);
    // Its own depth last frame, the camera's move alone, by VIEW[122..125]'s third row (sf253): a camera that goes back 42 cm in a frame, as the game's does in the middle of a turn, takes a wall 5 m away 8 % farther,
    // and against this frame's depth nearly the whole picture passed for uncovered and lost its history. Never less than this frame's: people move with the camera. Both sides times w: no division.
#ifdef DEPTH_NOW
    bool fresh = min(min(was.x, was.y), min(was.z, was.w)) >= fma(z, 1.075, 2.5e-8);
#else
    float then_ = fma(VIEW[124].z, z, fma(VIEW[122].z, screen.x, fma(VIEW[123].z, screen.y, VIEW[125].z)));
    then_ = max(z * p.z, then_);
    bool fresh = min(min(was.x, was.y), min(was.z, was.w)) * p.z >= fma(then_, 1.075, 2.5e-8 * p.z);
#endif
#ifdef FG
    // (sf263) Whether both pictures show this surface, for the made pictures: people write their own motion, floors and walls never do. A shoe lies so close to the floor that the depths cannot tell the two apart: where
    // the last picture had something that moves by itself and this one has not, it is gone from there. Before, a made picture held half of the shoe where it had been. The last bit of the depth says for the next frame
    // what moves by itself, the last bit of the motion's y that both show the place.
    bool lives = v.x > 0.0;
    if (lives && z < FAR_STILL) { vec2 o_ = abs(back - screen + p.xy / p.z) * OUT_SIZE.xy; lives = max(o_.x, o_.y) >= STANDS; }
    uint lived = (packHalf2x16(was.xy) | packHalf2x16(was.zw)) & 0x10001u;
    bool seen = lives ? max(max(was.x, was.y), max(was.z, was.w)) * p.z <= then_ * NEARER : lived == 0u;
    seen = seen && max(abs(screen.x - back.x), abs(screen.y - back.y)) < 1.0;     // (12-25) what has come in over the edge the last picture has not shown: its last column was taken for what lay there, and a ghost of it stood along the side of every picture of a turn
#endif
    // (sf270) The rim of something nearer that went its own way was here in the last picture, and nothing nearer is round here now: it has gone. The picture's memory of it, held for thin lines, goes too: it stayed as a line for two or
    // three frames behind whatever moves off (../rest_gl.py). (BEFORE is the nearest of a cross: near a contour that stands, depth alone would ask again and again. So: only where the thing moved.)
    bool rim = !fresh && round_ <= g0.y * 1.03 && max(max(was.x, was.y), max(was.z, was.w)) * p.z > then_ * RIM;
    if (rim)
    {
        vec2 at_ = fma(screen - back, vec2(0.5, -0.5), vec2(0.5)) * SHARE.xy;
        vec4 m_ = abs(textureGather(LAST, at_, 0) - back.x);
        float way = max(max(m_.x, m_.y), max(m_.z, m_.w)) * OUT_SIZE.x;
        m_ = abs(textureGather(LAST, at_, 1) - back.y);
        way = max(way, max(max(m_.x, m_.y), max(m_.z, m_.w)) * OUT_SIZE.y);
        if (way > GONE * 2.0) o_min.w = 1.0;                              // as at an edge between two motions: no hold, and the new picture comes in faster. (All of the history gone: 14 to 20 % more blinking behind whatever runs.)
    }
#ifdef FADES
    // (sf368) Whoever fades is drawn once more as well (../../framegen/people). The pattern has left holes in what their draws write, and a faint one has the motion and the depth of what is seen through them: the marks have all of them.
    {
        vec2 k_ = min(max(fc, vec2(1.5)), VIEW[130].xy - 1.5) + VIEW[129].xy, s_ = 1.0 / vec2(textureSize(FADED, 0));
        vec4 f0 = textureGather(FADED, (k_ - 0.5) * s_), f1 = textureGather(FADED, (k_ + 0.5) * s_);
        uvec4 c0_ = floatBitsToUint(f0) & 0xFFu, c1_ = floatBitsToUint(f1) & 0xFFu; float at_ = max(z * 0.998, 1e-7);
        vec4 on = step(vec4(at_), f0) * vec4(lessThan(c0_, uvec4(249u))) + step(vec4(at_), f1) * vec4(lessThan(c1_, uvec4(249u)));
        if (on.x + on.y + on.z + on.w > 0.5)
        {
            // (sf410) 1 to the last step is what ../../fade/fade_put.glsl writes; who is drawn and what is big write a number of their own there.
            vec4 w_ = step(vec4(0.99999), textureGather(VELOCITY, kuv + vec2(-1.0, -1.0) * T, 3)) + step(vec4(0.99999), textureGather(VELOCITY, kuv + vec2(1.0, -1.0) * T, 3)) + step(vec4(0.99999), textureGather(VELOCITY, kuv + vec2(-1.0, 1.0) * T, 3)) + step(vec4(0.99999), textureGather(VELOCITY, kuv + T, 3));
            if (w_.x + w_.y + w_.z + w_.w > 0.0)
            {
                // (sf375) The depth here is not his. If it is nobody's who is drawn once more, it is written as none at all: then ../../framegen/people knows that nothing but the world is behind him.
                if (v.x < 1.5) z = 0.0;
                lives = true; v.x = 2.0;
#ifdef TILES
                // (sf368b) ... and their tiles: by the motion alone nobody was there as long as less than half of them is, the world behind them was not kept, and a picture with them in it passed for it: squares of another place, and later their pale outline beside them.
                vec2 s = VIEW[130].zw * OUT_SIZE.xy * (1.0 / 32.0); ivec4 k = ivec4(fma(gl_FragCoord.xyxy, s.xyxy, (vec4(-5.0, -5.0, 5.0, 5.0) - VIEW[152].zwzw) * s.xyxy));
                imageStore(TILE_MAP, k.xy, vec4(1.0)); imageStore(TILE_MAP, k.zy, vec4(1.0)); imageStore(TILE_MAP, k.xw, vec4(1.0)); imageStore(TILE_MAP, k.zw, vec4(1.0));
#endif
            }
        }
    }
#endif
#ifdef FG
    bool both = !fresh && seen;
#endif

#ifdef KEEP
    // (sf264) What the last frames showed of this surface belongs to it as well, less and less of it: a thin thing the jitter misses in this frame is not wiped out of the history (../line_gl.py: 0.6 to 0.7 dB in motion).
    if (!fresh && !answer && moving > 0.0)
    {
        vec2 q = fma(fma(screen - back, vec2(0.5, -0.5), vec2(0.5)), SHARE.xy, PAST.xy);
        vec3 l0 = textureLod(BOXMIN0, q, 0.0).rgb;
        vec4 h0 = textureLod(BOXMAX0, q, 0.0);
#if KEEP_KIND == 1       // only where the last frame saw a thin line
        float k = KEEP * clamp(h0.w * KEEP_GAIN, 0.0, 1.0);
        if (!ridge) o_max.w = clamp(h0.w - KEEP_AGE, 0.0, 1.0);
#elif KEEP_KIND == 2     // only where this frame or the last one saw one
        float k = KEEP * max(ridge ? 1.0 : 0.0, clamp(h0.w * KEEP_GAIN, 0.0, 1.0));
#else
        float k = KEEP;
#endif
        o_min.rgb = min(o_min.rgb, mix(o_min.rgb, l0, k)); o_max.rgb = max(o_max.rgb, mix(o_max.rgb, h0.rgb, k));
    }
#endif
#ifdef FG
#ifdef PLATE
    // (sf278) The world where people stood in the last picture, or so close to them that they are in its colour: its own memory, if anybody has seen it. y goes into the range x has for "no history".
    bool behind = false;
    if (!lives && lived != 0u)
    {
        vec4 za4 = textureGather(BEHIND_Z, fma(screen - back, vec2(0.5, -0.5), vec2(0.5)));          // the four that a bilinear read there takes; what nobody knows is -1
        float za = max(max(za4.x, za4.y), max(za4.z, za4.w)), zt = fma(VIEW[124].z, z, fma(VIEW[122].z, screen.x, fma(VIEW[123].z, screen.y, VIEW[125].z)));
        behind = za >= 0.0 && abs(fma(za, p.z, -zt)) <= PLATE_FIT * zt + 2.5e-8 * p.z;
        if (behind) { fresh = false; o_min.w = 0.0; back.y = (back.y < 0.0 ? -1.0 : 1.0) * exp2(fma(min(abs(back.y), 2.2), 6.0, 2.0)); }
    }
#endif
    // Uncovered texels keep their motion, x in a range pass 2 takes for "no history" (4 and up), as 8.0 below.
    o_motion = vec4(unpackHalf2x16((packHalf2x16(back) & ~0x10000u) | (both ? 0x10000u : 0u)), 0.0, 0.0);
    if (fresh) o_motion.x = (back.x < 0.0 ? -1.0 : 1.0) * exp2(fma(min(abs(back.x), 2.2), 6.0, 2.0));
#ifdef MINE
    // (sf278) Whose motion it is, in the last bit of x: a question of ../plate and ../people.
#ifdef DRAWN
    o_motion.x = unpackHalf2x16((packHalf2x16(vec2(o_motion.x, 0.0)) & ~1u) | (lives && abs(v.x - 1.25) > 0.1 ? 1u : 0u)).x;
#else
    o_motion.x = unpackHalf2x16((packHalf2x16(vec2(o_motion.x, 0.0)) & ~1u) | (lives ? 1u : 0u)).x;
#endif
#endif
#ifndef NO_MARKS
    vec2 path = back * vec2(-VIEW[130].x, VIEW[130].y), here = fc - VIEW[152].zw, at = fc - 0.5;
    uint mark = (packHalf2x16(vec2(z, 0.0)) << 18) | 0x20000u;
    vec2 cell = floor(fma(path, FLAGS.zz, here)), way = at - cell;
    if (abs(way.x) < 256.0 && abs(way.y) < 128.0) imageAtomicMax(MID, ivec2(cell), mark | uint(fma(way.x, 256.0, way.y + 65664.0)));
#if FG > 1
    cell = floor(fma(path, FLAGS.ww, here)); way = at - cell;
    if (abs(way.x) < 256.0 && abs(way.y) < 128.0) imageAtomicMax(MID2, ivec2(cell), mark | uint(fma(way.x, 256.0, way.y + 65664.0)));
#endif
#endif
#else
    o_motion = vec4(fresh ? vec2(8.0) : back, 0.0, 0.0);
#endif
#ifdef FG
#ifdef DRAWN
    o_depth = vec4(unpackHalf2x16((packHalf2x16(vec2(z, 0.0)) & (lives ? ~3u : ~1u)) | (lives ? (v.x > 1.5 ? 3u : 1u) : 0u)).x);
#else
    o_depth = vec4(unpackHalf2x16((packHalf2x16(vec2(z, 0.0)) & ~1u) | (lives ? 1u : 0u)).x);
#endif
#else
    o_depth = vec4(z);
#endif
}
