#pragma once

/*
 * P3R fork (sf182): the game's hottest animation loops, four bones at a time (src/runtime/animfast.c).
 *
 * UE 4.27 evaluates its animation on worker threads; in P3R's school corridor that takes 14 ms of the cores' time a frame, and
 * ten of them go into a handful of small loops over bones that its compiler left one bone at a time (docs/zero-tax.md). Five of
 * them are replaced, with the same bits as a result:
 *   1  NormalizeRotations (main.elf 0x342fbe0)
 *   2  poses set to the identity (0x342f280)
 *   4  poses blended by weight (0x33b1c60, 0x33b1e80: the bones; the curves and attributes stay the game's)
 *   8  poses blended by a mask of bones (0x33b4cc0: the loop in local space)
 * The first two are whole functions, the others loops inside of functions: the runtime's code is jumped to in front of the loop
 * and goes back behind it.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/rewrite.h"

/* game.ini: anim_fast = off | on | loaded (loaded: in place, all switched off until poked: g_o2n_anim_on). */
enum { O2N_ANIM_NORMALIZE = 1, O2N_ANIM_RESET = 2, O2N_ANIM_BLEND = 4, O2N_ANIM_MASK = 8, O2N_ANIM_ALL = 15 };
extern volatile uint32_t g_o2n_anim_on;

/* Where main.elf's text begins in the main that runs here: the CPU rewrite puts its stubs in front. */
#define O2N_ANIM_DELTA 0x47b000u
/* The game's constants, main.elf: the pointer to the identity rotation, the rotation itself, three zeros. */
#define O2N_ANIM_IDENT_AT 0x78aeae8u
#define O2N_ANIM_IDENT 0x7e03f70u
#define O2N_ANIM_ZERO 0x7e03e20u

/* Boot, before main is mapped: puts the hooks in (img: main's image, writable; at: its address when it runs). on: the switch's
   first value. False with err set when a word is not the one expected (another build of the game) or there is no room: then
   nothing was changed. */
bool o2n_anim_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);
/* Words of the patch area o2n_anim_install takes. */
uint64_t o2n_anim_reserve_words(void);
