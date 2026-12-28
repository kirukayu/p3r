#pragma once

/*
 * P3R fork, res_rule: the size of the view, frame by frame, by a rule of the port's own (notes/dynres).
 *
 * The engine's (UE 4.27, FDynamicResolutionHeuristicProxy, main.elf 0x36504a0) takes a frame's time on the card to be proportional to its pixels. Here it is not: at 704x396 a frame of the dormitory's lounge takes 22.9 ms, at 896x504 28.8, a straight
 * line of 13.1 ms and 34.8 ns a pixel. So it falls by too little, looks again eight frames later, and again; and what it has for a frame too long ("three over the budget, one after the other: at once") never comes into play, because it asks the game's
 * thread first, whose time has the pacing's sleep in it. A second of frames of 35 to 50 ms while the player runs from one end of the room to the other.
 *
 * This rule reads what the port measures itself: the card's work for a frame, the picture made of it with it, and how many pixels its view had (nvn_dk.c fp_read). Each such pair says which size would have met the goal.
 *   A frame longer than HIGH at today's size: down at once, to what it asks for. (Three of them while the camera stands: there the size stays as it is for long, and one hitch must not make the picture soft.)
 *   Else, WAIT frames after the last change, or when the engine's own period is over where that is endless (the camera stands, port_menu.c res_still): the mean of the last KEEP over GENTLE: down to what it asks for; if the heaviest of them leaves room: up, by a third of the
 *   pixels at most.
 * The engine's own history and its numbers stay as they are, for when the switch is turned off.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "o2n/rewrite.h"

enum {
    O2N_RR_GOAL,   /* us of the card's work a frame, the picture made of it with it */
    O2N_RR_HIGH,   /* us: a frame too long */
    O2N_RR_GENTLE, /* us: the mean of eight that is too much */
    O2N_RR_BASE,   /* thousand pixels: what a frame takes at no pixels, as pixels of its own (13.1 ms / 34.8 ns = 376) */
    O2N_RR_WAIT,   /* frames between two changes, while the camera moves */
    O2N_RR_UP,     /* thousandths: the most a step up multiplies the pixels by */
    O2N_RR_BOTH,   /* frames in a row over HIGH before it falls, while the camera moves */
    O2N_RR_STILL,  /* ... while it stands */
    O2N_RR_KEEP,   /* the last frames it looks at (up to 8) */
    O2N_RR_LEAST,  /* thousandths: a step up has to be worth this much */
    O2N_RR_APART,  /* (sf473) 1: a frame's work is the game's alone and one made picture's, however the two fell; 0: as the card had them */
    O2N_RR_T_GOAL, /* ... the goal for that; */
    O2N_RR_T_HIGH, /* ... too long; */
    O2N_RR_T_GENTLE, /* ... too much on average */
    O2N_RR_S_GOAL, /* (sf490) the same three while the camera stands; 0: no others */
    O2N_RR_S_HIGH,
    O2N_RR_S_GENTLE,
    O2N_RR_ROOM,  /* (sf491) while the camera moves: the goal where a frame's work does not jump at all; 0: O2N_RR_T_GOAL whatever it does */
    O2N_RR_SPARE, /* ... per cent of a jump that are kept free */
    O2N_RR_CALM,  /* (sf500) 1: while the camera stands a frame's work has a standing camera's picture in it, and one that sets off gets its size at once; 0: a moving one's always */
    O2N_RR_MORE,  /* (sf504) ... us that a frame takes more besides as soon as the camera moves */
    O2N_RR_LONG,  /* (sf511) while the camera stands: what a frame too long counts, every other one takes one off; at twice that the size gives way; 0: only so many in a row do */
    O2N_RR_HELD,  /* (sf511) frames the stick is pushed and the camera stands all the same before it counts as one that stands; 0: never */
    O2N_RR_SETS
};
extern volatile uint32_t g_o2n_rr_set[O2N_RR_SETS];
extern volatile uint32_t g_o2n_rr_rough; /* (sf491) how far a frame's work has risen within six frames lately, us at 400 thousand pixels */
extern volatile uint32_t g_o2n_rr_on; /* a test's switch: 0: the engine's own rule */

enum { O2N_RRN_CALLS, O2N_RRN_FELL, O2N_RRN_DOWN, O2N_RRN_UP, O2N_RRN_READ, O2N_RRN_MISSED, O2N_RRN_ANEW, O2N_RRN_OFF /* (sf500) smaller because the camera set off */, O2N_RRN_N }; /* calls; at once, gently, up; frames read; calls handed to the engine because nothing was ever read, or nothing is read and the frames are long; (sf349v) times the engine had begun anew at the full size */
extern volatile uint32_t g_o2n_rr_n[O2N_RRN_N];

/* The last frames as they were read, for tests: the frame, us of work, its view's thousand pixels << 16 | the size chosen then (thousandths of the full width). */
#define O2N_RR_LOG 1024u
typedef struct {
    uint32_t no, us, px, now;
} O2nRrLog;
extern volatile O2nRrLog g_o2n_rr_log[O2N_RR_LOG];
extern volatile uint32_t g_o2n_rr_log_n;

uint64_t o2n_rr_reserve_words(void);
/* main's image before it is mapped; false: another build of the game, nothing written. */
bool o2n_rr_install(uint8_t *img, uint64_t text_size, uint64_t at, O2nRewriteTarget *t, uint32_t on, char *err, size_t errsz);
/* The service thread, once a frame's time stamps are read. px: its view's pixels, 0: it had none (a menu, a film). */
void o2n_rr_note(uint32_t no, uint32_t us, uint32_t px, uint32_t moving, uint32_t standing);
/* Times as long as the frame rate asks for: 1000 (30 a second), 1500 (20). */
void o2n_rr_scale(uint32_t thousandths);
