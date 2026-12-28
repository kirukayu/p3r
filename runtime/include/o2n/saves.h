/* P3R fork (sf581): saves from elsewhere, taken in by themselves at the game's start (src/runtime/saves.c). */
#ifndef O2N_SAVES_H
#define O2N_SAVES_H

#include <stdint.h>

/* Boot. dir: the game's folder on the card; test: a folder the game's save is sent to instead (settings' save_dir), or NULL. */
void o2n_saves_setup(const char *dir, const char *test);
/* The supervisor's round. */
void o2n_saves_tick(void);
/* A game thread, before the open of its account save goes out: waits until they are in. No libnx calls but svc ones. */
void o2n_saves_open(uint64_t uid0, uint64_t uid1);

#endif
