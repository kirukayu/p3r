#version 450 core
#extension GL_EXT_shader_image_load_formatted : enable
#define PLATE 1
#define FG 1
#define KEEP_AT 1
#define DRAWN 1
#define FADES 1
// The upscaler's first pass (pass1.glsl; FG: with FG, NO_MARKS, MINE, TILES, and PLATE, as beside pictures ahead of time; without: as it is when none are made), the same numbers with fewer instructions, one read less and three waits for memory instead of five: whose motion and what depth first, the colours' box last.
// For the picture without its rim of 2 texels (there no clamp to the view does anything; the rim is the old module's) and a view that begins at the texture's corner (VIEW[129].xy = 0).
layout (binding = 0) uniform sampler2D COLOR;       // display values after the tone mapper; all point sampled
layout (binding = 1) uniform sampler2D DEPTH;       // reversed
layout (binding = 2) uniform sampler2D VELOCITY;    // UE's encoding
layout (binding = 4) uniform sampler2D STENCIL;
layout (binding = 5) uniform sampler2D BEFORE;      // last frame's o_depth
layout (binding = 3) uniform sampler2D LAST;        // last frame's o_motion
#ifdef PLATE
layout (binding = 6) uniform sampler2D BEHIND_Z;    // the depth of the world behind people in the last picture, the output's size, -1: nobody knows; point
#define PLATE_FIT 0.06
#endif
#ifdef FADES
layout (binding = 7) uniform sampler2D FADED;       // whoever fades before the camera, all of them (../../../fade: their depth; its last byte: how far), as large as INPUT.zw says; point
#endif
layout (binding = 0, std140) uniform View { vec4 VIEW[160]; };
layout (binding = 1, std140) uniform Ours { vec4 OUT_SIZE, FLAGS; };
layout (binding = 2, std140) uniform Fast
{
    vec4 INPUT, COLOUR, MORE, SHARE, PAST, K0, K1, K2, K3;
    vec4 Q0;        // xy: half of 1 / the colour texture's size; zw: half of SHARE.xy
    vec4 Q1;        // xy: a texel of the view to tiles of 32 x 32 output pixels; z: 4.00801611; w: -2.00397754
    vec4 Q2;        // where the tiles 5 texels to the left and up, right and down of a texel begin
    vec4 Q3;        // x: 0.04; y: -0.75; z: 1.75; w: the smallest half float that is not denormal
};
layout (location = 0) out vec2 o_motion;       // (as many numbers as the target keeps: the others were moves)
layout (location = 1) out vec4 o_min;
layout (location = 2) out vec4 o_max;
layout (location = 3) out float o_depth;
#ifdef FG
layout (binding = 0, r8) writeonly uniform image2D TILE_MAP;
#endif
const vec3 LUMA = vec3(0.25, 0.5, 0.25);
#ifndef SOLE
#define SOLE 0.95        // (sf498) the floor right below somebody's sole in the picture is nearer than the sole, by a hundredth or two: the nearest texel round the sole's last row was the floor's, and so were its motion and its depth. A dash of one pixel stayed under every shoe. As close as that, whoever is drawn once more keeps what is his
#endif
#define RIDGE Q3.x
#define EDGE 1.0
#define GONE 1.0
#define NEARER 1.03
float far_range(float x) { return (x < 0.0 ? -1.0 : 1.0) * exp2(fma(min(abs(x), 2.2), 6.0, 2.0)); }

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
    vec2 fc = gl_FragCoord.xy, T = VIEW[132].zw, kuv = fc * T;
    vec4 g0 = textureGather(DEPTH, kuv - Q0.xy), g1 = textureGather(DEPTH, kuv + Q0.xy);
#ifdef DRAWN
    // (sf406) The game holds a velocity to two units of clip space. Who goes past close to the camera goes farther in a frame: 0 then, as where none was written, and a piece of his head was a wall that stood there (film zq.left). Who is drawn once more has a third number.
    vec3 vel_ = textureLod(VELOCITY, kuv, 0.0).xyz; vec2 v0 = vec2(max(vel_.x, min(vel_.z, 1e-6)), vel_.y);
#else
    vec2 v0 = textureLod(VELOCITY, kuv, 0.0).xy;
#endif
    float st = textureLod(STENCIL, kuv, 0.0).y;
#ifdef FG
    bool there = v0.x > 0.0;
    if (there && g0.y < FAR_STILL)
    {
        vec2 s_ = fma(fc * VIEW[130].zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
        vec3 p_ = fma(VIEW[124].xyw, vec3(g0.y), fma(VIEW[122].xyw, vec3(s_.x), fma(VIEW[123].xyw, vec3(s_.y), VIEW[125].xyw)));
        vec2 o_ = abs(fma(v0, Q1.zz, vec2(-2.00397754)) - s_ + p_.xy / p_.z) * OUT_SIZE.xy;
        there = max(o_.x, o_.y) >= STANDS;
    }
    if (there)
    {
        ivec4 k = ivec4(fma(fc.xyxy, Q1.xyxy, Q2));
        imageStore(TILE_MAP, k.xy, vec4(1.0)); imageStore(TILE_MAP, k.zy, vec4(1.0)); imageStore(TILE_MAP, k.xw, vec4(1.0)); imageStore(TILE_MAP, k.zw, vec4(1.0));
    }
#endif
    float left = max(g0.x, g0.w), up = max(g0.z, g0.w), right = max(g1.z, g1.y), down = max(g1.x, g1.y);
    float z = max(g0.y, max(max(left, up), max(right, down)));
    float corners = max(max(g0.x, g0.z), max(g1.x, g1.z));
    // step(z, side) is 1 for the side that holds the nearest depth; nothing moves where the texel itself is the nearest.
    vec2 zo = step(vec2(z), vec2(right, down)) - step(vec2(z), vec2(left, up));
    if (g0.y >= z) zo = vec2(0.0);
    vec2 screen = fma(fc * VIEW[130].zw, vec2(2.0, -2.0), vec2(-1.0, 1.0));
    vec3 all_ = fma(VIEW[122].xyw, vec3(screen.x), fma(VIEW[123].xyw, vec3(screen.y), VIEW[125].xyw));
    vec3 p = fma(VIEW[124].xyw, vec3(g0.y), all_);
    vec2 back0 = v0.x > 0.0 ? fma(v0, Q1.zz, vec2(-2.00397754)) : fma(p.xy, vec2(-1.0 / p.z), screen);
    p = fma(VIEW[124].xyw, vec3(z), all_);
#ifdef DRAWN
    // (sf368) Whoever is drawn once more (../../../framegen/people): their draws write all four numbers.
    vec4 v = textureLod(VELOCITY, fma(zo, T, kuv), 0.0);
    v.x = max(v.x, min(v.z, 1e-6));
    if (v.z <= 0.0 && vel_.z > 0.0 && g0.y >= z * SOLE) { v = vec4(max(vel_.x, 1e-6), vel_.yz, 0.0); z = g0.y; p = fma(VIEW[124].xyw, vec3(z), all_); }        // (sf498)
    uint more = v.z > 0.0 ? 2u : BIG(v, z) ? 4u : 0u;       // (one number to keep, not three)
#else
    vec2 v = textureLod(VELOCITY, fma(zo, T, kuv), 0.0).xy;
#endif
    vec2 back = v.x > 0.0 ? fma(v.xy, Q1.zz, vec2(-2.00397754)) : fma(p.xy, vec2(-1.0 / p.z), screen);
    vec2 px = back * OUT_SIZE.xy, apart = (back0 - back) * OUT_SIZE.xy;
    float moving = clamp(sqrt(dot(px, px)) * 0.025, 0.0, 1.0);
    
#ifdef FG
    bool lives = v.x > 0.0;
    if (lives && z < FAR_STILL) { vec2 o_ = abs(back - screen + p.xy / p.z) * OUT_SIZE.xy; lives = max(o_.x, o_.y) >= STANDS; }
#ifdef FADES
    more |= lives ? 8u : 0u;            // (in the same number: one register fewer)
#define LIVES ((more & 8u) != 0u)
#else
#define LIVES lives
#endif
#endif
    // Wide for still pixels, one sigma when moving; half for what asks to be responsive (particles).
    float width = (floatBitsToUint(st) & 8u) != 0u ? 0.5 : fma(moving, -0.75, 1.75), edge = float(dot(apart, apart) > EDGE * EDGE);
    // Uncovered: where this surface was last frame, something clearly nearer stood in front of it. The farthest of the four depths there, so that an edge next to the surface does not count.
    vec2 at_ = vec2(screen.x - back.x + 1.0, 1.0 - (screen.y - back.y)) * Q0.zw;
    vec4 was = textureGather(BEFORE, at_);
#ifdef FADES
    // (sf512) Is anybody who fades within a texel of here, and not behind what is seen? Asked beside the last picture's depth, and one number is kept.
    vec4 f0 = textureGather(FADED, (fc - 0.5) * INPUT.zw), f1 = textureGather(FADED, (fc + 0.5) * INPUT.zw); float least_ = max(z * 0.998, 1e-7);
    bool faint = false;
#define FAINT(v) if (v >= least_ && (floatBitsToUint(v) & 0xFFu) < 249u) faint = true;
    FAINT(f0.x) FAINT(f0.y) FAINT(f0.z) FAINT(f0.w) FAINT(f1.x) FAINT(f1.y) FAINT(f1.z) FAINT(f1.w)
#endif
    // Its own depth last frame, the camera's move alone, by VIEW[122..125]'s third row (sf253), never less than this frame's. Both sides times w: no division.
    float mine = fma(VIEW[124].z, z, fma(VIEW[122].z, screen.x, fma(VIEW[123].z, screen.y, VIEW[125].z))), then_ = max(z * p.z, mine);
    float farthest = min(min(was.x, was.y), min(was.z, was.w)), nearest = max(max(was.x, was.y), max(was.z, was.w)) * p.z;
    bool fresh = farthest * p.z >= fma(then_, 1.075, 2.5e-8 * p.z);
#ifdef FG
    // Whether anything that moves by itself was there: the last bit of the four half floats, which is bit 13 of what the read makes of them (of one too small for that the bits are asked themselves).
    uvec4 wb = floatBitsToUint(was); uint lived = (wb.x | wb.y | wb.z | wb.w) & 0x2000u;
    if (farthest < Q3.w) lived = (packHalf2x16(vec2(was.x, 0.0)) | packHalf2x16(vec2(was.y, 0.0)) | packHalf2x16(vec2(was.z, 0.0)) | packHalf2x16(vec2(was.w, 0.0))) & 1u;       // (one by one: of a short block the compiler makes no jump, and all pay for it)
#endif
    bool stood = nearest > then_ * NEARER;     // (NEARER is RIM)
#ifdef FG
    bool seen = LIVES ? !stood : lived == 0u;
#endif
    // (sf270) The rim of something nearer that went its own way was here in the last picture, and nothing nearer is round here now: it has gone.
    if (stood)
    {
        if (!fresh && max(z, corners) <= g0.y * 1.03)
        {
            vec4 m_ = abs(textureGather(LAST, at_, 0) - back.x);
            float way = max(max(m_.x, m_.y), max(m_.z, m_.w)) * OUT_SIZE.x;
            m_ = abs(textureGather(LAST, at_, 1) - back.y);
            way = max(way, max(max(m_.x, m_.y), max(m_.z, m_.w)) * OUT_SIZE.y);
            if (way > GONE * 2.0) edge = 1.0;
        }
    }
#ifdef FADES
    // (sf368) Whoever fades is drawn once more as well (../../../framegen/people). The pattern has left holes in what their draws write, and a faint one has the motion and the depth of what is seen through them: the marks have all of them.
    bool his = false;
    if (faint)
    {
        // (sf410) 1 to the last step is what ../../../fade/fade_put.glsl writes; who is drawn and what is big write a number of their own there.
        vec4 a_ = textureGather(VELOCITY, fma(vec2(-1.0, -1.0), T, kuv), 3), b_ = textureGather(VELOCITY, fma(vec2(1.0, -1.0), T, kuv), 3), c_ = textureGather(VELOCITY, fma(vec2(-1.0, 1.0), T, kuv), 3), d_ = textureGather(VELOCITY, kuv + T, 3);
        a_ = max(max(a_, b_), max(c_, d_));
        if (max(max(a_.x, a_.y), max(a_.z, a_.w)) >= 0.99999)
        {
            his = true;
            // (sf368b) ... and their tiles: by the motion alone nobody was there as long as less than half of them is, the world behind them was not kept, and a picture with them in it passed for it: squares of another place, and later their pale outline beside them.
            ivec4 k = ivec4(fma((kuv * VIEW[132].xy).xyxy, Q1.xyxy, Q2));
            imageStore(TILE_MAP, k.xy, vec4(1.0)); imageStore(TILE_MAP, k.zy, vec4(1.0)); imageStore(TILE_MAP, k.xw, vec4(1.0)); imageStore(TILE_MAP, k.zw, vec4(1.0));
        }
    }
#endif
#ifdef FG
    bool both = !fresh && seen && max(abs(screen.x - back.x), abs(screen.y - back.y)) < 1.0;     // (12-25) what has come in over the edge the last picture has not shown: its last column was taken for what lay there, and a ghost of it stood along the side of every picture of a turn
#ifdef PLATE
    // (sf278) The world where people stood in the last picture: its own memory, if anybody has seen it. y goes into the range x has for "no history".
#ifdef FADES
    if (!LIVES && !his && lived != 0u)
#else
    if (!lives && lived != 0u)
#endif
    {
        vec4 za4 = textureGather(BEHIND_Z, fma(screen - back, vec2(0.5, -0.5), vec2(0.5)));
        float za = max(max(za4.x, za4.y), max(za4.z, za4.w));
        if (za >= 0.0 && abs(fma(za, p.z, -mine)) <= PLATE_FIT * mine + 2.5e-8 * p.z) { fresh = false; edge = 0.0; back.y = far_range(back.y); }
    }
#endif
    // Uncovered texels keep their motion, x in a range pass 2 takes for "no history" (4 and up). The last bit of y: both pictures show the place; of x and of the depth: it moves by itself.
    if (fresh) back.x = far_range(back.x);
#ifdef DRAWN
#ifdef FADES
    uint mark = uint(his || (LIVES && (more & 4u) == 0u));
#else
    uint mark = uint(lives && more < 4u);
#endif
#else
    uint mark = uint(lives);
#endif
    o_motion = unpackHalf2x16((packHalf2x16(back) & ~0x10001u) | mark | (uint(both) << 16));
#ifdef DRAWN
#ifdef FADES
    // (sf375) The depth here is not his. If it is nobody's who is drawn once more, it is written as none at all: then ../../../framegen/people knows that nothing but the world is behind him.
    if (his) o_depth = unpackHalf2x16(((more & 2u) != 0u ? packHalf2x16(vec2(z, z)) & ~3u : 0u) | 3u).x; else
#endif
    if (LIVES) o_depth = unpackHalf2x16((packHalf2x16(vec2(z, z)) & ~3u) | (more & 2u) | 1u).x;
    else o_depth = unpackHalf2x16(packHalf2x16(vec2(z, z)) & ~1u).x;
#else
    o_depth = unpackHalf2x16((packHalf2x16(vec2(z, z)) & ~1u) | mark).x;
#endif
#else
    o_motion = fresh ? vec2(8.0) : back;
    o_depth = z;
#endif
    // The box.
#ifdef KEEP_AT
#define q kuv
#else
    vec2 q = gl_FragCoord.xy * T;
#endif
    vec3 c0 = textureLod(COLOR, q, 0.0).rgb, cu = textureLod(COLOR, vec2(q.x, q.y - T.y), 0.0).rgb, cl = textureLod(COLOR, vec2(q.x - T.x, q.y), 0.0).rgb;
    vec3 cr = textureLod(COLOR, vec2(q.x + T.x, q.y), 0.0).rgb, cd = textureLod(COLOR, vec2(q.x, q.y + T.y), 0.0).rgb;
    float l0 = dot(c0, LUMA);
    vec2 a0 = vec2(dot(cl, LUMA), dot(cu, LUMA)) - l0, a1 = vec2(dot(cr, LUMA), dot(cd, LUMA)) - l0, ridge2 = max(min(a0, a1), min(-a0, -a1));       // both neighbours across a line differ the same way
    bool thin = max(ridge2.x, ridge2.y) > RIDGE;
    o_min.w = edge; o_max.w = float(thin && width > 0.75);       // (0.5: particles)
    // One colour after the other: what is done with is free (32 registers).
#define BOX(x) { \
    float mean = (c0.x + cu.x + cl.x + cr.x + cd.x) * 0.2, m2 = fma(cd.x, cd.x, fma(cr.x, cr.x, fma(cl.x, cl.x, fma(cu.x, cu.x, c0.x * c0.x)))), dev = sqrt(abs(fma(m2, 0.2, -mean * mean))); \
    THIN_##x o_min.x = max(min(min(min(c0.x, cu.x), min(cl.x, cr.x)), cd.x), fma(dev, -width, mean)); o_max.x = min(max(max(max(c0.x, cu.x), max(cl.x, cr.x)), cd.x), fma(dev, width, mean)); }
// (the old pass kept the answer in this one's sign: the same last bits)
#define THIN_x if (thin) { dev = -dev - 1.0; dev = -dev - 1.0; }
#define THIN_y
#define THIN_z
    BOX(x) BOX(y) BOX(z)
}
