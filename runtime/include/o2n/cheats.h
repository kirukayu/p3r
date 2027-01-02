/*
 * P3R fork (7.32): the page Cheats of the port's menu, all of it off at first. Times a number: the experience a battle gives, the damage the party deals, the damage it takes. Always: Shuffle Time, full health,
 * spirit and Theurgy, the most of money. Nothing of the game is patched but the three functions that hand the experience, a damage and Shuffle Time's share on; the rest is what the game's own functions do when they are
 * called. What a cheat has given is in the save like anything else: turning the row off takes nothing back.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

/* The place of the settings' line `cheats`: what says how much experience the difficulty gives. The others lie this far from it. */
#define O2N_CH_WORK (0xE1D014 - 0x13D0A50)  /* the object with everything a save holds, or NULL */
#define O2N_CH_THERE (0x9B69B0 - 0x13D0A50) /* (number) whether this one is with the party */
#define O2N_CH_HP (0xDF9B10 - 0x13D0A50)    /* (one of the party) the most of his health */
#define O2N_CH_SP (0xDF9D00 - 0x13D0A50)    /* ... of his spirit */
#define O2N_CH_MONEY (0xE2B9E0 - 0x13D0A50) /* (yen) */
#define O2N_CH_THEURGY (0xDF9820 - 0x13D0A50) /* whether the story has given them Theurgy yet */

/* Boot. text: the program's code as it lies in the file, `at` the line's place in it, size: of the code. NULL: they are all what they should be; else what is not. */
const char *o2n_cheats_look(const uint8_t *text, uint64_t size, uint32_t at);
uint64_t o2n_cheats_target(void);
/* orig: the game's own function behind the hook; at: where the line's place is in this run. */
void o2n_cheats_ready(uint64_t orig, uint64_t at);
bool o2n_cheats_there(void);
/* The other numbers that are handed on: the k-th's place from the line's, and what stands in for it. false: there is no k-th. Each by itself: a row whose function could not be taken over is not there. */
enum { O2N_CH_HARM, O2N_CH_SHUFFLE, O2N_CH_ALSO };
bool o2n_cheats_also(uint32_t k, int64_t *from, uint64_t *to);
void o2n_cheats_also_ready(uint32_t k, uint64_t orig);
bool o2n_cheats_has(uint32_t k);

/* The game's thread, before a frame. */
void o2n_cheats_tick(void);

/* The menu. */
extern volatile uint32_t g_o2n_cheat_exp;   /* times */
extern volatile uint32_t g_o2n_cheat_dealt; /* times */
extern volatile uint32_t g_o2n_cheat_taken; /* of a hundred */
extern volatile uint32_t g_o2n_cheat_shuffle; /* 1: behind every battle that can have it */
extern volatile uint32_t g_o2n_cheat_full;  /* 1 health, 2 spirit, 4 Theurgy */
extern volatile uint32_t g_o2n_cheat_money; /* 1: the most */
