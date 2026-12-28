#pragma once

/*
 * P3R fork (sf181): the game's page cache gives pages back before the process runs out (src/runtime/pagecache.c).
 *
 * P3R's allocator never returns freed pages by itself: it keeps them mapped until its budget is used up. The budget is
 * counted once, when the game starts: all the process had then, less 4 MiB. What the runtime takes later (its pools, the
 * movie decoder's pictures) is not in it, so after an hour the process had 2 MiB left while the game held 500 MiB of
 * pages it did not use, and the next movie ended the game (exp322). A smaller budget is no answer: at the budget's end
 * the game does not ask the system, it stops with "out of memory" (exp324: 218 MiB were free).
 *
 * So the budget stays the game's own and the function that makes room before pages are mapped (main.elf 0x183a3a0, called
 * with the page cache's lock held) goes through here:
 *   - when the process would be left with less than `keep`, pages the game does not use are given back first, by the
 *     game's own function (0x183a6c0);
 *   - when the budget is used up and nothing unused is left, the budget grows as long as the process has the memory.
 */

#include <stdbool.h>
#include <stdint.h>

/* Boot: what the hook of the game's function jumps to. */
uint64_t o2n_pagecache_target(void);
/* Boot, after the hook: the game's own function (its trampoline), the one that gives pages back (runtime addresses), and
   how much of the process's memory stays free (MiB). */
void o2n_pagecache_set(uint64_t room, uint64_t evict, uint32_t keep_mb);
/* What stays free, in bytes; 0 when this is not in use. */
uint64_t o2n_pagecache_keep(void);
/* The supervisor's status lines: one line, only when something changed since the last (last: at the game's end, always). */
void o2n_pagecache_report(bool last);

/* For tests from the PC: MiB that stay free (0: nothing is given back early). */
extern volatile uint32_t g_o2n_pc_keep;
/* Calls, times pages were given back for the process's sake, bytes of that, the longest of them in us, bytes the budget
   grew by, the bytes last asked for in vain (the game stops then), the least room so far in bytes (unused pages and free
   memory past `keep`). */
enum { PCN_CALLS, PCN_GOES, PCN_BYTES, PCN_US, PCN_LENT, PCN_VAIN, PCN_LEAST, PCN_N };
extern volatile uint64_t g_o2n_pc_n[PCN_N];
