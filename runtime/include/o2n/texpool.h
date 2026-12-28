#pragma once

/*
 * P3R fork (sf180): the game's texture pool follows the memory that is free (src/runtime/texpool.c).
 *
 * UE 4.27 streams a texture's larger levels only within r.Streaming.PoolSize, and counts every texture against it, the
 * ones that never stream too. P3R keeps about 700 MB of those (its pause menu's sheets, the party's costumes), so with
 * the pool this console was given (760 MB) nothing was left for walls, floors and doors: they stayed at their smallest
 * levels. How much can be given depends on the place, so the pool is set while the game runs:
 *
 *     pool = the textures' memory now + what the game could still take - a reserve,    within [least, most]
 *
 * What the game could still take is its page cache's own count: pages it has mapped but does not use, and what is left
 * of its budget as far as the process has it. When something else needs the memory the pool falls and the engine drops
 * the levels that matter least; it falls when that lasts, or at once when little is left, and rises slowly.
 */

#include <stdint.h>

/* Boot: the places in the game (runtime addresses): the pointer to the console variable's value (two 32-bit copies, MB),
   the page cache's object, the pointer to the textures' memory in use (32 bits, KB); then the limits in MB. */
void o2n_texpool_setup(uint64_t pool_ptr, uint64_t cache, uint64_t used_ptr, uint32_t least_mb, uint32_t most_mb,
                       uint32_t spare_mb);
/* (sf527) The pointer to r.Streaming.Boost's value (two floats) and what it shall be, per cent. */
void o2n_texpool_boost(uint64_t boost_ptr, uint32_t pct);
extern volatile uint32_t g_o2n_texboost; /* a test's: per cent; 0: as set up */
/* The supervisor's loop. Cheap when it is off. */
void o2n_texpool_tick(void);
/* The supervisor's status lines: one line, only when something changed since the last. */
void o2n_texpool_report(void);

/* For tests from the PC: a pool of this many MB whatever is free (0: as above). */
extern volatile uint32_t g_o2n_texpool_fix;
/* What was set last, MB (0: nothing yet), the textures' memory and what the game could still take, both MB. */
extern volatile uint32_t g_o2n_texpool_now[3];
/* (sf477) A test's switch (0: as until sf476), and what it did: falls, those at once, rises, waits doubled. */
extern volatile uint32_t g_o2n_texpool_calm, g_o2n_texpool_n[4];
