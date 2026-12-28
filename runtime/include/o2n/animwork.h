#pragma once

/*
 * P3R fork: the workers' animation time, second part (src/runtime/animwork.c). Needs anim_fast's file (its normalize) in the build.
 * game.ini: anim_work = off | loaded | on (loaded: in place, all switched off until g_o2n_work_on is poked).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/animfast.h"
#include "o2n/rewrite.h"

enum {
    O2N_WORK_PASS = 1,    /* a pose alone with the weight 1 is handed on (animfast.c, blend) */
    O2N_WORK_LEND = 2,    /* a layered blend reads its layers' cached poses where they lie */
    O2N_WORK_ADD = 4,     /* additive poses: what changes nothing is left out, the two normalisations are one look */
    O2N_WORK_INPLACE = 8, /* a layered blend writes into its base pose (animfast.c, per_bone) */
    O2N_WORK_REST = 16,   /* rotations a normalisation would multiply by 1 are left (animfast.c, normalize), blend spaces' too */
    O2N_WORK_TRACKS = 32, /* the per-track decompression */
    O2N_WORK_ALL = 63
};
#define O2N_REST_FROM 0x3f7ffffeu /* the first of the four squared lengths whose reciprocal root comes out as exactly 1 */
extern volatile uint32_t g_o2n_work_on;
/* How often, since the start (several threads add without a lock: a few are lost). For tests: */
enum { O2N_WORK_N_PASSED, O2N_WORK_N_ALONE, O2N_WORK_N_LENT, O2N_WORK_N_LAYERS, O2N_WORK_N_INPLACE, O2N_WORK_N_ADDED, O2N_WORK_N_STILL, O2N_WORK_N };
#define O2N_WORK_LINE 16u /* 64 bytes */
extern volatile uint32_t g_o2n_work_count[O2N_WORK_LINE]; /* poses handed on, of poses blended alone; layers lent, of all; blends in place;
                                                          fours of additive bones, those with nothing to add */

/* NormalizeRotations of animfast.c, whatever its own switch says. */
void o2n_anim_normalize4(void *pose);

bool o2n_work_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);
uint64_t o2n_work_reserve_words(void);
bool o2n_work_rest_holds(void);
