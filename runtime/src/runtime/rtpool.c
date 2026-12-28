/* P3R fork (sf271): the pool of render targets under the pause menu. See o2n/rtpool.h. No file, no log, no thread storage here: the engine's render thread. */

#include <switch.h>

#include "o2n/chainprio.h"
#include "o2n/rtpool.h"

volatile uint32_t g_o2n_rt_keep;
volatile uint32_t g_o2n_rt_n[4];

typedef void (*Empty)(void *pool);
static Empty g_empty;

static void rt_empty(void *pool)
{
    if (g_o2n_rt_keep) {
        __atomic_add_fetch(&g_o2n_rt_n[0], 1u, __ATOMIC_RELAXED);
        return;
    }
    g_empty(pool);
    __atomic_add_fetch(&g_o2n_rt_n[1], 1u, __ATOMIC_RELAXED);
}

volatile uint32_t g_o2n_rt_floor = 1280u | 720u << 16;
volatile uint32_t g_o2n_rt_size_n[4];

typedef uint64_t (*Size)(void *targets, const void *family); /* two numbers of 32 bits, the width below */
static Size g_size;

static uint64_t rt_size(void *targets, const void *family)
{
    o2n_chain_here(O2N_CHAIN_RENDER); /* (sf444) */
    const uint64_t own = g_size(targets, family);
    const uint32_t least = g_o2n_rt_floor;
    uint32_t w = (uint32_t)own, h = (uint32_t)(own >> 32);
    g_o2n_rt_size_n[0]++;
    if ((int32_t)w > 0 && (int32_t)h > 0 && (w < (least & 0xFFFFu) || h < least >> 16)) {
        w = w > (least & 0xFFFFu) ? w : least & 0xFFFFu;
        h = h > least >> 16 ? h : least >> 16;
        g_o2n_rt_size_n[1]++;
    }
    const uint32_t is = (w & 0xFFFFu) | h << 16;
    g_o2n_rt_size_n[2] += is != g_o2n_rt_size_n[3];
    g_o2n_rt_size_n[3] = is;
    return (uint64_t)w | (uint64_t)h << 32;
}

uint64_t o2n_rt_size_target(void)
{
    return (uint64_t)(uintptr_t)rt_size;
}

void o2n_rt_size_ready(uint64_t engine_fn)
{
    g_size = (Size)(uintptr_t)engine_fn;
}

uint64_t o2n_rt_target(void)
{
    return (uint64_t)(uintptr_t)rt_empty;
}

void o2n_rt_ready(uint64_t engine_fn)
{
    g_empty = (Empty)(uintptr_t)engine_fn;
}

bool o2n_rt_there(void)
{
    return g_empty != NULL;
}
