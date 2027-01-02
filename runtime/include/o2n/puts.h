#pragma once

/*
 * P3R fork (7.32): what the port changes in the game's own packages, for a game whose newer archives the builder has packed anew (o2n/untight.h).
 *
 * In the archives as the game has them such a change is a block of 64 KiB that is served in place of another (o2n/romfs.h, movies.pack). In the new ones nothing lies where it lay. Every piece says which one it is, and the port's file
 * changes.bin has, for each choice in the port's menu, the bytes that go over it once it is unpacked.
 */

#include <stdbool.h>
#include <stdint.h>

#define O2N_PUTS_FILE "changes.bin"

/* Launcher thread, before the game runs, and only for such a game: the changes of dir. */
bool o2n_puts_read(const char *dir);
/* How many choices there are; 0 without the file. */
uint32_t o2n_puts_sets(void);
/* The choice from now on; what is unpacked already stays. */
void o2n_puts_use(uint32_t set);
/* The choice that was used for the last change. */
uint32_t o2n_puts_live(void);
/* A piece, unpacked: n bytes at out. On the engine's threads. */
void o2n_puts_over(uint32_t piece, uint8_t *out, uint32_t n);
