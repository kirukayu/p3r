#pragma once

/*
 * P3R fork (sf540 to sf561), fast_loads: loading behind a filled screen.
 *
 * Between two places the game fills its screen, and behind the black it took 4 to 5 seconds on this console. Not for the card's sake, or not only: the loader goes by frames. It asks for what comes next, the frame waits for the
 * display's beat, the next one goes on. The engine keeps its own work on what has been read, and on what is to go, to a few milliseconds of a frame, so that a level can come in behind a running world. And the new place was drawn
 * all the while, 20 to 34 ms of the card a frame, with nobody to see it.
 *
 * The game knows when its screen is filled (its player of fades) and when it is loading a place behind it (its manager of fields). While both are so, or while the screen is filled and much is being read:
 *   - the engine's limits are lifted (s.AsyncLoadingTimeLimit and those behind it; the old place goes in one frame instead of thirty);
 *   - the main view is not rendered (menuhold.c's way: FEngineShowFlags::Rendering off for that frame; what has come and gone is entered all the same, the sky's light for the new place is caught);
 *   - the frames do not wait for the beat (pacing.c, nvn.c);
 *   - the console is in its own mode for loading (nn::oe::SetCpuBoostMode, FastLoad: the processor at 1785 MHz instead of 1020, the card at 76.8), which the engine asks for while the game starts and never again
 *     (FPlatformMisc::SetCPUBoost). The memory card gains most by it: a read of 256 KiB takes 3.3 ms instead of 4.6.
 * All four end with the first frame in which the screen opens; where nothing has been read for two seconds (the game asks something on its black screen) as well; and none begins while a film plays.
 *
 * Measured (exp594, by turns in one run): 4.5 s of black -> 1.7. The picture behind it is the same (looks.py).
 */

#include <stdbool.h>
#include <stdint.h>

#define O2N_LF_LIMITS 5u

/* boost, limits: the engine's function and the first of its five limits in the loaded main. 0: something else is there; 1: in; 2: in, but the game's own word cannot be had, nothing will be done. */
uint32_t o2n_lf_setup(uint64_t boost, uint64_t limits);
/* The game's thread, as a frame begins (pacing.c). True: this frame need not wait for the display's beat. */
bool o2n_lf_frame(void);
bool o2n_lf_freed(void); /* what it said last; any thread */
bool o2n_lf_lately(void); /* a load goes on, or did 0.2 s ago: the card's times are not the place's (resrule.c); any thread */
/* The render thread (menuhold.c): the frame it has before it is one of those, and so was the one before: its main view need not be rendered. */
bool o2n_lf_held(void);

extern volatile uint32_t g_o2n_lf_on; /* live: 1 the console's mode, 2 the engine's limits, 8 no main view, 16 no beat */
extern volatile uint32_t g_o2n_lf_ms; /* ms a frame for each of the engine's limits meanwhile */
enum { O2N_LFN_FADE, O2N_LFN_FIELDS, O2N_LFN_UNDER, O2N_LFN_LOADS, O2N_LFN_LAST, O2N_LFN_MS, O2N_LFN_HELD, O2N_LFN_WAITED, O2N_LFN_N };
extern volatile uint32_t g_o2n_lf_n[O2N_LFN_N]; /* now: the fade's state (1 filled, 2 on its way), the fields' flags, frames in a row behind a filled screen; loads so far, ms of the last and of all, main views not rendered; times one was let go because nothing was read */
