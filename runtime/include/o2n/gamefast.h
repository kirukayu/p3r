#pragma once

/*
 * The game thread's own work with fewer instructions (gamefast.c): the same results, bit for bit.
 *
 *   1  RING     the interface's rings (main.elf 0x1011740): sines and cosines of 258 fixed angles are kept, the ring's own angle is asked once
 *   2  SETTINGS the copy of FPostProcessSettings (0x3a31020), sixteen bytes at a time instead of bit by bit
 *   4  SCALARS  UMeshComponent::SetScalarParameterValueOnMaterials (0x353fd00): nothing is allocated when every material has the value already
 *   8  SCRIPT   the Blueprint interpreter's hottest instructions and the call of a script function (0x1bde6c0, 0x1ba16cc, the table at 0x7e815f0)
 *  16  WALK     not bit for bit, off unless asked for: people of the crowd who walk to a fixed place ask for the same path every sixth frame, not every one
 *  32  STREAM   the walk over a fifth of the streamed textures (0x3b31f9c): what it reads next is asked for ahead
 *  64  FORMULA  the render thread's: a material's formulas after a change of its parameters (EvaluatePreshader, 0x381afc0)
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/rewrite.h"

enum { O2N_GF_RING = 1, O2N_GF_SETTINGS = 2, O2N_GF_SCALARS = 4, O2N_GF_SCRIPT = 8, O2N_GF_WALK = 16, O2N_GF_STREAM = 32, O2N_GF_FORMULA = 64, O2N_GF_ALL = 111 };
/* Which of them are on; may change while the game runs (o2n_poke). */
extern volatile uint32_t g_o2n_gf_on;
extern volatile uint32_t g_o2n_gf_walk_every, g_o2n_gf_walk_n[2]; /* WALK: how often; paths not asked for, asked for */

/* Boot, before main is mapped: puts the hooks in (img: main's image, writable; at: its address when it runs). on: the switch's first value.
   False with err set when a word is not the one expected or there is no room: the game's own code stays. */
bool o2n_gf_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);
uint64_t o2n_gf_reserve_words(void);
/* The same without the hooks (check.py): only the addresses. */
void o2n_gf_base(uint64_t main_elf_0);
