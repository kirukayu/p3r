#pragma once

/*
 * P3R fork (sf444): the older frame first.
 *
 * A frame goes through the engine's game thread, its render thread and its RHI thread, one after the other, and the three work on three different frames at a time. The engine
 * gives all of them the same priority, and the system never takes a core from a thread for another of the same priority: with all three cores busy the thread that has the oldest
 * frame to finish waits until one of the others stops by itself. That wait lies in the oldest frame's way to the screen.
 *
 * Each of the three sets its own priority where it comes by once a frame (o2n_chain_here). 0 in g_o2n_chain_prio: as the engine made it. Live.
 */

#include <stdint.h>

enum { O2N_CHAIN_GAME, O2N_CHAIN_RENDER, O2N_CHAIN_RHI, O2N_CHAIN_N };

extern volatile uint32_t g_o2n_chain_prio[O2N_CHAIN_N];
extern volatile uint32_t g_o2n_chain_n[O2N_CHAIN_N + 1]; /* times set, thread by thread; refused by the system */

void o2n_chain_set(uint32_t who, uint32_t want);

/* The calling thread is that one of the three. No libc, no log, nothing that waits. */
static inline void o2n_chain_here(uint32_t who)
{
    extern uint32_t g_o2n_chain_is[O2N_CHAIN_N];
    const uint32_t want = g_o2n_chain_prio[who];
    if (__builtin_expect(want != g_o2n_chain_is[who], 0)) {
        o2n_chain_set(who, want);
    }
}
