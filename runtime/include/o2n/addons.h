#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
/* P3R fork (sf355, sf364), addon = <number> <file name>, a line for each (game.ini): the add-on contents the game is told it has.
 *
 * On a Switch 2 each is a package of its own with one empty file in it, whose name says what it is; what it unlocks lies in the game's own files. The game asks nn::aoc how many there are and which, mounts each of them ("aoc:/"), notes the names of the files in it
 * and goes by those names from then on. The console this runs on has no such package under the port's title, so its answer would be: none. (And a list without anything to mount ends the game: "Failed to QueryMountAddOnContentCacheSize, aborting", main 0x181cf20.)
 *
 * So the six functions of nn::aoc that deal in them answer from the list, and the SDK's own nn::fs::MountAddOnContent goes on as ever: it asks fsp-srv for the data numbered O2N_ADDONS_BASE + number (OpenDataStorageByDataId, 202), which the runtime answers with a
 * little RomFS that holds the one name (ipc.c). Nothing of it reaches the system.
 *
 * Only for what the owner of the dump has: the packages in it (workshop/addons; number: the last three digits of the package's id). Without a line the system is asked, as before. */
#define O2N_ADDONS_MOST 32u
#define O2N_ADDONS_BASE 0x04F5A0C000000000ull
typedef struct {
    uint16_t no;
    char name[62];
} O2nAddon;

/* Before game entry, on the launcher thread. False with err set: nothing is told. */
bool o2n_addons_set(const O2nAddon *list, uint32_t n, char *err, size_t errsz);

/* What nn::aoc's functions answer (game threads). */
int o2n_addons_count(void);
int o2n_addons_list(int32_t *out, int offset, int count);
uint32_t o2n_addons_prepare(int index);
uint64_t o2n_addons_base(void);
uint32_t o2n_addons_notify(uint64_t data_id);

/* For ipc.c (game threads): which of the list data_id is, or -1; the size of its RomFS; bytes of it, 0 or a result. */
int o2n_addons_of(uint64_t data_id);
uint64_t o2n_addons_size(uint32_t k);
uint32_t o2n_addons_read(uint32_t k, uint64_t off, uint64_t addr, uint64_t size);
