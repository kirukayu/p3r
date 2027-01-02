/*
 * P3R fork (7.32): what the programs of some mods do on the PC, done here by the port's own code, in the Switch's program. A mod asks for it in its patches.txt, a line each, numbers behind the name; nothing of it is there without such a
 * mod, not even the hook.
 *   own = guard <HP> <SP> <most HP> <most SP>   whoever of the party goes on guard gets so many hundredths of his level of health and spirit, at most so much
 *   own = level <cue>                           this music when somebody has gained a level in a battle's result
 *   own = menu <cue>                            this music in the title's menu
 *   own = points                                how far it is to the next rank, beside each of the three qualities
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { O2N_OWN_GUARD, O2N_OWN_LEVEL, O2N_OWN_MENU, O2N_OWN_POINTS, O2N_OWN_N };

/* Boot. words: what stands behind "own = ". False: the port has nothing of that name, or not with these numbers. */
bool o2n_own_ask(const char *words);
/* text: the program's code as it lies in the file. Where the function begins that `k` stands in, or 0 when nobody asked for it; other: NULL, or what of the program is not as it should be. */
uint32_t o2n_own_look(uint32_t k, const uint8_t *text, uint64_t size, const char **other);
uint64_t o2n_own_target(uint32_t k);
/* orig: the function itself behind the hook; code: where the program's code is in this run. */
void o2n_own_ready(uint32_t k, uint64_t orig, uint64_t code);

/* The game's thread, before a frame. */
void o2n_own_tick(void);
