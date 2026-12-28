#pragma once

/*
 * P3R fork (sf77): the handheld panel's refresh rate, set through SaltyNX's sysmodule (docs/elastic-refresh.md).
 *
 * SaltyNX 2.1.4 (on the card) serves the named port "SaltySD", one session at a time: command 10 reads the rate,
 * 11 sets it (Hz; 40 to 60 on LCD, clamped by SaltyNX). The runtime connects, sends one command and closes, never
 * holding the port (FPSLocker and SaltyNX's own loader use it). With display sync off (as on the card) SaltyNX does
 * not put 60 Hz back when the game ends, so the runtime does: when the game stops (exit or crash, the supervisor),
 * when it loses focus (HOME, an applet), and on the test's end. Nothing is written to the card.
 *
 * For now only a watched test: game.ini display_rate_test = <Hz> <start s> <length s> sets <Hz> at <start s> after
 * boot for <length s>, in handheld mode only, then 60 again; every step is logged with the rate read back.
 * display_rate_test = live (sf122): no timed test; the PC writes each rate into g_o2n_refresh_live (40 to 60) through
 * sys-botbase while somebody watches, and the supervisor's tick asks SaltyNX for each change (60 puts it back).
 */

#include <stdint.h>

/* (sf122) display_rate_test = live: the rate the PC asks for (0: none yet). */
extern volatile uint32_t g_o2n_refresh_live;

/* Boot: the test's rate (0: no test), start and length in seconds. */
void o2n_refresh_setup(uint32_t hz, uint32_t start_s, uint32_t len_s);
/* The supervisor's loop: the test's steps. */
void o2n_refresh_tick(void);
/* 60 Hz back if the runtime set another rate (why: for the log). Any thread; cheap when nothing was set. */
void o2n_refresh_restore(const char *why);
