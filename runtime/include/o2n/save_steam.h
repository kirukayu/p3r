/* P3R fork (sf581): Steam's saves of Persona 3 Reload, read and made into the console's. No console functions in here: it is tried on the PC. */
#ifndef O2N_SAVE_STEAM_H
#define O2N_SAVE_STEAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum { O2N_SAVE_NONE, O2N_SAVE_CONSOLE, O2N_SAVE_STEAM } O2nSaveKind;

#define O2N_SAVE_LOOK 8192u         /* bytes from a file's start that tell what it is: every byte of the two names (63 each at most) takes 41 of them */
#define O2N_SAVE_MAX (4u << 20)     /* no save of the game comes near it */

typedef struct {
    uint32_t slot, month, day, level, played; /* played: seconds */
} O2nSaveHead;

O2nSaveKind o2n_save_kind(const uint8_t *d, size_t n);
/* What the game's own list shows of a save, in either form. The first O2N_SAVE_LOOK bytes of the file do. */
bool o2n_save_head(const uint8_t *d, size_t n, O2nSaveHead *h);
/* A new buffer (free) with the console's form of Steam's file; NULL and why not. when: the time that is to stand in it, seconds since 1970; 0: one
   made out of the time played, so that the same file always gives the same bytes. */
uint8_t *o2n_save_from_steam(const uint8_t *file, size_t n, uint32_t when, size_t *out_n, const char **why);
/* The slot's own name inside a save in the console's form ("SaveData012", as long as the one that stands there). */
bool o2n_save_rename(uint8_t *d, size_t n, const char *to);

#endif
