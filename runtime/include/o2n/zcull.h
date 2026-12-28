#pragma once

/*
 * P3R fork (sf180): gpu_zcull_keep, the GPU's coarse depth kept across changes of the depth target (src/runtime/nvn_zcull.c).
 *
 * The GPU tests triangles against a coarse copy of the depth buffer (NVIDIA's zcull: a few bits for each 16x16 tile, in a small
 * memory of its own) before it makes pixels of them. There is one such region in use, and it belongs to one depth target: bind
 * another and it must be emptied. A frame of the game's goes from the scene's depth to the shadow maps and back, then to the
 * custom depth and back; each time the scene's coarse depth was lost, and after the last depth write of a frame nothing builds
 * it again: velocity, lights, everything see-through went without. On the console the game stores and loads it around each such
 * change (nvnCommandBufferSaveZCullData, RestoreZCullData); deko3d has no call for that, and the runtime answered the game's
 * question for the storage's size with 0.
 *
 * The runtime does it by itself, at the binds: when the bound depth target changes, the old one's coarse depth goes to a storage
 * of its own (STORE_ZCULL) and the new one's comes back (LOAD_ZCULL) if it was stored in this frame and nothing wrote the
 * texture since. The region also has a direction (which end of a tile's depths it keeps: nearer passes with less, or with
 * greater); deko3d sets it at a clear only, from the cleared value, so after the shadow maps (cleared to 1) the scene (cleared to
 * 0, greater passes) went on with theirs. It is set again at the bind.
 *
 * No pixel changes: a coarse depth only leaves out what the depth test would refuse.
 */

#include <deko3d.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint64_t addr;      /* the target's GPU address, as bound */
    uint32_t gen;       /* the texture's (NvnTexHost gen) */
    uint32_t format;    /* its NVN format */
    uint32_t w, h, layers;
    DkImageFormat dk;   /* the view's */
    bool one;           /* a texture of one level and one layer: only of these anything is stored */
} O2nZcTarget;

/* The game's config: 0 off, 1 ready but off until a test sets g_o2n_zc_on, 2 on. Boot. */
void o2n_zc_set(uint32_t mode);
bool o2n_zc_live(void);
/* Around a bind with a depth target on queue q: before it (the old target's coarse depth goes out, the direction is set) and
   after it (the new one's comes back). */
void o2n_zc_before(uint32_t q, DkCmdBuf cb, const O2nZcTarget *t);
void o2n_zc_after(uint32_t q, DkCmdBuf cb, const O2nZcTarget *t);
/* A clear of the bound depth target went out: to this depth. */
void o2n_zc_cleared(uint32_t q, float depth);
/* Something other than a draw into it wrote this texture, or its content is not to be kept. */
void o2n_zc_written(uint32_t gen);
/* A new frame: what was stored in the last is not loaded again. */
void o2n_zc_frame(void);
void o2n_zc_device_gone(void);
/* The frame pacing summary's line: n frames. */
void o2n_zc_log(uint64_t n);

/* What is done, bits: 1 the direction at the bind, 2 store and load. */
extern volatile uint32_t g_o2n_zc_on;
/* Since the start: binds of another depth target, directions set, stores, loads, loads refused (written since). */
extern volatile uint32_t g_o2n_zc_n[5];
