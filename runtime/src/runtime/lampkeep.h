/*
 * A lamp's kept shadow map is put back only where last time's casters drew (README.md).
 *
 * The engine clears a lamp's map, copies the kept (static) one over it with a pixel shader and draws what moves. The target comes out of the engine's pool, and in every
 * pair of frames looked at it is the same one for the same lamp: it still holds the kept map, but for the texels the casters changed. Each caster's pixel shader notes the
 * 32x32 tile it draws into; the next copy goes out as those tiles only, through the game's own pixel shader, and the clear not at all.
 *
 * This file knows which targets still hold what. C11, no allocation, nothing of libnx or deko3d, one thread (the service thread). The caller (glue in nvn_dk.c) tells it
 * every write to memory it cannot rule out; whatever is not known for certain ends in the engine's own clear and copy.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LAMPKEEP_MAPS 12u    /* maps known at once: the marks of each lie in a region of their own */
#define LAMPKEEP_WORDS 384u  /* of a region: 16 x 16 tiles of a flat map up to 512 texels, or 8 x 8 for each face of a cube up to 256 */

/* A texture: which one, and where its memory is. */
typedef struct {
    uint64_t lo, hi;
    uint32_t tex, gen;
    uint32_t w, h, layers;
} LampTex;

/* The engine's copy as it is about to go out. */
typedef struct {
    LampTex from;        /* the kept map */
    uint32_t handle;     /* its texture and sampler, as the shader gets them */
    uint32_t vp[4];      /* the viewport: x, y, width, height, whole texels */
    uint32_t words[12];  /* the vertex shader's uniform rows 0-2 */
    bool cube;
    bool sound;          /* it writes every texel of the viewport whatever is there (no scissor in it, depth always and written, nothing of the state in the way) */
} LampCopy;

typedef struct {
    bool clear;    /* send the clear that is held back first */
    bool tiles;    /* draw the marked tiles instead of the engine's quad */
    bool barrier;  /* this region has marks made since the last barrier: one before the draw, tiles or not (two stores into one word land in any order without it) */
    uint32_t map;  /* the region of marks */
    uint32_t now;  /* what this pass's casters mark with */
    uint32_t was;  /* what the tiles to put back are marked with */
} LampDo;

typedef struct {
    uint32_t copies, tiles; /* the engine's copies; those that went out as tiles */
    uint32_t held;          /* clears left out */
    uint32_t fresh, changed, unsound, spoiled, wrote; /* full copies: target not known; another source, place or uniform; state; a caster without marks; written by something else */
    uint32_t casters, bare; /* casters after a copy; those that could not mark */
} LampStats;

typedef struct {
    LampTex to;
    LampCopy copy;
    uint32_t queue, clear, now, used;
    bool marked; /* its region has marks made since the last barrier; stays with the region whoever takes it */
    bool valid; /* outside the viewport the target holds the clear's value, in it the kept map, but for the tiles marked `now` */
    uint8_t why; /* what made it invalid last: LAMP_WHY */
} LampMap;

typedef struct {
    LampMap map[LAMPKEEP_MAPS];
    uint32_t serial, tick;
    LampTex bound;       /* the depth target in use, tex 0: none that matters */
    uint32_t queue;
    int32_t cur;         /* its entry, -1 none */
    bool fresh;          /* cleared as a whole since the bind, and nothing drawn since */
    bool held;           /* its clear is held back */
    bool live;           /* a copy went out since the bind: casters mark into cur's region */
    uint32_t clear;      /* the value of the clear, a float's bits */
    uint32_t epoch;      /* goes up when the memory of the entries (lampkeep_over) changes */
    LampStats st;
} LampKeep;

void lampkeep_reset(LampKeep *k); /* at first, and when the device or the game's memory goes */

/* A set of targets is bound on a queue. depth: the depth target when it is the only one and could be a lamp's map, else NULL. Every target of the set that is not this one has to
   be told with lampkeep_wrote. A clear held back must have been sent before (lampkeep_held). */
void lampkeep_bind(LampKeep *k, uint32_t queue, const LampTex *depth);

/* A clear of the bound depth target. whole: every texel of it. true: hold it back; it goes out before anything but state (lampkeep_held) or is left out by the copy. */
bool lampkeep_clear(LampKeep *k, uint32_t value, bool whole);

/* A clear is held back: before any record that is neither state nor the copy, send it and say so. */
static inline bool lampkeep_held(const LampKeep *k)
{
    return k->held;
}
void lampkeep_clear_sent(LampKeep *k);

/* The engine's copy: how it goes out. */
LampDo lampkeep_copy(LampKeep *k, const LampCopy *c);

/* A copy that lampkeep_copy answered did not go out after all. */
void lampkeep_copy_lost(LampKeep *k);

/* Whether a draw into the bound target can mark: its pixel shader's twin is to be bound. vp: viewport 0 as it is (x, y, width, height). Under another viewport than the copy's a
   draw could change what no tile puts back. */
static inline bool lampkeep_marks(const LampKeep *k, const float vp[4])
{
    if (!k->live || k->cur < 0 || !k->map[k->cur].valid) {
        return false;
    }
    const uint32_t *v = k->map[k->cur].copy.vp;
    return vp[0] == (float)v[0] && vp[1] == (float)v[1] && vp[2] == (float)v[2] && vp[3] == (float)v[3];
}

/* A draw into the bound target goes out (not the copy). marked: through a twin, which lampkeep_marks allowed. */
void lampkeep_draw(LampKeep *k, bool marked);

/* [lo, hi) is written, or may be, by anything but the draws and clears above. */
void lampkeep_wrote(LampKeep *k, uint64_t lo, uint64_t hi);

/* Whether [lo, hi) lies over any entry's maps. The answer for a texture that lies over none holds until `epoch` changes: the caller keeps it, and a bind of targets costs one look
   for each instead of a walk. */
bool lampkeep_over(const LampKeep *k, uint64_t lo, uint64_t hi);

/* Something other than state came between a clear and its copy: the copy does not make an entry. */
static inline void lampkeep_between(LampKeep *k)
{
    k->fresh = false;
}
