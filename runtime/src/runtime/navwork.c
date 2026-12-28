/* P3R fork (sf252): the navigation is built with what the frame leaves. See o2n/navwork.h. No file, no log, no thread storage here: an engine's thread. */

#include <switch.h>

#include "o2n/navwork.h"

volatile uint32_t g_o2n_nav_behind;
volatile uint32_t g_o2n_nav_n[2];

typedef void (*Work)(void *task);
static Work g_work;

static void nav_work(void *task)
{
    const uint32_t low = g_o2n_nav_behind;
    s32 own = 0;
    const bool lower = low >= 32u && low < 59u && R_SUCCEEDED(svcGetThreadPriority(&own, CUR_THREAD_HANDLE)) && own < (s32)low &&
                       R_SUCCEEDED(svcSetThreadPriority(CUR_THREAD_HANDLE, low));
    const uint64_t t0 = armGetSystemTick();
    g_work(task);
    if (lower) {
        svcSetThreadPriority(CUR_THREAD_HANDLE, (u32)own);
    }
    __atomic_add_fetch(&g_o2n_nav_n[0], 1u, __ATOMIC_RELAXED);
    __atomic_add_fetch(&g_o2n_nav_n[1], (uint32_t)((armGetSystemTick() - t0) / 19200u), __ATOMIC_RELAXED);
}

uint64_t o2n_nav_target(void)
{
    return (uint64_t)(uintptr_t)nav_work;
}

void o2n_nav_ready(uint64_t engine_fn)
{
    g_work = (Work)(uintptr_t)engine_fn;
}
