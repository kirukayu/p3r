/*
 * P3R fork (7.32): mods from the card. Each is a folder in games/p3r/mods with the engine's own archives in it (paks/: .pak with .utoc and .ucas) or single files of the game's RomFS (romfs/). The game gets them in its RomFS beside its own archives, under names
 * that give them their order; nothing of the game's or the port's own is written over. Which are on, and their order, is in games/p3r/mods.ini, written by the menu.
 *
 * Whatever is wrong with a mod costs that mod only: every archive is looked at before the game starts, and one that would stop it leaves the whole mod out. For what cannot be seen from outside there is mods.start: a set the game fell with right after its start twice
 * in a row is left out at the third start. Without the folder nothing here does anything.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define O2N_MODS_MAX 64u
#define O2N_MODS_FILES 200u /* of all mods that are on: each stays open */

typedef struct {
    const char *path; /* in the RomFS */
    uint64_t size;
    uint32_t session, object;
} O2nModFile;

/* Boot, before the RomFS is made: reads the folder (dir: the game's), looks every mod that is on over and opens its files. */
void o2n_mods_start(const char *dir);
/* Behind it, while the game's program (main) lies in memory as it was read: the words of it that mods want to be others. text, size: its code. */
void o2n_mods_words(uint8_t *text, uint64_t size);
/* The files, the first mod's first. */
const O2nModFile *o2n_mods_files(uint32_t *n);
/* Pieces of these files that the game gets as zeros (modorder.h): by file and place. */
typedef struct {
    uint32_t file, n;
    uint64_t at;
} O2nModZero;
const O2nModZero *o2n_mods_zeros(uint32_t *n);
/* Boot: none of them after all. */
void o2n_mods_drop(const char *why);
/* The folder's name of a mod of this run, the first one's first; NULL behind the last. */
const char *o2n_mods_live(uint32_t place);
/* The supervisor: the game has shown so many frames. And: it has fallen. */
void o2n_mods_tick(uint32_t frames);
void o2n_mods_fell(void);

/* The menu's thread. The place in the list is the order, the first one wins; on and order count from the next start. A mod that lies in several folders is one row: its parts go with it. */
typedef struct {
    const char *name;
    bool on;
    bool bad;     /* looked at and left out */
    bool held;    /* left out with all the others: the game did not get far with them. Any change on the page lets them be tried again */
    bool pending; /* not as it is in this run */
} O2nModRow;
uint32_t o2n_mods_count(void);
void o2n_mods_row(uint32_t i, O2nModRow *r);
void o2n_mods_switch(uint32_t i);
bool o2n_mods_move(uint32_t i, bool up); /* false: it is at the end already */
void o2n_mods_save(void);
