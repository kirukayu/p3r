/* P3R fork (sf444): the older frame first. See o2n/chainprio.h. On the game's threads: no file, no log, no thread storage here. */

#include <switch.h>

#include "o2n/chainprio.h"

volatile uint32_t g_o2n_chain_prio[O2N_CHAIN_N];
volatile uint32_t g_o2n_chain_n[O2N_CHAIN_N + 1];
uint32_t g_o2n_chain_is[O2N_CHAIN_N]; /* what was asked for last; each only by its own thread */

void o2n_chain_set(uint32_t who, uint32_t want)
{
    static int32_t own[O2N_CHAIN_N]; /* the engine's, seen before the first change */
    g_o2n_chain_is[who] = want;
    s32 now = 0;
    if (!own[who]) {
        if (R_FAILED(svcGetThreadPriority(&now, CUR_THREAD_HANDLE)) || now <= 0) {
            g_o2n_chain_n[O2N_CHAIN_N]++;
            return;
        }
        own[who] = now;
    }
    const uint32_t to = want ? want : (uint32_t)own[who];
    if (to < 30u || to > 59u || R_FAILED(svcSetThreadPriority(CUR_THREAD_HANDLE, to))) {
        g_o2n_chain_n[O2N_CHAIN_N]++;
        return;
    }
    g_o2n_chain_n[who]++;
}
