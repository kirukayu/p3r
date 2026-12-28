#pragma once

/*
 * P3R fork (sf252), nav_behind: the navigation is built with what the frame leaves of the processor.
 *
 * After a battle the engine makes the navigation of the place anew: 8 s of work, tile by tile, 10 to 70 ms each, in the five threads of its pool, at the priority
 * (45) of the workers a frame waits for. Threads of one priority do not take turns on this system, so a frame waited until a tile was through, up to 157 ms (exp377).
 *
 * The pool itself stays where it is: every frame the game's thread and the render thread wait for a small task in it (the texture streamer's sums, the lights of
 * what moved; exp362, in 240 of 241 frames), and one step lower those would stand behind the workers. So only the task that makes a tile of the navigation
 * (FAsyncTask<FRecastTileGeneratorWrapper>::DoThreadedWork) lowers its thread's priority while it runs. When all five threads are at tiles, whoever waits for another
 * task of the pool takes that out of the queue and does it alone (FAsyncTask::EnsureCompletion).
 */

#include <stdint.h>

uint64_t o2n_nav_target(void);
void o2n_nav_ready(uint64_t engine_fn);

extern volatile uint32_t g_o2n_nav_behind; /* the priority while it runs, 46; 0: as the engine has it; a test's switch */
extern volatile uint32_t g_o2n_nav_n[2];   /* tiles, ms they took all together */
