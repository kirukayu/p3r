#pragma once

/*
 * P3R fork (sf165): gpu_sun_cache, the sun's shadow casters that never move, kept between frames (notes/sun_cache).
 *
 * The engine side (runtime/suncache.c, the game's render thread) sees every cascade's list of casters before the engine makes
 * draws of it, leaves out what the store already holds, and says in a plan what the store needs. The GPU side
 * (runtime/nvn_sun.c and nvn_dk.c's suc_*, the graphics service thread) finds the plan of the cascade it is about to replay by
 * the number the engine side left in the cascade's own constant buffer, writes the store's depths into the cascade before its
 * first draw, empties the places the store has nothing sound for, and copies what the kept casters drew this time back after
 * the last of them. This header holds what the two share and depends on neither the engine nor deko3d.
 *
 * gpu_sun_cull (sf167): the store also says which moving casters the sun cannot see. The GPU side keeps the largest depth of each
 * cell of 4x4 texels; a moving caster that lies behind it in every cell of its place would fail the depth test in every texel,
 * so the engine side takes it out of the cascade before the engine builds its draws, and the map comes out the same.
 */

#include <stdbool.h>
#include <stdint.h>

/* Absolute texels of one cascade: the grid the engine snaps the cascade to, the world's origin at texel 0 0. x1 and y1 are the
   first ones outside. */
typedef struct {
    int32_t x0, y0, x1, y1;
} SunRect;

#define SUN_SPLITS 2u  /* cascades with a store; the engine's others go as they are */
#define SUN_TILE 1024  /* a store's side in texels: absolute texel & (SUN_TILE - 1) is where it lies */
#define SUN_CELL_BITS 2 /* gpu_sun_cull: a cell is 4x4 texels of a store */
#define SUN_CELLS (SUN_TILE >> SUN_CELL_BITS) /* and a store has 256x256 of them, row by row */
#define SUN_PLANES 10u /* planes of a cascade's volume a check looks at, at most */
#define SUN_CLEARS 6u  /* places a plan empties, at most */
#define SUN_BANDS 16u  /* (sf172) o2n_sun_foot: bands of rows the window is cut into */
#define SUN_GROW 16.0f /* and texels its outline is moved out by: the filter reads two around a point, the volumes of light a few */
/* (sf446) The casters that go into a store are drawn into a map of the runtime's own, whose depths go over SUN_SPAN ranges of the cascade, SUN_BEFORE of them nearer to the
   light than its near plane: nothing is flattened or cut for the window of the moment, so nothing is drawn again when the window has moved along the light. */
#define SUN_SPAN 3.0f
#define SUN_BEFORE 1.0f
#define SUN_COPIES 10u /* places a plan copies, at most: those (copy[0] to copy[nclear - 1], taken as they are) and the new
                          casters' (only what is nearer to the light than the store's own) */
/* The pass's constant buffer (UE 4.27's FShadowDepthPassUniformParameters), its size and the byte with the plan's number:
   the fourth column of the shadow's view matrix, 0 in every matrix the engine makes. As a float the number is far below
   anything that changes a sum. */
#define SUN_PASS_BYTES 0x4f0u
#define SUN_PASS_MARK (23u * 16u + 12u)
#define SUN_SEQ_MOST (1u << 23) /* numbers are below this: a matrix of the engine's has 0 there or a float from here on up */

/* The switch (g_o2n_sunc_on) and a plan's mode. SUN_STRICT is the switch's flag beside a check: what the engine leaves out of a
   cascade goes from its store as well, though nobody could see its shadow, so that the store has to match exactly. */
enum { SUN_ON = 1u, SUN_CHECK_MISS, SUN_CHECK_ALL, SUN_STRICT };

/* (sf428) Places round whoever reads the light volumes: the replay asks (o2n_sun_want), each plan answers. Two reaches: the inner volume's and the outer one's. */
#define SUN_ASKED 32u
typedef struct {
    float box[6]; /* the middle, the half size, cm, as it was asked for */
    uint32_t hid; /* bit k: the kept casters hide all that lies within reach k of the box from the sun */
} SunSeen;

/* A cascade's window: where a place lies in it. */
typedef struct {
    float ax[3], ay[3], az[3], fx, fy, z_ref;
    SunRect win;
} SunLook;

typedef struct SunPlan {
    uint32_t seq;         /* its number, 1 on */
    uint32_t prev;        /* the plan its store was left by; 0: the store starts anew */
    uint8_t split;
    /* SUN_ON; SUN_CHECK_MISS: the casters left out come after the copy, and what they still add to the cascade is counted (the
       store misses it); SUN_CHECK_ALL: nothing is written into the cascade, every caster is drawn, and the store is compared
       with that */
    uint8_t mode;
    uint8_t nclear, ncopy;
    int32_t vx, vy, size; /* the cascade's viewport */
    int32_t ox, oy;       /* the absolute texel of its first pixel */
    float dz;             /* what the store's depths need added for this window */
    float quiet;          /* no surface that takes the sun's shadow lies nearer to the light than this depth */
    float slack;          /* the check modes: how far the store may be off where the engine flattens or cuts a caster */
    uint32_t insts;       /* instances of the casters that go into the store: the pass's first draws; the copy follows them */
    uint32_t more;        /* the check modes: instances of the casters that are left out otherwise, next */
    uint8_t cells;        /* gpu_sun_cull: the cells of the places it copies are wanted */
    uint8_t room;         /* (sf446) what goes into the store is drawn into the runtime's own map; the cascade gets the store when it is there */
    uint8_t count;        /* its check (SUN_CULL_CHECK): after the kept casters come the hidden ones only; the samples they pass
                             are counted */
    uint8_t nplanes;      /* the cascade's volume, for what the store has more (the check modes) and o2n_sun_foot: a point is */
    uint16_t sides;       /* inside where x * absolute texel x + y * texel y + z * the store's depth <= w, for each; a bit for each */
    float plane[SUN_PLANES][4]; /* plane that runs along the light (sf172) */
    SunRect clear[SUN_CLEARS], copy[SUN_COPIES];
    float least;    /* (sf446) the replay's: the least depth of the cascade's map, where the engine flattens what is nearer (the pass's bias); 0 without a room */
    float reach[2]; /* (sf428) cm */
    uint32_t nseen;
    SunSeen seen[SUN_ASKED];
    SunLook look;
} SunPlan;

/* The replay: place k (box: NULL: none); how far round it the readers reach. A box read while it is written is nobody's: whoever asked looks for his own in the answer. */
void o2n_sun_want(uint32_t k, const float box[6]);
void o2n_sun_reach(float in, float out);
/* Where all within grow cm of a box lies in a cascade's window (texels from its first) and how deep; false: beside it. */
bool o2n_sun_at(const SunLook *l, const float box[6], float grow, SunRect *at, float *lo, float *hi);

/* gpu_sun_cull's switch (g_o2n_sunc_cull): 0 off, SUN_CULL_ON, SUN_CULL_CHECK: the other way round, only the hidden ones are drawn
   (the picture is wrong) and what they pass is counted; it has to be nothing. SUN_CULL_ALL (sf169) measures: every moving caster
   stays out (the picture is wrong: their shadows are gone), to see what they cost altogether. */
enum { SUN_CULL_ON = 1u, SUN_CULL_CHECK, SUN_CULL_ALL };
/* The replay: where the cells lie (SUN_SPLITS times SUN_CELLS * SUN_CELLS floats, in the store's depths), NULL: none; and that
   those a plan changed are there for the CPU to read. */
void o2n_sun_cells_set(const float *cells);
void o2n_sun_cells_done(uint32_t split, uint32_t seq);

/* The replay (one thread): the plan with this number, or NULL. Those much older are dropped: their cascades never came. It stays
   valid until the next call. */
const SunPlan *o2n_sun_plan_take(uint32_t seq);
/* (sf172) The part of the window the camera's piece of the cascade covers seen from the light, which holds every point the map is
   read for: for each of SUN_BANDS bands of size / SUN_BANDS rows (rounded up) the first texel and the one after the last (equal:
   nothing). False: the volume is not known, the whole window counts. */
bool o2n_sun_foot(const SunPlan *p, int32_t band[SUN_BANDS][2]);
/* The check modes, any thread: which casters are known at this absolute texel of a cascade, into the log. */
void o2n_suncache_who(uint32_t split, int32_t x, int32_t y);
/* The replay: a plan could not be carried out, so the stores hold nothing sound. The engine side takes every store anew from
   its next list on. */
void o2n_sun_plan_fail(void);
/* The replay: whether it can carry plans out now (its images and shaders are there). Until then no plan is made. */
void o2n_sun_plan_ready(bool yes);
/* (sf446) Whether it has a map of its own for what goes into the stores. */
void o2n_sun_room_ready(bool yes);
