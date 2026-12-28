#pragma once

/*
 * CPU profile (game.ini: cpu_profile = <start s> <length s> <hz>; src/runtime/cpuprof.c).
 *
 * From <start> seconds after the game's first presented frame, for <length> seconds, a sampler thread of the
 * runtime goes over the game's threads <hz> times a second. A thread that ran since its last visit (kernel
 * ThreadTickCount) is paused just long enough to read its registers, as the stall report does, and its pc is
 * counted with the CPU time it ran in between as the weight. A thread that did not run is not paused. When the
 * window ends, <log dir>/cpu_profile.tsv gets each thread's totals and the hottest pcs as module+offset, which
 * workshop/cpuprof_report.py maps to the game's functions.
 */

#include <stdbool.h>
#include <stdint.h>

/* Boot, after the game's code is mapped (threadCreate takes virtmemLock): starts the sampler thread, which waits
   for the first frame. Returns false (and logs) if the thread cannot be made. */
bool o2n_cpuprof_start(uint32_t start_s, uint32_t length_s, uint32_t hz);

/* P3R fork (sf181), for tests from the PC, with a cpu_profile line in the settings: a window of this many seconds from now on
   (upper half: threads up to this priority are kept with their call chains, 0: the workers too). Files of the second and
   later windows of a boot: cpu_profile-2.tsv, cpu_samples-2.bin and so on. */
extern volatile uint32_t g_o2n_prof_go;
