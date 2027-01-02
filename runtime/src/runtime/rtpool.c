/* P3R fork (sf271): the pool of render targets under the pause menu. See o2n/rtpool.h. No file, no log, no thread storage here: the engine's render thread. */

#include <switch.h>

#include "o2n/chainprio.h"
#include "o2n/rtpool.h"
#include "o2n/texpool.h"

volatile uint32_t g_o2n_rt_keep;
volatile uint32_t g_o2n_rt_n[4];

typedef void (*Empty)(void *pool);
static Empty g_empty;

/* (sf584) */
volatile uint32_t g_o2n_rt_hold_us = O2N_RT_HOLD_US, g_o2n_rt_flush = O2N_RT_ROOM;
volatile uint64_t g_o2n_rt_from[8];
volatile uint32_t g_o2n_rt_from_n;
volatile uint32_t g_o2n_rt_menu;
volatile uint32_t g_o2n_rt_hold_n[4];

typedef void (*Flush)(bool those_that_wait_too);
static Flush g_flush;

/* The pool's own list, as the engine empties it at the frame's end. */
static void list_empty(uint8_t *pool)
{
    void (*const release)(void *) = (void (*)(void *))((uintptr_t)g_flush + O2N_RT_RELEASE);
    void **const at = *(void ***)(pool + O2N_RT_POOL_LIST);
    volatile int32_t *const n = (volatile int32_t *)(pool + O2N_RT_POOL_LIST + 8u);
    for (int32_t i = 0; at && i < *n && i < 4096; i++) {
        void *const e = at[i];
        at[i] = NULL;
        if (e) {
            release(e);
        }
    }
    *n = 0;
}

static void rhi_flush(void)
{
    const uint64_t at = (uint64_t)(uintptr_t)g_flush;
    void *const rhi = *(void *volatile *)(uintptr_t)(at + O2N_RT_RHI);
    if (rhi) {
        void (*const *const table)(void *) = *(void (*const *const *)(void *))rhi;
        if ((uint64_t)(uintptr_t)table[O2N_RT_RHI_SLOT] == at + O2N_RT_RHI_FLUSH) {
            table[O2N_RT_RHI_SLOT](rhi);
        }
    }
}

static uint64_t g_tall;  /* when the engine last asked for more than the floor (ticks); 0: never yet */
static uint32_t g_large; /* what it asked for: width | height << 16 */
static bool g_under;     /* under the pause menu */
static bool g_other;     /* the size has changed since the pool was last emptied: nothing in it is of use */

static bool holds(uint64_t now)
{
    return g_o2n_rt_hold_us && g_tall && now - g_tall < (uint64_t)g_o2n_rt_hold_us * 192u / 10u && !(g_under && !g_o2n_rt_menu);
}

static void rt_empty(void *pool)
{
    g_o2n_rt_from[g_o2n_rt_from_n & 7u] = (uint64_t)(uintptr_t)__builtin_return_address(0);
    g_o2n_rt_from_n++;
    if (g_o2n_rt_keep) {
        __atomic_add_fetch(&g_o2n_rt_n[0], 1u, __ATOMIC_RELAXED);
        return;
    }
    const uint64_t from = armGetSystemTick();
    if (!g_other && holds(from)) {
        g_o2n_rt_hold_n[1]++;
        return;
    }
    const bool other = g_other;
    g_other = false;
    g_empty(pool);
    __atomic_add_fetch(&g_o2n_rt_n[1], 1u, __ATOMIC_RELAXED);
    if (other && g_flush && g_o2n_texpool_now[2] < g_o2n_rt_flush) {
        list_empty(pool);
        g_flush(true);
        rhi_flush();
        const uint32_t us = (uint32_t)((armGetSystemTick() - from) * 10u / 192u);
        g_o2n_rt_hold_n[2]++;
        g_o2n_rt_hold_n[3] = us > g_o2n_rt_hold_n[3] ? us : g_o2n_rt_hold_n[3];
    }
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
    if ((int32_t)w > 0 && (int32_t)h > 0) { /* (sf584) */
        const uint64_t now = armGetSystemTick();
        if (w > (least & 0xFFFFu) || h > least >> 16) {
            g_tall = now;
            g_large = (w & 0xFFFFu) | h << 16;
            g_under = g_o2n_rt_menu != 0u;
        } else if (!g_o2n_rt_keep && holds(now)) {
            w = w > (g_large & 0xFFFFu) ? w : g_large & 0xFFFFu;
            h = h > g_large >> 16 ? h : g_large >> 16;
            g_o2n_rt_hold_n[0]++;
        }
    }
    if ((int32_t)w > 0 && (int32_t)h > 0 && (w < (least & 0xFFFFu) || h < least >> 16)) {
        w = w > (least & 0xFFFFu) ? w : least & 0xFFFFu;
        h = h > least >> 16 ? h : least >> 16;
        g_o2n_rt_size_n[1]++;
    }
    const uint32_t is = (w & 0xFFFFu) | h << 16;
    g_o2n_rt_size_n[2] += is != g_o2n_rt_size_n[3];
    g_other = g_other || is != g_o2n_rt_size_n[3];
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

void o2n_rt_flush_ready(uint64_t engine_fn)
{
    g_flush = (Flush)(uintptr_t)engine_fn;
}

bool o2n_rt_there(void)
{
    return g_empty != NULL;
}
