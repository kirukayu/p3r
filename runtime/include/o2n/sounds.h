/*
 * P3R fork (7.32): sounds of mods. A mod's folder may hold sound.bin, its music and voices back to back, and sound.txt, which says for which cue of the game each of them stands. The game goes on asking for its own cues, by the name of the cue sheet and the
 * cue's number or name; the cue is played as it is, with its categories, fades and effects, and only the wave inside it is another one. Where the game has no such cue at all the file is played as it is.
 *
 * sound.txt: "sound 1", then a line for each sound, thirteen fields with tabs between them, or fourteen:
 *   cue sheet, cue (its number or its name), place in sound.bin, size, hca or adx, channels, sampling rate, samples, 1 when it has a loop of its own, volume, categories with commas or -, random or turn, player or -, theme
 * Lines of one cue stand together: one of them is played each time. The volume takes the place of the cue sheet's own. The first mod that has a cue wins. "@en" or "@jp" behind the cue sheet's name: only for the English or the Japanese voices.
 *
 * "none" instead of hca or adx: nothing is heard. In the sheet "bgm" the cue may also be "battle <whose> <when>", the song of a battle, whatever cue the game asks for in it:
 *   whose: any, normal (a battle without a song of its own in the game's table), own (one with it), s31 (whose own song is 31), e701 (this very battle); when: usual, advantage (the player's), ambush, won
 * These lines of all mods are taken together. Songs of one theme (a number, 0 for none) belong together: one theme is chosen for each battle, and what comes after the battle is of it, or the game's own.
 * "on" instead of hca or adx, for "won": what plays goes on; so it does when the same sound stands there.
 *
 * Everything is found by the names the engine's functions have in the game's program. A player without such a mod runs the game's own code.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "o2n/romfs_io.h"

#define O2N_SND_MOST 16384u /* sounds of all mods; the engine keeps their number in 16 bits */
#define O2N_SND_CATS 6u
#define O2N_SND_PATH "o2n:"

enum { O2N_SND_FILE, O2N_SND_NONE, O2N_SND_ON };

typedef struct {
    uint64_t at;
    uint32_t size, samples, rate;
    float volume;
    uint8_t file, channels, adx, loops;
    uint8_t cats[O2N_SND_CATS], ncats, how;
    uint16_t theme;
    char path[10]; /* what the engine opens it by */
} O2nSound;

typedef struct {
    uint64_t key; /* o2n_sounds_key of the sheet and the cue; the groups are sorted by it */
    uint32_t first;
    uint16_t n, last;
    uint16_t turn, heard;
} O2nSoundGroup;

/* sounds_boot.c, the launcher's thread. dir: the game's folder on the card. */
/* Before the game's code is mapped: whether any mod has a list of sounds. */
bool o2n_sounds_there(const char *dir);
/* Behind o2n_mods_start and the RomFS: reads the lists of the mods that are on. */
void o2n_sounds_start(const char *dir);

/* sounds.c */
uint64_t o2n_sounds_key(const char *sheet, const char *words, const char *cue, uint32_t cue_len); /* words: "", or what stands behind the sheet's name */
bool o2n_sounds_of_battle(const char *sheet, const char *cue);
bool o2n_sounds_brought(const char *sheet, int32_t no); /* some mod has this cue */
void o2n_sounds_set(const O2nSound *s, uint32_t n, O2nSoundGroup *g, uint32_t ng, const O2nRomfsHandle *files);

/* Since the start: cues that played a mod's sound, their other waves, cues the game does not have, files opened, KiB read, reads that failed, unlocked files. */
extern volatile uint32_t g_o2n_snd_n[8];

/* The engine's own functions, by name: those that are wrapped, and those and the data that are used. */
typedef struct {
    const char *name;
    uint64_t target; /* 0: only used */
    uint64_t *at;    /* a wrapped one: where it can be called itself */
    bool object;
} O2nSoundSym;
const O2nSoundSym *o2n_sounds_syms(uint32_t *n);
/* text: the module's code, off: where syms[i] begins in it. NULL, or what is not as it should be. */
const char *o2n_sounds_look(const uint8_t *text, uint64_t size, const uint64_t *off);

/* The game's own function that asks for a battle's song has no name: it is known by what it does. Where it begins, or 0. */
uint64_t o2n_sounds_battle(const uint8_t *text, uint64_t size);
uint64_t o2n_sounds_battle_target(void);
/* code: where the text is in the game; off: from o2n_sounds_battle; own: the wrapped function itself. */
void o2n_sounds_battle_ready(const uint8_t *text, uint64_t code, uint64_t off, uint64_t own);
